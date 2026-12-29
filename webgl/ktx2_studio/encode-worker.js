// encode-worker.js
//
// Step 2 of moving encoding off the UI thread: load the (threaded) BasisEncoder
// module in a Web Worker (proven working), then on demand apply a DTO and run a
// real encode -- reporting the resulting size/PSNR/time back to the page. Uses its
// OWN independent module instance; the page keeps its own instance for transcode.
//
// Protocol (page -> worker):
//   { type: 'init',      scriptSrc, numExtraWorkerThreads, blobWorkers? }   load + initialize the module ONCE (initializeBasisMT(numExtraWorkerThreads));
//                                    blobWorkers (from the page's "?blobworkers" URL option): start the pthreads from a blob URL
//   { type: 'encode',    id, dto }     applyEncodeDTO(dto) + encode(); report result (.basis/.KTX2)
//   { type: 'encodeDDS', id, dto }     applyEncodeDTO(dto) + applyDDSEncodeDTO(dto) + encodeToDDS(); report .DDS
//   { type: 'shutdown' }               the page is exiting: destroy the job pool, so its threads don't leak (the next encode creates it again)
// Every worker -> page message carries 'id': the encode request it belongs to (0 = none, e.g. init),
// so the page can ignore anything that isn't from its current request.
// Protocol (worker -> page):
//   { type: 'log',        text }   informational
//   { type: 'loaded',     text, protocol }   module loaded + initializeBasisMT() succeeded (page checks protocol)
//   { type: 'encoded',    text }   encode finished (size / PSNR / time)
//   { type: 'encodedDDS', text }   DDS encode finished (size / time)
//   { type: 'error',      text, fatal? }   something failed; fatal = an exception escaped the encode (the page resets the worker)

importScripts('encode_dto_apply.js'); // defines applyEncodeDTO()/applyDDSEncodeDTO() -- shared with the page

let g_module = null;
let g_curEncodeId = 0; // id of the page's encode request being processed (0 = none); echoed in every message

const ENCODE_WORKER_PROTOCOL = 2; // checked by the page on 'loaded' (2 = request ids); bump on protocol changes

function post(type, text) { self.postMessage({ type: type, id: g_curEncodeId, protocol: ENCODE_WORKER_PROTOCOL, text: text }); }

// Any exception in an encode request (from encode()/encodeToDDS(), e.g. out of memory -> abort(), after which the
// module is dead -- or from JS-side setup such as applyEncodeDTO or buffer allocation): the module can't be trusted,
// so the page terminates this worker and the next encode loads a fresh one. A clean failure (0 bytes) uses post().
function postFatalError(text) { self.postMessage({ type: 'error', id: g_curEncodeId, protocol: ENCODE_WORKER_PROTOCOL, fatal: true, text: text }); }

self.onmessage = function (e)
{
   const msg = e.data || {};

   if (msg.type === 'init')
   {
      if (g_module)
      {
         post('loaded', 'worker: module already loaded (reusing instance)');
         return;
      }

      let initSettled = false;
      let initTimer = null;
      let modCfg = null;
      const clearInitTimer = function () { if (initTimer !== null) { clearTimeout(initTimer); initTimer = null; } };
      const terminateSpawnedWorkers = function (m)
      {
         const tgt = m || modCfg;
         try { if (tgt && typeof tgt.setGlobalJobPoolThreads === 'function') tgt.setGlobalJobPoolThreads(0); } catch (_) {}
         try { if (tgt && tgt.PThread && typeof tgt.PThread.terminateAllThreads === 'function') tgt.PThread.terminateAllThreads(); } catch (_) {}
      };
      try
      {
         post('log', 'worker: importScripts(' + msg.scriptSrc + ')');
         importScripts(msg.scriptSrc); // defines the global BASIS() factory (EXPORT_NAME=BASIS)

         if (typeof BASIS !== 'function')
         {
            post('error', 'worker: BASIS factory not defined after importScripts');
            return;
         }

         // Absolute URL to the encoder .js (relative to this worker's location).
         const absMainUrl = new URL(msg.scriptSrc, self.location.href).href;

         // Opt-in (page URL option "?blobworkers", off by default): the pthread pool workers are NESTED workers (created by this
         // worker). Some embedded browsers (e.g. the Claude desktop app's browser pane) refuse nested workers created from a URL: the
         // worker fails before its script is even requested, so the pool never starts and BASIS() hangs. Nested blob: workers work
         // there, so with the option the pthreads start from a tiny blob that importScripts() the real encoder .js (the same trick
         // emscripten's -sCROSS_ORIGIN uses). One blob URL shared by every pthread worker (a string, not a Blob, so emscripten doesn't
         // make one per worker). Needs "worker-src blob:" under a CSP. Normal browsers never take this path.
         let pthreadMainJs = absMainUrl;
         if (msg.blobWorkers)
         {
            try
            {
               pthreadMainJs = URL.createObjectURL(new Blob(['importScripts(' + JSON.stringify(absMainUrl) + ');'], { type: 'text/javascript' }));
            }
            catch (err)
            {
               post('log', 'worker: blob URL for the pthread workers failed (' + err + '), using the script URL');
            }
         }
         post('log', 'worker: mainScriptUrlOrBlob=' + pthreadMainJs + ((pthreadMainJs !== absMainUrl) ? (' (-> ' + absMainUrl + ')') : ''));

         const isThreaded = (typeof msg.threaded === 'boolean') ? msg.threaded : /threads/.test(String(msg.scriptSrc || ''));
         const armInitTimer = function (ms, label)
         {
            clearInitTimer();
            if (initSettled) return;
            initTimer = setTimeout(function ()
            {
               if (initSettled) return;
               initSettled = true;
               terminateSpawnedWorkers();
               post('error', 'worker: BASIS() ' + label + ' timed out after ' + ms + ' ms');
            }, ms);
         };

         // Arm inner worker-pool timer strictly after .wasm download completes (in preRun) on threaded builds,
         // staggered below the page's 60s outer watchdog so nested pthreads terminate cleanly before worker.terminate().
         modCfg = {
            preRun: isThreaded ? [function () { if (!initSettled) armInitTimer(20000, 'pthread worker startup'); }] : [],
            // REQUIRED when loaded via importScripts inside a worker: emscripten
            // spawns its pthread sub-workers from this script. Without it the thread
            // pool never comes up and BASIS() hangs silently.
            mainScriptUrlOrBlob: pthreadMainJs,
            locateFile: function (path) { return new URL('../encoder/build/' + path, self.location.href).href; },
            // Forward the encoder's stdout/stderr to the page line-by-line. Because
            // encode() blocks the WORKER (not the main thread), these stream LIVE to
            // the page during the encode -- the modal log updates in real time.
            print: function (t) { self.postMessage({ type: 'print', id: g_curEncodeId, text: t }); },
            printErr: function (t)
            {
               self.postMessage({ type: 'print', id: g_curEncodeId, text: t });
               if (!initSettled && isThreaded && typeof t === 'string' && t.indexOf('worker sent an error!') !== -1)
               {
                  initSettled = true;
                  clearInitTimer();
                  terminateSpawnedWorkers();
                  post('error', 'worker: pthread sub-worker failed during startup: ' + t);
               }
            },
            onAbort: function (what)
            {
               if (!initSettled)
               {
                  initSettled = true;
                  clearInitTimer();
                  terminateSpawnedWorkers();
                  post('error', 'worker: BASIS() aborted during startup: ' + what);
               }
            },
            onRuntimeInitialized: function () { if (!initSettled) post('log', 'worker: onRuntimeInitialized'); }
         };

         BASIS(modCfg)
         .then(function (module)
         {
            if (initSettled)
            {
               terminateSpawnedWorkers(module);
               return;
            }
            initSettled = true;
            clearInitTimer();
            g_module = module;

            if (module.initializeBasisMT)
            {
               // Creates this module instance's global job pool (threaded builds only); later changes are applied before each encode.
               module.initializeBasisMT(msg.numExtraWorkerThreads || 0);
               post('loaded', 'worker: module loaded + initializeBasisMT() OK, global job pool extra worker threads: ' + module.getGlobalJobPoolThreads());
            }
            else if (module.initializeBasis)
            {
               module.initializeBasis();
               post('loaded', 'worker: module loaded + initializeBasis() OK (single-threaded)');
            }
            else
            {
               post('error', 'worker: module loaded but initializeBasis()/initializeBasisMT() is missing');
            }
         })
         .catch(function (err)
         {
            if (initSettled) return;
            initSettled = true;
            clearInitTimer();
            terminateSpawnedWorkers();
            post('error', 'worker: BASIS() instantiation failed: ' + err);
         });
      }
      catch (err)
      {
         initSettled = true;
         clearInitTimer();
         terminateSpawnedWorkers();
         post('error', 'worker: init exception: ' + err);
      }
   }
   else if (msg.type === 'encode')
   {
      g_curEncodeId = msg.id || 0;

      if (!g_module)
      {
         post('error', 'worker: encode requested before module is loaded');
         g_curEncodeId = 0;
         return;
      }

      let enc = null;
      try
      {
         // Resize this module instance's global job pool if the page's thread count changed (a no-op otherwise).
         g_module.setGlobalJobPoolThreads(msg.dto.numWorkerThreads);

         enc = new g_module.BasisEncoder();         // embind class lives on the module instance
         applyEncodeDTO(enc, msg.dto);              // shared with the page; pure (encoder, dto)

         // destination buffer -- matches the legacy page (new Uint8Array(1024*1024*24))
         const out = new Uint8Array(1024 * 1024 * 24);

         // time JUST the encode() call, like the main-thread path (startTime/elapsed)
         const encT0 = performance.now();
         const len = enc.encode(out);
         const encodeMs = performance.now() - encT0;

         const psnr = (typeof enc.getLastEncodeMip0RGBAPSNR === 'function') ? enc.getLastEncodeMip0RGBAPSNR() : -1;
         const lumaPsnr = (typeof enc.getLastEncodeMip0LumaPSNR === 'function') ? enc.getLastEncodeMip0LumaPSNR() : 0;

         if (len > 0)
         {
            // exact-size copy (its own ArrayBuffer) so we can transfer it back zero-copy
            const result = out.slice(0, len);
            self.postMessage({
               type: 'encoded',
               id: g_curEncodeId,
               text: 'worker: ENCODE OK -> ' + len + ' bytes, mip0 RGBA PSNR ' + psnr.toFixed(3) + (lumaPsnr > 0 ? ', Y PSNR ' + lumaPsnr.toFixed(3) : '') + ', ' + encodeMs.toFixed(2) + ' ms',
               bytes: result.buffer,
               len: len,
               psnr: psnr,         // number: mip0 RGBA PSNR (-> g_lastEncodeMip0RGBAPSNR)
               lumaPsnr: lumaPsnr, // number: mip0 Rec. 709 Y PSNR, LDR only (-> g_lastEncodeMip0LumaPSNR)
               encodeMs: encodeMs  // number: encode() wall time (-> g_lastEncodeTime)
            }, [result.buffer]); // transfer the buffer (no copy)
         }
         else
            post('error', 'worker: encode returned 0 bytes (failed)');
      }
      catch (err)
      {
         postFatalError('worker: encode exception: ' + err);
      }
      finally
      {
         // Free the WASM encoder even on exception -- the worker normally lives for the whole page (it is only
         // replaced after a failure), so a leak here would permanently consume WASM heap.
         if (enc) enc.delete();
         g_curEncodeId = 0;
      }
   }
   else if (msg.type === 'shutdown')
   {
      if (g_module) g_module.setGlobalJobPoolThreads(0);
   }
   else if (msg.type === 'encodeDDS')
   {
      g_curEncodeId = msg.id || 0;

      if (!g_module)
      {
         post('error', 'worker: DDS encode requested before module is loaded');
         g_curEncodeId = 0;
         return;
      }

      let enc = null;
      try
      {
         // Resize this module instance's global job pool if the page's thread count changed (a no-op otherwise).
         g_module.setGlobalJobPoolThreads(msg.dto.numWorkerThreads);

         enc = new g_module.BasisEncoder();         // embind class lives on the module instance
         applyEncodeDTO(enc, msg.dto);              // shared source/sRGB/mip/weights setup (same as KTX2)
         applyDDSEncodeDTO(enc, msg.dto);           // DDS-specific output format + BC7 options

         // Destination buffer: sized by the page (worst case 32bpp + full mip chain, bounded by the
         // encoder's source-pixel cap). If somehow too small, encodeToDDS() returns 0 (clean failure).
         const out = new Uint8Array(msg.dto.ddsBufferSize);

         // Time JUST the encode, like the .basis/.KTX2 path.
         const encT0 = performance.now();
         const len = enc.encodeToDDS(out);
         const encodeMs = performance.now() - encT0;

         if (len > 0)
         {
            // exact-size copy (its own ArrayBuffer) so we can transfer it back zero-copy
            const result = out.slice(0, len);
            self.postMessage({
               type: 'encodedDDS',
               id: g_curEncodeId,
               text: 'worker: DDS ENCODE OK -> ' + len + ' bytes, ' + encodeMs.toFixed(2) + ' ms',
               bytes: result.buffer,
               len: len,
               encodeMs: encodeMs  // number: encodeToDDS() wall time (-> g_lastEncodeTime)
            }, [result.buffer]); // transfer the buffer (no copy)
         }
         else
            post('error', 'worker: encodeToDDS returned 0 bytes (failed)');
      }
      catch (err)
      {
         postFatalError('worker: DDS encode exception: ' + err);
      }
      finally
      {
         // Free the WASM encoder even on exception -- the worker normally lives for the whole page (it is only
         // replaced after a failure), so a leak here would permanently consume WASM heap.
         if (enc) enc.delete();
         g_curEncodeId = 0;
      }
   }
};
