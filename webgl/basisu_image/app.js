// app.js - Basis Universal Transcoder Image API Test (webgl/basisu_image). Tests the image-input transcoder API (ImageFile:
// JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF -> GPU texture formats; HDRImage: float pixels -> HDR formats) on any device. See README.md.
// Reports only what the browser/driver/module report (no inference). Transcodes run on the main thread.

'use strict';

const $ = (id) => document.getElementById(id);

// ---------------------------------------------------------------------------------------------------------------------------
// Logging: the browser's console (as KTX2 Studio) + an on-page panel shown with "Debug output" (phones have no console;
// drag its top edge to resize). Module print/printErr always go here.
const LOG_MAX_LINES = 2000;
const g_log = [];
function log(msg, isErr)
{
   const line = (isErr ? 'ERROR: ' : '') + msg;
   g_log.push(line);
   if (g_log.length > LOG_MAX_LINES) g_log.splice(0, g_log.length - LOG_MAX_LINES);
   if (isErr) console.error(msg); else console.log(msg);
   const p = $('log-panel');
   if (p && !p.hidden) { p.textContent = g_log.join('\n'); p.scrollTop = p.scrollHeight; }
}
function debug(msg) { if ($('chk-debug').checked) log(msg); }
function clearLog() { g_log.length = 0; const p = $('log-panel'); if (p) p.textContent = ''; }
// Errors also go to the banner: phones have no visible console.
window.addEventListener('error', (e) => { log('page error: ' + e.message, true); setBanner('Error: ' + e.message, true); });
window.addEventListener('unhandledrejection', (e) =>
{
   const m = (e.reason && e.reason.message) ? e.reason.message : String(e.reason);
   log('unhandled rejection: ' + m, true);
   setBanner('Error: ' + m, true);
});

// One red error line above the results (as KTX2 Studio's #error-line). '' clears it.
function setErrorLine(text) { $('error-line').textContent = text || ''; }

function setBanner(text, isError)
{
   const b = $('banner');
   if (!text) { b.hidden = true; b.textContent = ''; return; }
   b.hidden = false;
   b.textContent = text;
   b.classList.toggle('error', !!isError);
}

// ---------------------------------------------------------------------------------------------------------------------------
// Transcoder target formats ImageFile (hdr: HDRImage) supports, with how each is displayed and packaged. GL enums are in gl.js (GLC).
// kind: 'compressed' | 'rgba32' | 'rgb565' | 'rgba4444' | 'rgb9e5' | 'rgb16f' | 'rgba16f'. cap: the glQueryCaps() flag. chan: 1 or 2 for BC4/R11 and BC5/RG11.
// alpha: the format stores alpha. dds: [DXGI UNORM, DXGI sRGB or 0]. ktx: [glInternalFormat UNORM, sRGB or 0, glBaseInternalFormat] (block formats).
// ktxRaw (uncompressed): [glType, glTypeSize, glFormat, glInternalFormat UNORM, sRGB or 0, glBaseInternalFormat]. bpp: bytes per pixel (default 4).
// rearrange: { dds, ktx }: a lossless per-container rewrite of a level's transcoder bytes (same-size bit fields only), as the library writers'
// rearrange_packed_uncompressed_for_container(); a container not listed stores the transcoder's bytes as-is.
const GL_RED = 0x1903, GL_RGB = 0x1907, GL_RGBA = 0x1908, GL_RG = 0x8227, GL_UNSIGNED_BYTE = 0x1401;
const GL_HALF_FLOAT = 0x140B, GL_UNSIGNED_INT_5_9_9_9_REV = 0x8C3E;
const GL_UNSIGNED_SHORT_5_6_5 = 0x8363, GL_UNSIGNED_SHORT_4_4_4_4 = 0x8033, GL_RGB565 = 0x8D62, GL_RGBA4 = 0x8056;
// The 16-bit rearrangements on little-endian words (the transcoder's layouts: RGB565 R 15..11; BGR565 B 15..11; RGBA4444 R 15..12 ... A 3..0).
// Each returns a new array: the kept transcoded bytes are also displayed, so they're never changed in place.
function mapWords16(src, fn)
{
   const o = new Uint8Array(src.length);
   for (let i = 0; i + 1 < src.length; i += 2) { const v = fn(src[i] | (src[i + 1] << 8)); o[i] = v & 0xFF; o[i + 1] = v >> 8; }
   return o;
}
const swapRB565 = (l) => mapWords16(l, (v) => ((v & 0x001F) << 11) | (v & 0x07E0) | (v >> 11));   // BGR565 -> R in 15..11 (DXGI 85, GL 5_6_5)
const rotr4x16 = (l) => mapWords16(l, (v) => (v >> 4) | ((v & 0x000F) << 12));                     // RGBA4444 -> A 15..12, R, G, B (DXGI 115)
const FORMATS = [
   { id: 'cTFBC7_RGBA',       label: 'BC7',          kind: 'compressed', gl: 0x8E8C, cap: 'bc7',      alpha: true,  bw: 4, bh: 4, dds: [98, 99], ktx: [0x8E8C, 0x8E8D, GL_RGBA] },
   { id: 'cTFBC3_RGBA',       label: 'BC3',          kind: 'compressed', gl: 0x83F3, cap: 'bc3',      alpha: true,  bw: 4, bh: 4, dds: [77, 78], ktx: [0x83F3, 0x8C4F, GL_RGBA] },
   { id: 'cTFBC1_RGB',        label: 'BC1',          kind: 'compressed', gl: 0x83F0, cap: 'bc1',      alpha: false, bw: 4, bh: 4, dds: [71, 72], ktx: [0x83F0, 0x8C4C, GL_RGB] },
   { id: 'cTFBC4_R',          label: 'BC4 (R)',      kind: 'compressed', gl: 0x8DBB, cap: 'bc4',      alpha: false, bw: 4, bh: 4, chan: 1, dds: [80, 0], ktx: [0x8DBB, 0, GL_RED] },
   { id: 'cTFBC5_RG',         label: 'BC5 (RG)',     kind: 'compressed', gl: 0x8DBD, cap: 'bc5',      alpha: false, bw: 4, bh: 4, chan: 2, dds: [83, 0], ktx: [0x8DBD, 0, GL_RG] },
   { id: 'cTFASTC_4x4_RGBA',  label: 'ASTC 4x4',     kind: 'compressed', gl: 0x93B0, cap: 'astc4x4',  alpha: true,  bw: 4, bh: 4, ktx: [0x93B0, 0x93D0, GL_RGBA] },
   { id: 'cTFETC2_RGBA',      label: 'ETC2 RGBA',    kind: 'compressed', gl: 0x9278, cap: 'etc2rgba', alpha: true,  bw: 4, bh: 4, ktx: [0x9278, 0x9279, GL_RGBA] },
   { id: 'cTFETC2_RGB',       label: 'ETC2 RGB',     kind: 'compressed', gl: 0x9274, cap: 'etc2rgb',  alpha: false, bw: 4, bh: 4, a2o: true, ktx: [0x9274, 0x9275, GL_RGB] },
   { id: 'cTFETC1_RGB',       label: 'ETC1',         kind: 'compressed', gl: 0x8D64, cap: 'etc1',     alpha: false, bw: 4, bh: 4, a2o: true, ktx: [0x8D64, 0, GL_RGB] },
   { id: 'cTFETC2_EAC_R11',   label: 'EAC R11',      kind: 'compressed', gl: 0x9270, cap: 'r11',      alpha: false, bw: 4, bh: 4, chan: 1, ktx: [0x9270, 0, GL_RED] },
   { id: 'cTFETC2_EAC_RG11',  label: 'EAC RG11',     kind: 'compressed', gl: 0x9272, cap: 'rg11',     alpha: false, bw: 4, bh: 4, chan: 2, ktx: [0x9272, 0, GL_RG] },
   { id: 'cTFPVRTC1_4_RGBA',  label: 'PVRTC1 RGBA',  kind: 'compressed', gl: 0x8C02, cap: 'pvrtc',    alpha: true,  pvrtc: true, ktx: [0x8C02, 0x8A57, GL_RGBA] },
   { id: 'cTFPVRTC1_4_RGB',   label: 'PVRTC1 RGB',   kind: 'compressed', gl: 0x8C00, cap: 'pvrtc',    alpha: false, pvrtc: true, a2o: true, ktx: [0x8C00, 0x8A55, GL_RGB] },
   { id: 'cTFRGBA32',         label: 'RGBA32',       kind: 'rgba32',     cap: null,       alpha: true,  dds: [28, 29], ktxRaw: [GL_UNSIGNED_BYTE, 1, GL_RGBA, 0x8058, 0x8C43, GL_RGBA] },
   // DXGI B5G6R5_UNORM (85) is R in 15..11 = RGB565; DXGI B4G4R4A4_UNORM (115) is A 15..12, R, G, B. KTX1: the portable GL/GLES/WebGL forms.
   { id: 'cTFRGB565',         label: 'RGB565',       kind: 'rgb565',     cap: null,       alpha: false, bpp: 2, dds: [85, 0], ktxRaw: [GL_UNSIGNED_SHORT_5_6_5, 2, GL_RGB, GL_RGB565, 0, GL_RGB] },
   { id: 'cTFBGR565',         label: 'BGR565',       kind: 'rgb565',     cap: null,       alpha: false, swapRB: true, bpp: 2, dds: [85, 0], ktxRaw: [GL_UNSIGNED_SHORT_5_6_5, 2, GL_RGB, GL_RGB565, 0, GL_RGB],
     rearrange: { dds: swapRB565, ktx: swapRB565 } },
   { id: 'cTFRGBA4444',       label: 'RGBA4444',     kind: 'rgba4444',   cap: null,       alpha: true,  bpp: 2, dds: [115, 0], ktxRaw: [GL_UNSIGNED_SHORT_4_4_4_4, 2, GL_RGBA, GL_RGBA4, 0, GL_RGBA],
     rearrange: { dds: rotr4x16 } },
   // The HDR group: usable with an HDR image, where this WebGL context can display the format.
   { id: 'cTFBC6H',              label: 'BC6H',         hdr: true, kind: 'compressed', gl: 0x8E8F, cap: 'bc6h',    bw: 4, bh: 4, dds: [95, 0], ktx: [0x8E8F, 0, GL_RGB] },
   { id: 'cTFASTC_HDR_4x4_RGBA', label: 'ASTC HDR 4x4', hdr: true, kind: 'compressed', gl: 0x93B0, cap: 'astchdr', bw: 4, bh: 4, ktx: [0x93B0, 0, GL_RGBA] },
   { id: 'cTFRGB_9E5',           label: 'RGB9E5',       hdr: true, kind: 'rgb9e5',     cap: 'rgb9e5', bpp: 4, dds: [67, 0], ktxRaw: [GL_UNSIGNED_INT_5_9_9_9_REV, 4, GL_RGB, 0x8C3D, 0, GL_RGB] },
   { id: 'cTFRGB_HALF',          label: 'RGB16F',       hdr: true, kind: 'rgb16f',     cap: 'half',   bpp: 6, ktxRaw: [GL_HALF_FLOAT, 2, GL_RGB, 0x881B, 0, GL_RGB] },
   { id: 'cTFRGBA_HALF',         label: 'RGBA16F',      hdr: true, kind: 'rgba16f',    cap: 'half',   bpp: 8, dds: [10, 0], ktxRaw: [GL_HALF_FLOAT, 2, GL_RGBA, 0x881A, 0, GL_RGBA] },
];
const HDR_SOURCE_FORMAT = FORMATS.find((f) => f.id === 'cTFRGBA_HALF');   // the HDR Source view's texels

// ---------------------------------------------------------------------------------------------------------------------------
// State
const S = {
   module: null, moduleName: '', moduleGen: 0, threadsAvailable: false, poolMax: 0, poolCur: -1,
   gl: null, view: null, canvas2d: null, contextLost: false,
   srcBytes: null, srcName: '', srcURI: '', srcRaw: null, srcNote: '', img: null, aborted: false, refused: false, userView: 0,   // userView: the View the user last picked (RGBA at start); restored when a format allows it
   hdr: false,          // S.img is an HDRImage, not an ImageFile: the HDR format group is the active one
   srcInfo: null,       // the open image, for the results: { format, size (bytes), decoder }
   fmtSaved: [-1, -1],  // the last format used in each group (LDR, HDR)
   fmtIndex: -1, busy: false, pending: false,
   last: null,       // the last successful run: { fmt, dst, w, h, desc }
   imgSel: null,     // the last accepted image selection { image, type, decoder }: restored when a load is refused as busy
   srgbSaved: null,  // the R,G,B mip sRGB boxes as they were before the normal map fix-up cleared them (null: nothing to restore)
   zoom: 1,
};

// ---------------------------------------------------------------------------------------------------------------------------
// Module loading: KTX2 Studio's logic (wasm-feature-detect threads/simd/memory64; SIMD with or without threads, wasm64 only with threads;
// ?nothreads ?nosimd ?nowasm64), pointed at the image-enabled TRANSCODER modules in ./build (see README.md).
function urlFlag(name)
{
   const v = new URLSearchParams(window.location.search).get(name);
   return (v !== null) && (v !== '0') && (v.toLowerCase() !== 'false');
}

function moduleScript(threads, wasm64, simd, debug = false)
{
   const dir = debug ? 'build_debug/' : 'build/';
   if (!threads) return dir + (simd ? 'basis_transcoder_simd.js' : 'basis_transcoder.js');
   if (wasm64) return dir + (simd ? 'basis_transcoder_threads_wasm64_simd.js' : 'basis_transcoder_threads_wasm64.js');
   return dir + (simd ? 'basis_transcoder_threads_simd.js' : 'basis_transcoder_threads.js');
}

async function loadModule()
{
   const fd = window.wasmFeatureDetect;
   const threadsOk = !urlFlag('nothreads') && !!fd && await fd.threads() && (self.crossOriginIsolated === true);
   const wasm64Ok = !!fd && await fd.memory64();
   const simdOk = !urlFlag('nosimd') && !!fd && await fd.simd();
   S.detect = { threads: !!fd && await fd.threads(), simd: !!fd && await fd.simd(), memory64: wasm64Ok, crossOriginIsolated: self.crossOriginIsolated === true };

   // Candidates in order; a hard failure (script error, BASIS() rejection, abort) moves to the next one.
   // If ?debugmodule is requested, try build_debug/ first and fall back to release build/.
   const tries = [];
   const wantDebug = urlFlag('debugmodule');
   const addDir = (dbg) => {
      const add = (t, w, s) => { const src = moduleScript(t, w, s, dbg); if (!tries.some((x) => x.src === src)) tries.push({ src, t, w, s, dbg }); };
      add(threadsOk, threadsOk && wasm64Ok && !urlFlag('nowasm64'), simdOk);
      if (threadsOk) { add(true, false, simdOk); add(true, false, false); }
      add(false, false, simdOk);
      add(false, false, false);
   };
   if (wantDebug) addDir(true);
   addDir(false);

   S.threadsReason = !fd ? 'wasm-feature-detect missing' : urlFlag('nothreads') ? '?nothreads' :
      (self.crossOriginIsolated !== true) ? 'the page is not cross-origin isolated (needs COOP/COEP headers and HTTPS or localhost)' : '';
   tryLoad(tries, 0);
}

function tryLoad(tries, i)
{
   const gen = ++S.moduleGen;
   if (i >= tries.length)
   {
      const dirs = urlFlag('debugmodule') ? 'webgl/basisu_image/build_debug or build' : 'webgl/basisu_image/build';
      setBanner('No module found. Build the image-enabled transcoder modules into ' + dirs + ' (see README.md).', true);
      $('badge-module').textContent = 'module not built';
      updateDownloadUI();   // stays grayed: nothing to download
      return;
   }
   const c = tries[i];
   let settled = false;
   let startupTimer = null;
   let modCfg = null;
   const clearTimers = () => { clearTimeout(slowTimer); if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; } };
   const terminateSpawnedWorkers = (m) => {
      const tgt = m || modCfg;
      try { if (tgt && typeof tgt.setGlobalJobPoolThreads === 'function') tgt.setGlobalJobPoolThreads(0); } catch (_) {}
      try { if (tgt && tgt.PThread && typeof tgt.PThread.terminateAllThreads === 'function') tgt.PThread.terminateAllThreads(); } catch (_) {}
   };
   const next = (why, skipThreaded = false) =>
   {
      if (settled || gen !== S.moduleGen) return;
      settled = true;
      clearTimers();
      terminateSpawnedWorkers();
      log(why);
      let nextIdx = i + 1;
      if (skipThreaded) {
         while (nextIdx < tries.length && tries[nextIdx].t && tries[nextIdx].dbg === c.dbg) nextIdx++;
      }
      tryLoad(tries, nextIdx);
   };
   // Show a slow-load notice if a single-threaded module takes a long time; for threaded modules,
   // guard startup with a two-stage timer (60s outer fetch+startup cap, tightened in preRun to 15s
   // after .wasm finishes downloading so slow networks don't false-timeout while dead workers do).
   const slowTimer = setTimeout(() =>
   {
      if (gen !== S.moduleGen || S.module) return;
      const b = $('banner');
      setBanner('Still loading ' + c.src + '… If this never finishes (e.g. on a phone), ', false);
      const a = document.createElement('a');
      const u = new URL(window.location.href); u.searchParams.set('nothreads', '1');
      a.href = u.toString(); a.textContent = 'use the single-threaded module (?nothreads)';
      b.appendChild(a);
   }, 30000);

   window.BASIS = undefined;   // so a missing .js served as HTML can't reuse the previous factory
   const script = document.createElement('script');
   script.src = c.src;
   script.onerror = () => next('could not load ' + c.src + ' (not built?)');
   script.onload = () =>
   {
      if (gen !== S.moduleGen) return;
      const factory = window.BASIS;   // read now: the next script would redefine it
      if (typeof factory !== 'function') { next(c.src + ' did not define BASIS (not a module?)'); return; }
      const armStartupTimer = (ms, label) => {
         if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; }
         if (settled || gen !== S.moduleGen) return;
         startupTimer = setTimeout(() => next(c.src + ' ' + label + ' timed out after ' + ms + ' ms', true), ms);
      };
      if (c.t) armStartupTimer(60000, 'threaded download/startup');
      modCfg = {
         preRun: c.t ? [() => armStartupTimer(15000, 'pthread worker startup')] : [],
         print: (t) => log(t),
         printErr: (t) =>
         {
            log(t, true);
            if (!settled && c.t && typeof t === 'string' && t.indexOf('worker sent an error!') !== -1)
               next(c.src + ' pthread worker failed during startup: ' + t, true);
         },
         onAbort: (what) =>
         {
            if (gen !== S.moduleGen) return;
            log('module abort: ' + what, true);
            if (!settled) { next(c.src + ' aborted while starting'); return; }   // a startup abort is a hard failure: try the next module
            S.aborted = true;
            S.module = null;
            document.querySelectorAll('.sidebar button, .sidebar select, .sidebar input, .toolbar select, .toolbar input').forEach((el) => el.disabled = true);
            $('sheet-toggle').disabled = false; $('btn-report').disabled = false; $('chk-debug').disabled = false;   // still useful after an abort
            setBanner('The module aborted (probably out of memory). Reload the page.', true);
         },
      };
      let p;
      try
      {
         p = factory(modCfg);
      }
      catch (e) { next('starting ' + c.src + ' failed: ' + e.message); return; }
      p.then((m) =>
      {
         if (settled || gen !== S.moduleGen)
         {
            terminateSpawnedWorkers(m);
            return;
         }
         settled = true;
         clearTimers();
         S.module = m;
         S.moduleName = c.src.replace(/^.*\//, '').replace('.js', '');
         S.moduleIsDebug = !!c.dbg;
         if (urlFlag('debugmodule') && !c.dbg)
            log('build_debug/ module unavailable; fell back to release ' + c.src);
         try { onModuleReady(c); }
         catch (e) { log('module setup failed: ' + e.message, true); setBanner('Module setup failed: ' + e.message, true); updateDownloadUI(); }
      }, (err) => next('instantiating ' + c.src + ' failed: ' + err));
   };
   document.head.appendChild(script);
}

function onModuleReady(c)
{
   const M = S.module;
   setBanner('');
   S.poolMax = (typeof M.BASISU_WASM_PTHREAD_POOL_SIZE === 'number') ? M.BASISU_WASM_PTHREAD_POOL_SIZE : 0;
   S.threadsAvailable = c.t && S.poolMax > 0;
   if (S.threadsAvailable && M.initializeBasisMT)
      M.initializeBasisMT(0);
   else
      M.initializeBasis();
   S.poolCur = 0;

   $('badge-module').textContent = S.moduleName + (c.dbg ? ' (DEBUG)' : '');
   $('badge-features').textContent = (c.w ? 'WASM64' : 'WASM32') + ' \u00b7 threads ' + (c.t ? 'on' : 'off') + ' \u00b7 SIMD ' + (c.s ? 'on' : 'off');
   if (typeof M.getBuildInfo === 'function')
   {
      const bi = M.getBuildInfo();
      const biEl = $('build-info');
      if (biEl) biEl.textContent = bi;
      log('Build info: ' + bi);
   }
   if (!M.transcoderSupportsImageInput || !M.transcoderSupportsImageInput())
   {
      setBanner('This module was built without the image API (BASISU_IMAGE_INPUT=OFF: stub API). See README.md.', true);
      return;
   }
   setupThreadsUI(c);
   S.libjpegVersion = libjpegVersion(S.module);
   log('Optional decoder libjpeg: ' + (S.libjpegVersion || 'disabled in this build (default; Wuffs decodes JPEG)'));
   S.libjxlVersion = (typeof M.getImageLibJXLVersion === 'function') ? String(M.getImageLibJXLVersion() || '') : '';
   S.hasJXL = !!M.image_format.cJXL && M.isImageInputSupported(M.image_format.cJXL.value);
   log('Optional decoder libjxl: ' + (S.hasJXL ? S.libjxlVersion : 'disabled in this build (default; optional)'));
   S.hasHDR = (typeof M.transcoderSupportsHDRImageInput === 'function') && M.transcoderSupportsHDRImageInput();
   setupImageTypeUI();
   setupProceduralUI();
   setupHDRImagesUI();
   setupDecoderUI();
   setupSwizzleUI();
   initGL();
   buildFormatList();
   loadBuiltin();
}

// ---------------------------------------------------------------------------------------------------------------------------
// Swizzle UI: four selects, the source of output R, G, B, A: Default (the module's cImageSwizzleDefault, -1), a source channel R/G/B/A (0-3), or the
// constants 0 and 255 (cImageSwizzleZero / cImageSwizzleOne).
const SW_IDS = ['sel-sw0', 'sel-sw1', 'sel-sw2', 'sel-sw3'];
function swizzleDefault() { return (S.module && typeof S.module.cImageSwizzleDefault === 'number') ? S.module.cImageSwizzleDefault : -1; }
const identitySwizzle = () => [0, 1, 2, 3].map(() => swizzleDefault());
function swizzleConst(name, fallback) { return (S.module && typeof S.module[name] === 'number') ? S.module[name] : fallback; }
function setupSwizzleUI()
{
   const def = String(swizzleDefault());
   for (const id of SW_IDS)
   {
      const sel = $(id);
      sel.options[0].value = def;
      sel.options[5].value = String(swizzleConst('cImageSwizzleZero', 4));
      sel.options[6].value = String(swizzleConst('cImageSwizzleOne', 5));
      sel.value = def;
   }
}
// The swizzle the selects ask for (the page offers only valid values: Default, 0-3, or the two constants).
function currentSwizzle() { return SW_IDS.map((id) => Number($(id).value)); }
// Resolved letters of a swizzle (output R,G,B,A), e.g. "gbra" or "rgb1"; Default = the slot's own channel, '0' / '1' = the constants 0 / 255.
function swizzleLetters(sw)
{
   const zero = swizzleConst('cImageSwizzleZero', 4), one = swizzleConst('cImageSwizzleOne', 5);
   return sw.map((v, i) => (v === zero) ? '0' : (v === one) ? '1' : 'rgba'[(v >= 0 && v <= 3) ? v : i]).join('');
}
function isIdentitySwizzle(sw) { return swizzleLetters(sw) === 'rgba'; }
// The swizzle of the last successful transcode (what every later compare/display step uses), or the identity before any.
function lastSwizzle() { return S.last ? S.last.sw : identitySwizzle(); }
// Does the swizzled image have alpha? Always the image API's answer (getSwizzledHasAlpha()), never re-derived here.
function swizzledHasAlpha(sw) { return !!(S.img && S.img.getSwizzledHasAlpha(sw[0], sw[1], sw[2], sw[3])); }

// ---------------------------------------------------------------------------------------------------------------------------
// Threads UI
// The slider sets the job pool's worker count; the transcode also runs on the calling thread, so total = workers + 1.
function threadsText(workers) { const w = Number(workers); return (w + 1) + ' total (' + w + ' worker' + (w === 1 ? '' : 's') + ' + caller)'; }

function setupThreadsUI(c)
{
   const hc = navigator.hardwareConcurrency || 4;
   const rng = $('rng-threads');
   // A non-threaded module: the threads controls are disabled and grayed out (labels included), and the count shows the single thread.
   $('chk-threads').closest('label').classList.toggle('ctl-off', !S.threadsAvailable);
   rng.closest('label').classList.toggle('ctl-off', !S.threadsAvailable);
   if (!S.threadsAvailable)
   {
      $('chk-threads').checked = false;
      $('chk-threads').disabled = true;
      rng.disabled = true;
      $('threads-value').textContent = '1 (no threads)';
      $('threads-hint').textContent = 'This module has no threads' + (S.threadsReason ? ' (' + S.threadsReason + ')' : (c.t ? '' : ' (non-threaded module)')) + '.';
      $('badge-threads').textContent = 'no threads';
      return;
   }
   rng.max = String(S.poolMax);
   // Default: up to 7 extra threads (8 total), fewer on smaller CPUs; the slider goes up to the module's pool size.
   const DEFAULT_EXTRA_THREADS = 7;
   rng.value = String(Math.max(1, Math.min(hc - 1, DEFAULT_EXTRA_THREADS, S.poolMax)));
   $('threads-value').textContent = threadsText(rng.value);
   $('chk-threads').checked = true;
   $('badge-threads').textContent = 'threads available (' + S.poolMax + ' max)';
   $('threads-hint').textContent = 'Note: RGBA32, 565, 4444 and small images always transcode serially.';
}

function setupDecoderUI()
{
   const M = S.module, sel = $('sel-decoder');
   for (const o of sel.options)
   {
      const ok = M.isImageInputSupported(M.image_format.cJPEG.value, Number(o.value));
      o.disabled = !ok;
      if (!ok && o.value === '2') o.textContent = 'libjpeg (not compiled into this module)';
      if (ok && o.value === '2' && S.libjpegVersion) o.textContent = S.libjpegVersion;   // e.g. "libjpeg-turbo 3.2.1"
   }
}

// The JPEG XL test image type is offered only when this module can decode JPEG XL (an option is added, not hidden: Safari shows hidden options).
function setupImageTypeUI()
{
   const sel = $('sel-image-type');
   if (!S.hasJXL || [...sel.options].some((o) => o.value === 'jxl')) return;
   const o = document.createElement('option'); o.value = 'jxl'; o.textContent = 'JPEG XL';
   sel.insertBefore(o, sel.querySelector('option[value="qoi"]'));
   o.title = TIPS['sel-image-type/jxl'];
}

// "Wuffs", or the transcoder-reported libjpeg variant ("libjpeg-turbo 3.2.1") for the libjpeg decoder, or libjxl's ("libjxl 0.13.0") for JPEG XL.
function decoderLabel(d)
{
   const D = S.module.jpeg_decoder;
   if (d === D.cNone?.value) return 'none (raw pixels)';
   if (d === D.cLibJXL?.value) return S.libjxlVersion || 'libjxl';
   if (d === D.cLibJPEG?.value) return S.libjpegVersion || 'libjpeg';
   if (d === D.cWuffs?.value) return 'Wuffs';
   if (d === D.cAuto?.value) return 'auto';
   return String(d);
}

// Which jpeglib the module was built with: "libjpeg-turbo x.y.z", "libjpeg 9.6" (IJG 9f), or '' (not compiled in / older module).
function libjpegVersion(M)
{
   return (typeof M.getImageLibJPEGVersion === 'function') ? String(M.getImageLibJPEGVersion() || '') : '';
}

// ---------------------------------------------------------------------------------------------------------------------------
// WebGL (KTX2 Studio's approach): WebGL2 if available (RGB9E5 needs it), else WebGL1. Context loss handled as in KTX2 Studio.
const getGL = (canvas, attrs) => canvas.getContext('webgl2', attrs) || canvas.getContext('webgl', attrs);

function initGL()
{
   const canvas = $('canvas');
   const attrs = { antialias: false, depth: false, stencil: false, alpha: false, preserveDrawingBuffer: false };
   let why = '';   // logged only if WebGL1 fails too
   canvas.addEventListener('webglcontextcreationerror', (e) => { why = e.statusMessage || '(no message)'; }, false);
   const gl = getGL(canvas, attrs);
   if (!gl)
   {
      if (why) log('WebGL context creation error: ' + why, true);
      setBanner('WebGL is not available: transcoding, timing and downloads still work; display uses a 2D canvas (RGBA32).', false);
      S.gl = null; S.view = null;
      $('badge-gpu').textContent = 'no WebGL';
      return;
   }
   S.gl = gl;
   try { S.view = new GLView(gl); }
   catch (e)
   {
      // This canvas is bound to WebGL and can't give the 2D fallback a context: swap in a fresh clone (it's always looked up by id).
      log('WebGL setup failed: ' + e.message, true);
      S.gl = null; S.view = null;
      canvas.replaceWith(canvas.cloneNode(false));
      $('badge-gpu').textContent = 'no WebGL';
      showWebGLInfo();
      return;
   }
   showWebGLInfo();

   if (!canvas._lossHandlers)
   {
      canvas._lossHandlers = true;
      canvas.addEventListener('webglcontextlost', (e) => { e.preventDefault(); S.contextLost = true; setBanner('GPU context lost, waiting for restore; reload if it doesn\'t return.', true); showWebGLInfo(); }, false);
      canvas.addEventListener('webglcontextrestored', () =>
      {
         S.contextLost = false;
         const gl2 = getGL(canvas, attrs);
         if (!gl2 || gl2.isContextLost()) { S.contextLost = true; return; }
         S.gl = gl2;
         try { S.view = new GLView(gl2); } catch (err) { S.view = null; log('GPU context restore failed: ' + err.message, true); setBanner('GPU context restore failed: ' + err.message, true); return; }
         setBanner('');
         showWebGLInfo();
         if (S.hdr) { pickFormat(); updateOptionUI(); }   // which HDR formats are usable depends on the context
         buildFormatList();   // the user's format is kept; if the restored context can't display it, the source is shown with the overlay
         runTranscode();
      }, false);
   }
}

function showWebGLInfo()
{
   const lines = [];
   if (!S.view) { lines.push('No WebGL context.'); }
   else if (S.contextLost) { lines.push('Context lost.'); }
   else
   {
      const i = S.view.caps.info;
      $('badge-gpu').textContent = i.unmaskedRenderer || i.renderer;
      lines.push('VERSION: ' + i.version, 'SHADING_LANGUAGE_VERSION: ' + i.glsl, 'VENDOR: ' + i.vendor, 'RENDERER: ' + i.renderer,
         'UNMASKED_VENDOR_WEBGL: ' + (i.unmaskedVendor === null ? (i.renderer === 'WebKit WebGL' ? 'not exposed by this browser' : 'not queried (RENDERER is not masked)') : i.unmaskedVendor),
         'UNMASKED_RENDERER_WEBGL: ' + (i.unmaskedRenderer === null ? (i.renderer === 'WebKit WebGL' ? 'not exposed by this browser' : 'not queried (RENDERER is not masked)') : i.unmaskedRenderer),
         'MAX_TEXTURE_SIZE: ' + i.maxTextureSize, 'MAX_RENDERBUFFER_SIZE: ' + i.maxRenderbufferSize, 'MAX_VIEWPORT_DIMS: ' + i.maxViewportDims.join('x'),
         'highp float in fragment shaders: ' + i.highpFloat, 'ASTC profiles: ' + (S.view.caps.astcProfiles.join(', ') || 'none'),
         'ETC1 displayed via the ETC2 RGB8 enum: ' + !!S.view.caps.etc1ViaEtc2,
         'Context attributes: ' + JSON.stringify(i.contextAttributes), 'Extensions (' + i.extensions.length + '): ' + i.extensions.join(' '));
   }
   lines.push('', 'Module: ' + S.moduleName, 'libjpeg (reported by the transcoder): ' + (S.libjpegVersion || 'none'), 'libjxl (reported by the transcoder): ' + (S.libjxlVersion || 'none'), 'crossOriginIsolated: ' + (self.crossOriginIsolated === true), 'isSecureContext: ' + (self.isSecureContext === true),
      'WASM detection: ' + JSON.stringify(S.detect || {}), 'navigator.hardwareConcurrency: ' + navigator.hardwareConcurrency,
      'User agent: ' + navigator.userAgent);
   $('webgl-info-text').textContent = lines.join('\n');
}

function gpuCan(f)
{
   if (!S.view || S.contextLost) return false;
   if (!f.cap) return true;   // uncompressed: every WebGL context can upload these
   return !!S.view.caps.has[f.cap];
}

// ---------------------------------------------------------------------------------------------------------------------------
// Format list: an LDR and an HDR group. The open image decides which one is usable; the other is grayed out.
function isPow2(v) { return v > 0 && (v & (v - 1)) === 0; }

function formatUsable(f)
{
   if (!S.img || !S.module) return { ok: false, why: '' };
   if (!!f.hdr !== S.hdr) return { ok: false, why: '', tip: f.hdr ? 'HDR formats need an HDR image: an .exr file, an Ultra HDR .jpg or the procedural HDR image.' : 'LDR formats need an LDR image.' };
   const M = S.module, tf = M.transcoder_texture_format[f.id].value;
   if (!S.img.isTranscodeFormatSupported(tf)) return { ok: false, why: 'not supported' };
   const [w, h] = mip0Size();
   if (f.pvrtc && (!isPow2(w) || !isPow2(h) || w !== h)) return { ok: false, why: 'needs square power-of-2 size' };
   if (f.hdr && !(S.view && S.view.caps.has[f.cap]))
      return { ok: false, why: 'Unsupported', tip: "This WebGL context can't display this format, so it isn't transcoded. Display: Source works on every device." };
   return { ok: true, why: '' };
}

function buildFormatList()
{
   $('format-list').textContent = '';
   $('format-list-hdr').textContent = '';
   FORMATS.forEach((f, i) =>
   {
      const li = document.createElement('li');
      const u = formatUsable(f);
      const name = document.createElement('span');
      name.textContent = f.label;
      const tag = document.createElement('span');
      if (!u.ok)
      {
         tag.className = 'tag na'; tag.textContent = u.why || '—'; li.classList.add('disabled');
         tag.title = u.tip ? u.tip : (u.why === 'needs square power-of-2 size') ? "PVRTC1 needs square power-of-2 width and height (required by Apple Metal / WebGL). This image can't be transcoded to it here." : "This module can't transcode this image to this format.";
      }
      else if (gpuCan(f))
      {
         tag.className = 'tag gpu'; tag.textContent = 'GPU';
         tag.title = "This WebGL context can display this format, so the viewer shows the GPU's own decode of the transcoded texture.";
      }
      else
      {
         tag.className = 'tag nogpu'; tag.textContent = 'No GPU support';
         tag.title = "This WebGL context can't display this format. It is still transcoded, timed and downloadable, but the viewer shows the source image with an overlay, and PSNR is n/a.";
      }
      li.title = u.tip || '';
      li.append(name, tag);
      li.addEventListener('click', () => { if (formatUsable(f).ok) selectFormat(i); });
      if (i === S.fmtIndex) li.classList.add('selected');
      $(f.hdr ? 'format-list-hdr' : 'format-list').appendChild(li);
   });
}

// The default: the first usable format the GPU displays natively, alpha-aware (the order below, from the plan).
function defaultFormatIndex()
{
   if (S.hdr)   // -1: this GPU displays no HDR format, so only the Source is shown
   {
      const id = ['cTFASTC_HDR_4x4_RGBA', 'cTFBC6H', 'cTFRGB_9E5', 'cTFRGBA_HALF', 'cTFRGB_HALF'].find((n) => formatUsable(FORMATS.find((f) => f.id === n)).ok);
      return FORMATS.findIndex((f) => f.id === id);
   }
   // Plan 4.1 preference order: the first one this GPU can display wins; RGBA32 otherwise. Decided from the FILE's alpha (at load, before any
   // swizzle is chosen), not getSwizzledHasAlpha().
   const hasAlpha = S.img && S.img.getHasAlpha();
   const order = hasAlpha ? ['cTFASTC_4x4_RGBA', 'cTFBC7_RGBA', 'cTFETC2_RGBA', 'cTFBC3_RGBA', 'cTFPVRTC1_4_RGBA']
                          : ['cTFASTC_4x4_RGBA', 'cTFBC7_RGBA', 'cTFETC2_RGB', 'cTFBC1_RGB', 'cTFETC1_RGB', 'cTFPVRTC1_4_RGB'];
   for (const id of order)
   {
      const i = FORMATS.findIndex((f) => f.id === id);
      if (i < 0) continue;
      const f = FORMATS[i];
      if (formatUsable(f).ok && gpuCan(f)) return i;
   }
   return FORMATS.findIndex((f) => f.id === 'cTFRGBA32');
}

// The format for the open image: the current one, else the last one used in the image's group, else the group's default.
function pickFormat()
{
   const g = S.hdr ? 1 : 0;
   if (S.fmtIndex < 0 || !!FORMATS[S.fmtIndex].hdr !== S.hdr) S.fmtIndex = S.fmtSaved[g];
   if (S.fmtIndex < 0 || !formatUsable(FORMATS[S.fmtIndex]).ok) S.fmtIndex = defaultFormatIndex();
   S.fmtSaved[g] = S.fmtIndex;
}

function selectFormat(i)
{
   if (!S.module) return;   // not loaded yet, or aborted
   S.fmtIndex = S.fmtSaved[S.hdr ? 1 : 0] = i;
   buildFormatList();
   updateOptionUI();
   runTranscode();
}

for (const id of ['format-list', 'format-list-hdr']) $(id).addEventListener('keydown', (e) =>
{
   if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
   e.preventDefault();
   const dir = e.key === 'ArrowDown' ? 1 : -1;
   let i = S.fmtIndex;
   for (let n = 0; n < FORMATS.length; n++)
   {
      i = (i + dir + FORMATS.length) % FORMATS.length;
      if (formatUsable(FORMATS[i]).ok) { selectFormat(i); return; }
   }
});

// ---------------------------------------------------------------------------------------------------------------------------
// Images
let g_manifest = [];
// image_format enum names -> display names. Values always come from the module (Module.image_format.cXXX.value), never hardcoded.
const FORMAT_LABELS = new Map([['cJPEG', 'JPEG'], ['cPNG', 'PNG'], ['cWebP', 'WebP'], ['cJXL', 'JPEG XL'], ['cQOI', 'QOI'], ['cTGA', 'TGA'], ['cBMP', 'BMP'], ['cGIF', 'GIF'], ['cRGBA32', 'Raw RGBA']]);
// File extensions -> image_format enum names.
const EXT_FORMATS = new Map([['jpg', 'cJPEG'], ['jpeg', 'cJPEG'], ['jfif', 'cJPEG'], ['png', 'cPNG'], ['webp', 'cWebP'], ['jxl', 'cJXL'], ['qoi', 'cQOI'], ['tga', 'cTGA'], ['bmp', 'cBMP'], ['gif', 'cGIF']]);

// An image_format value (ImageFile.getFormat()) -> its display name ('?' if unknown).
function formatName(v)
{
   const IF = S.module.image_format;
   for (const [k, label] of FORMAT_LABELS) if (IF[k] && IF[k].value === v) return label;
   return '?';
}

// Procedural test images: raw RGBA pixels made here, opened with ImageFile.fromRGBA32() (no file, no decoder). 253 x 189: not a multiple of 4.
const PROC_IMAGES = [{ id: 'proc:opaque', label: 'Procedural RGBA (opaque)', alpha: false }, { id: 'proc:alpha', label: 'Procedural RGBA (alpha)', alpha: true }];
const PROC_W = 253, PROC_H = 189;
// Quadrants: smooth RGB gradients; 1-pixel checker and lines; solid color blocks (edges off the 4x4 grid); rings + thin diagonals.
// alpha: the same colors with a horizontal alpha ramp, round holes (alpha 0), solid alpha 0/128/255 blocks, and a vertical ramp with checker holes.
function makeProcedural(alpha)
{
   const w = PROC_W, h = PROC_H, hw = w >> 1, hh = h >> 1, px = new Uint8Array(w * h * 4);
   const SOLID = [[255, 0, 0], [0, 255, 0], [0, 0, 255], [255, 255, 0], [0, 255, 255], [255, 0, 255], [255, 255, 255], [0, 0, 0]];
   for (let y = 0; y < h; y++)
      for (let x = 0; x < w; x++)
      {
         let r, g, b, a = 255;
         if (y < hh && x < hw)
         {
            r = Math.round(x * 255 / (hw - 1)); g = Math.round(y * 255 / (hh - 1)); b = 255 - ((r + g) >> 1);
            if (alpha) a = Math.round(x * 255 / (hw - 1));
         }
         else if (y < hh)
         {
            const c = (y < (hh >> 1)) ? (((x + y) & 1) ? 255 : 0) : 0;
            r = g = b = c;
            if (y >= (hh >> 1)) { const k = x % 3; r = (k === 0) ? 255 : 16; g = (k === 1) ? 255 : 16; b = (k === 2) ? 255 : 16; if (y & 1) { r = g = b = 128; } }
            if (alpha) { const dx = ((x - hw) % 24) - 12, dy = (y % 24) - 12; a = (dx * dx + dy * dy < 49) ? 0 : 255; }
         }
         else if (x < hw)
         {
            const i = ((((x * 3) / hw) | 0) + 3 * ((((y - hh) * 3) / (h - hh)) | 0)) & 7;
            [r, g, b] = SOLID[i];
            if (alpha) a = [0, 128, 255][i % 3];
         }
         else
         {
            const dx = x - (hw + (w - hw) / 2), dy = y - (hh + (h - hh) / 2), d = Math.sqrt(dx * dx + dy * dy);
            r = g = b = Math.round(127.5 + 127.5 * Math.sin(d * d / 40));
            if (((x - y) % 9) === 0) { r = 255; g = 64; b = 0; }
            if (alpha) a = ((x >> 2) + (y >> 2)) & 1 ? Math.round((y - hh) * 255 / (h - hh - 1)) : 0;
         }
         const o = (y * w + x) * 4;
         px[o] = r; px[o + 1] = g; px[o + 2] = b; px[o + 3] = a;
      }
   return px;
}

// Adds the procedural entries to the Built-in test image list (disabled if the module has no ImageFile.fromRGBA32()).
function setupProceduralUI()
{
   const sel = $('sel-image'), ok = !!S.module.ImageFile && (typeof S.module.ImageFile.fromRGBA32 === 'function');
   for (const p of PROC_IMAGES)
   {
      let o = sel.querySelector('option[value="' + p.id + '"]');
      if (!o) { o = document.createElement('option'); o.value = p.id; o.textContent = p.label; sel.appendChild(o); }
      o.disabled = !ok;
      o.title = ok ? TIPS['sel-image/proc'] : 'This module has no ImageFile.fromRGBA32().';
   }
}

// HDR images: one procedural image, KTX2 Studio's .exr test images (read through the basisu_exr module) and Ultra HDR JPEGs (the basisu_uhdr module).
const PROC_HDR = { id: 'proc:hdr', label: 'Procedural HDR' };
const HDR_FILES = [
   ...['CandleGlass.exr', 'desk.exr', 'MtTamWest.exr', 'sponza.exr', 'atrium.exr', 'backyard.exr', 'memorial.exr', 'yucca.exr', 'Tree.exr']
      .map((n) => ({ id: 'exr:' + n, label: n, url: '../ktx2_studio/assets/' + n, tip: 'sel-image/exr' })),
   ...['lamps.jpg', 'desert_wanda.jpg', 'train_station_night.jpg', 'Ultra_HDR_Samples_Originals_05.jpg', 'spruit_sunrise_2k.hdr.jpg', 'royal_esplanade_2k.hdr.jpg', 'apple_gainmap_new.jpg']
      .map((n) => ({ id: 'uhdr:' + n, label: n, url: 'assets/ultra_hdr/' + n, tip: 'sel-image/uhdr' })),
];
// Linear light RGB, 253 x 189. Top half: white, red, green and blue ramps, each from 2^-8 on the left to 2^8 on the right (exponential).
// Bottom half: a colored gradient (0 to 4) with a round spot: 65504, the brightest half float, falling off to the gradient.
function makeProceduralHDR()
{
   const w = PROC_W, h = PROC_H, hh = h >> 1, px = new Float32Array(w * h * 3);
   const sx = (w * 3) >> 2, sy = hh + ((h - hh) >> 1);
   for (let y = 0; y < h; y++)
      for (let x = 0; x < w; x++)
      {
         const o = (y * w + x) * 3;
         if (y < hh)
         {
            const v = Math.pow(2, x * 16 / (w - 1) - 8), band = (y * 4 / hh) | 0;
            for (let c = 0; c < 3; c++) px[o + c] = (band === 0 || band === c + 1) ? v : 0;
            continue;
         }
         const d2 = (x - sx) * (x - sx) + (y - sy) * (y - sy), spot = 65504 * Math.exp(-Math.max(0, d2 - 25) / 40);
         const u = x * 4 / (w - 1), v = (y - hh) * 4 / (h - hh - 1);
         px[o] = Math.min(65504, u + spot); px[o + 1] = Math.min(65504, v + spot); px[o + 2] = Math.min(65504, 4 - u + spot);
      }
   return { pixels: px, width: w, height: h, numComps: 3 };
}

function setupHDRImagesUI()
{
   const sel = $('sel-image');
   for (const p of [PROC_HDR, ...HDR_FILES])
   {
      let o = [...sel.options].find((x) => x.value === p.id);
      if (!o) { o = document.createElement('option'); o.value = p.id; o.textContent = p.label; sel.appendChild(o); }
      o.disabled = !S.hasHDR;
      o.title = !S.hasHDR ? 'This module was built without the HDR image API.' : TIPS[p.tip || 'sel-image/proc-hdr'];
   }
}

// The basisu_exr module (webgl/exr: tinyexr), loaded on the first .exr. Resolves to its factory; rejects if it isn't there (the next .exr tries again).
let g_exrFactory = null;
function loadExrFactory()
{
   if (g_exrFactory) return Promise.resolve(g_exrFactory);
   return new Promise((resolve, reject) =>
   {
      const script = document.createElement('script');
      const failed = () => { script.remove(); reject(new Error("the EXR module isn't available (build.sh basisu_exr, see README.md)")); };
      script.src = '../exr/build/basisu_exr.js';
      script.onerror = failed;
      script.onload = () => { if (typeof window.BASISU_EXR !== 'function') { failed(); return; } g_exrFactory = window.BASISU_EXR; resolve(g_exrFactory); };
      document.head.appendChild(script);
   });
}

// .exr bytes -> { pixels, width, height, numComps }. Throws an Error with the reason. Each file gets its own module instance, dropped afterwards: whatever
// a bad file does to it (even an abort) ends there, and its memory is freed.
async function decodeEXR(bytes)
{
   const factory = await loadExrFactory();
   let r = null;
   try { r = (await factory({ print: (t) => log(t), printErr: (t) => log(t) })).decodeEXR(bytes); }
   catch (e) { log('basisu_exr: ' + e); throw new Error('the EXR decoder failed (a corrupt file, or out of memory)'); }
   if (!r) throw new Error('could not read it as EXR (corrupt, unsupported, or too large)');
   return { pixels: r.pixels, width: r.width, height: r.height, numComps: 4 };
}

// Ultra HDR (gain map) JPEG: the basisu_uhdr module (webgl/uhdr: libultrahdr), loaded at page start because every JPEG goes to it first: only libultrahdr can
// say whether a JPEG is an Ultra HDR one. g_uhdr: the promise of a module instance, or of null if there is none (not built, or it failed to load). It never
// rejects, so an ordinary JPEG always opens.
let g_uhdr = null;
function startUltraHDR()
{
   g_uhdr = new Promise((resolve, reject) =>
   {
      if (typeof window.BASISU_UHDR === 'function') { resolve(); return; }
      const script = document.createElement('script');
      script.src = '../uhdr/build/basisu_uhdr.js';
      script.onerror = () => reject(new Error("the basisu_uhdr module isn't available (build.sh basisu_uhdr, see README.md)"));
      script.onload = () => resolve();
      document.head.appendChild(script);
   }).then(() => window.BASISU_UHDR({ print: (t) => debug(t), printErr: (t) => debug(t) })).catch((e) =>
   {
      log('Ultra HDR: not available: ' + (e.message || e));
      return null;
   });
   g_uhdr.then((M) =>
   {
      $('help-uhdr').textContent = M ? 'available' : 'not available (a .jpg always opens as LDR)';
      $('btn-open').title = TIPS['btn-open'] + (M ? '' : ' Ultra HDR: not available.');
   });
}

// A JPEG's bytes -> { halfs, width, height, numComps, tip }, or null: not an Ultra HDR file, or no module. Throws an Error with the reason if libultrahdr
// couldn't decode an Ultra HDR file. Either way the caller then opens it as an ordinary (LDR) JPEG.
async function decodeUltraHDR(bytes)
{
   const M = await g_uhdr;
   if (!M) return null;
   let r = null;
   try { r = M.decodeUltraHDR(bytes); }
   catch (e) { log('basisu_uhdr: ' + e); r = { error: 'a corrupt file, or out of memory' }; }
   if (!r) return null;   // an ordinary JPEG: the module is kept for the next one
   startUltraHDR();   // a new instance for the next file: this one may have aborted, and its memory never shrinks
   if (r.error) throw new Error(r.error);
   return { halfs: r.halfs, width: r.width, height: r.height, numComps: 4, tip: 'An SDR JPEG with a gain map, decoded to its full HDR rendition. Gamut: ' + r.gamut +
      ' (not converted). Made for a display boost up to ' + r.maxBoost.toFixed(1) + 'x SDR white.' +
      (r.maxBoost > 10000 / 203 ? ' libultrahdr clips at 49.3x (10,000 nits).' : '') };
}

// Opens a file's bytes (called while busy): an HDR file through its decoder module, everything else through ImageFile.
async function openFileBytes(bytes, name, uri)
{
   const ext = name.slice(name.lastIndexOf('.') + 1).toLowerCase();
   let hdr = null, info = null, err = '', note = '';
   if (ext === 'exr')
   {
      try { hdr = await decodeEXR(bytes); }
      catch (e) { err = name + ': ' + e.message + '.'; }
      info = { format: 'EXR', size: bytes.length, decoder: 'tinyexr' };
   }
   else if (EXT_FORMATS.get(ext) === 'cJPEG' && S.hasHDR)
   {
      try { hdr = await decodeUltraHDR(bytes); }
      catch (e) { note = name + ": libultrahdr failed, so it's opened as an ordinary JPEG (" + e.message + ').'; log(note); }
      info = { format: 'Ultra HDR JPEG', size: bytes.length, decoder: 'libultrahdr' };
   }
   setBusy(false);
   if (err) failImage(err);
   else if (hdr) setHDRSource(hdr, name, uri, info);
   else setSource(bytes, name, uri, null, note);   // the format comes from the file extension only; anything else is an error
}

async function loadManifest()
{
   try { const r = await fetch('assets/manifest.json'); g_manifest = await r.json(); }
   catch (e) { log('could not load assets/manifest.json: ' + e, true); g_manifest = []; }
   const sel = $('sel-image');
   sel.textContent = '';
   for (const m of g_manifest) { const o = document.createElement('option'); o.value = m.name; o.textContent = m.name; sel.appendChild(o); }
   const def = g_manifest.findIndex((m) => m.name === 'kodim23');
   if (def >= 0) sel.selectedIndex = def;
}

function formatFromName(name)
{
   const dot = name.lastIndexOf('.');
   if (dot < 0) return 0;   // no extension: an error
   const k = EXT_FORMATS.get(name.slice(dot + 1).toLowerCase());
   const e = k ? S.module.image_format[k] : undefined;
   return e ? e.value : 0;   // 0 (cInvalid): an error
}

// While a fetch or a transcode is running, the controls that change the image are disabled (an image can't change under a run).
const IMAGE_CONTROLS = ['sel-image', 'sel-image-type', 'btn-open', 'sel-decoder'];
function setBusy(b)
{
   S.busy = b;
   for (const id of IMAGE_CONTROLS) $(id).disabled = b || S.aborted || (S.hdr && id === 'sel-decoder');
}

// A refused load puts the image controls back to the last accepted selection (a slider PSNR pass sets S.busy without disabling them).
function refuseWhileBusy()
{
   S.refused = true;
   if (S.imgSel)
   {
      $('sel-image').value = S.imgSel.image;
      $('sel-image-type').value = S.imgSel.type;
      $('sel-decoder').value = S.imgSel.decoder;
   }
   setErrorLine('Busy loading or transcoding: wait for it to finish, then load the image again.');
}

async function loadBuiltin()
{
   if (S.busy) { refuseWhileBusy(); return; }
   const pr = PROC_IMAGES.find((x) => x.id === $('sel-image').value);
   if (pr)
   {
      S.refused = false;
      S.imgSel = { image: pr.id, type: $('sel-image-type').value, decoder: $('sel-decoder').value };
      setSource(makeProcedural(pr.alpha), 'procedural_' + (pr.alpha ? 'alpha' : 'opaque') + '_' + PROC_W + 'x' + PROC_H + '.rgba', '', { w: PROC_W, h: PROC_H });
      return;
   }
   if ($('sel-image').value === PROC_HDR.id)
   {
      S.refused = false;
      S.imgSel = { image: PROC_HDR.id, type: $('sel-image-type').value, decoder: $('sel-decoder').value };
      const px = makeProceduralHDR();
      setHDRSource(px, 'procedural_hdr_' + PROC_W + 'x' + PROC_H + '.raw', '', { format: 'Raw RGB float', size: px.pixels.byteLength, decoder: 'none (raw pixels)' });
      return;
   }
   const hdr = HDR_FILES.find((x) => x.id === $('sel-image').value);
   const m = hdr || g_manifest.find((x) => x.name === $('sel-image').value);
   if (!m) return;
   let type = hdr ? 'url' : $('sel-image-type').value;
   if (!m[type]) { const o = $('sel-image-type').selectedOptions[0]; log(m.name + ' has no ' + (o ? o.textContent : type) + ' version; using PNG'); type = 'png'; $('sel-image-type').value = 'png'; }
   let bytes = null;
   S.refused = false;   // accepted: a new load clears an earlier refusal message
   S.imgSel = { image: $('sel-image').value, type: $('sel-image-type').value, decoder: $('sel-decoder').value };
   setBusy(true);
   try
   {
      const r = await fetch(m[type]);
      if (!r.ok) throw new Error('HTTP ' + r.status);
      bytes = new Uint8Array(await r.arrayBuffer());
   }
   catch (e) { setBusy(false); failImage('could not fetch ' + m[type] + ': ' + e.message); return; }
   await openFileBytes(bytes, m[type].replace(/^.*\//, ''), m[type]);   // URI: the test image's URL, relative to this page
}

async function loadFile(file)
{
   if (!file) return;
   if (S.busy) { refuseWhileBusy(); return; }
   let bytes = null;
   S.refused = false;   // accepted: a new load clears an earlier refusal message
   setBusy(true);
   try { bytes = new Uint8Array(await file.arrayBuffer()); }
   catch (e) { setBusy(false); failImage('could not read ' + file.name + ': ' + e.message); return; }
   await openFileBytes(bytes, file.name, '');
}

function failImage(msg)
{
   closeImage();
   $('image-info').textContent = '';
   const c = $('canvas'); c.width = 1; c.height = 1; applyZoom();   // clear the viewer
   $('overlay').hidden = true;
   setResults(null, msg);
   log(msg, true);
   buildFormatList();
}

function closeImage()
{
   if (S.img) { S.img.close(); S.img.delete(); S.img = null; }
   if (S.hdr) { S.hdr = false; updateOptionUI(); }   // the LDR controls again
   S.pending = false;
   S.last = null;
   S.srcPixels = null;
   S.visReady = false; S.visError = '';
   updateMipUI();   // no Mip level slider without a chain
   updateDownloadUI();
   updateDisplayNote();   // no stale S.last-dependent note
   updateLoadedURI();
}

// The "Loaded:" line in the Image card (as in KTX2 Studio): the URI of the open image, if any. A built-in test image shows its URL relative
// to this page; a picked or dropped local file shows only its filename (the browser gives a page no path).
function updateLoadedURI()
{
   const span = $('loaded-uri'), btn = $('btn-copy-uri');
   const uri = S.img ? (S.srcURI || S.srcName) : '';
   span.textContent = uri || '(none)';
   span.title = !uri ? 'No image is loaded' : S.srcURI ? 'The built-in test image\'s URL, relative to this page: ' + uri :
      'A local file: only its filename is available (the browser gives the page no path): ' + uri;
   btn.disabled = !uri;
}

// A new image (built-in or a local file): resets the view, keeps the bytes and opens them. uri: the built-in image's URL, '' for a local file.
// raw: { w, h } for procedural raw RGBA pixels (ImageFile.fromRGBA32()), else null. note: shown on the status line while the image is open.
function setSource(bytes, name, uri, raw = null, note = '')
{
   resetViewControls();   // a new image starts with the default view (as Reset view) and mip level 0
   $('rng-mip').value = '0';
   S.srcBytes = bytes;
   S.srcName = name;
   S.srcURI = uri;
   S.srcRaw = raw;
   S.srcNote = note;
   openImage();
}

// As setSource(), for an HDR image's linear light pixels: px = { pixels: Float32Array or halfs: Uint16Array (half floats), width, height, numComps, tip }
// (HDRImage copies the pixels; tip: the Format row's tooltip, optional). info: S.srcInfo.
function setHDRSource(px, name, uri, info)
{
   resetViewControls();
   $('rng-mip').value = '0';
   S.srcBytes = null;   // nothing to reopen: the JPEG decoder option doesn't apply
   S.srcRaw = null;
   S.srcNote = '';
   S.srcName = name;
   S.srcURI = uri;
   if (!S.module) return;
   if (!S.imgSel) S.imgSel = { image: $('sel-image').value, type: $('sel-image-type').value, decoder: $('sel-decoder').value };
   if (!S.hasHDR) { failImage(name + ': this module was built without the HDR image API (BASISU_HDR_IMAGE_INPUT=OFF).'); return; }
   closeImage();
   const HI = S.module.HDRImage;
   const img = px.halfs ? HI.fromHalf(px.halfs, px.width, px.height, px.numComps) : HI.fromFloat32(px.pixels, px.width, px.height, px.numComps);
   if (!img.isValid()) { img.close(); img.delete(); failImage(name + ' (' + px.width + ' x ' + px.height + '): HDRImage could not open the pixels (too large, or out of memory).'); return; }
   S.img = img;
   S.hdr = true;
   S.srcInfo = info;
   showOpenImage([['File', name], ['Size', info.size.toLocaleString() + ' bytes'], ['Format', info.format], ['Dimensions', img.getWidth() + ' x ' + img.getHeight()],
      ['Components', String(img.getNumComps())], ['Image Decoder', info.decoder]],
      { 'Format': px.tip, 'Components': '3 = RGB, 4 = RGB + alpha. Alpha is ignored: the HDR formats have none, or store 1.0.' });
}

// Creates the ImageFile from the kept source bytes (also used when the JPEG decoder changes, which keeps the view).
function openImage()
{
   if (!S.module || !S.srcBytes) return;
   if (S.busy) { refuseWhileBusy(); return; }
   if (S.imgSel) S.imgSel.decoder = $('sel-decoder').value;
   else S.imgSel = { image: $('sel-image').value, type: $('sel-image-type').value, decoder: $('sel-decoder').value };   // e.g. a local file opened first
   closeImage();
   const M = S.module;
   let img = null;
   if (S.srcRaw)
   {
      if (typeof M.ImageFile.fromRGBA32 !== 'function') { failImage('This module has no ImageFile.fromRGBA32().'); return; }
      img = M.ImageFile.fromRGBA32(S.srcBytes, S.srcRaw.w, S.srcRaw.h);
      if (!img.isValid()) { img.close(); img.delete(); failImage('ImageFile.fromRGBA32() rejected ' + S.srcName + '.'); return; }
   }
   else
   {
      const fmt = formatFromName(S.srcName);   // the API never sniffs the bytes: the extension states the format
      if (!fmt) { failImage(S.srcName + ': unsupported file extension (use .jpg, .jpeg, .jfif, .png, .webp, .jxl, .qoi, .tga, .bmp, .gif or .exr)'); return; }
      if (!M.isImageInputSupported(fmt, Number($('sel-decoder').value)))
      {
         failImage(S.srcName + ': this module has no decoder for that format/decoder (not compiled in)');
         return;
      }
      try { img = new M.ImageFile(S.srcBytes, fmt, Number($('sel-decoder').value)); }
      catch (e) { failImage(S.srcName + ': ' + e.message); return; }
      if (!img.isValid())
      {
         img.close(); img.delete();
         const maxJXL = M.cImageMaxJXLDimension;
         failImage((fmt === M.image_format.cJXL.value) ? 'Could not read ' + S.srcName + ' as JPEG XL (corrupt, CMYK, ICC-only float, or over ' + maxJXL + ' x ' + maxJXL + ').' :
            'Could not read ' + S.srcName + ' as ' + formatName(fmt) + ': unsupported or corrupt file, or the wrong file extension.');
         return;
      }
      if (typeof img.isHDR === 'function' && img.isHDR())   // (modules older than JPEG XL support have no isHDR())
      {
         const what = S.srcName + ' (' + img.getWidth() + ' x ' + img.getHeight() + "): HDR JPEG XL isn't supported.";
         img.close(); img.delete();
         failImage(what);
         return;
      }
   }
   if (!img.startTranscoding())
   {
      img.close(); img.delete();
      failImage(S.srcName + ': startTranscoding() failed.');
      return;
   }
   S.img = img;
   S.srcInfo = { format: formatName(img.getFormat()), size: S.srcBytes.length, decoder: decoderLabel(img.getDecoder()) };
   // The info panel describes the FILE (getHasAlpha(), getNumComps()), not the swizzled image.
   const kv = [['File', S.srcName], ['Size', S.srcBytes.length.toLocaleString() + ' bytes'], ['Format', formatName(img.getFormat())],
      ['Dimensions', img.getWidth() + ' x ' + img.getHeight()], ['Components', String(img.getNumComps())], ['Has alpha', String(img.getHasAlpha())],
      ['sRGB', String(img.isSRGB())], ['Image Decoder', decoderLabel(img.getDecoder())]];
   showOpenImage(kv, {
      'Format': 'The format stated by the file extension (the API never detects it from the file\'s bytes); Raw RGBA: procedural pixels opened with ImageFile.fromRGBA32().',
      'Components': 'Channels the decoder reports: 1 = gray, 2 = gray + alpha, 3 = RGB, 4 = RGB + alpha.',
      'Has alpha': 'True for 2 or 4 components. Conservative: the decoder may report alpha even when every pixel is opaque. Raw RGBA: exact (any alpha below 255).',
      'sRGB': 'JPEG, PNG, WebP, QOI, TGA, BMP, GIF: always true (ICC profiles, gamma, EXIF orientation and QOI\'s colorspace byte are not read). JPEG XL: false only for a lossless image stored with a linear transfer function (lossy JPEG XL decodes to sRGB); its orientation is applied. Raw RGBA: the srgb argument of ImageFile.fromRGBA32() (only reported).',
      'Image Decoder': 'The library that decodes this file: Wuffs, or the libjpeg variant this module was built with. PNG, WebP, QOI, TGA, BMP and GIF always use Wuffs, JPEG XL always libjxl. Raw RGBA: none (no decoder).',
   });
}

// The open image (S.img): its info panel (rows [name, value], tooltips by name), then the first transcode.
function showOpenImage(kv, infoTips)
{
   updateLoadedURI();
   const dl = $('image-info');
   dl.textContent = '';
   for (const [k, v] of kv)
   {
      const dt = document.createElement('dt'); dt.textContent = k; const dd = document.createElement('dd'); dd.textContent = v;
      if (infoTips[k]) { dt.title = infoTips[k]; dd.title = infoTips[k]; }
      dl.append(dt, dd);
   }

   pickFormat();
   buildFormatList();
   updateOptionUI();
   runTranscode();
}

// ---------------------------------------------------------------------------------------------------------------------------
// Options UI (pre-validated so Debug modules never hit their caller-error asserts)
// Controls that don't apply to HDR images: grayed out while one is open.
const LDR_ONLY = ['sel-decoder', 'sel-method', 'chk-nofulletc2', 'chk-bc7exact', 'chk-alpha2opaque', 'sel-sw0', 'sel-sw1', 'sel-sw2', 'sel-sw3', 'btn-sw-reset',
   'chk-mip-srgb0', 'chk-mip-srgb1', 'chk-mip-srgb2', 'chk-mip-srgb3', 'sel-mip-filter', 'sel-mip-fixup', 'chk-psnr', 'sel-sampling'];
function updateHDRUI()
{
   for (const id of LDR_ONLY)
   {
      const el = $(id), lab = el.closest('label');
      if (S.hdr) el.disabled = true;
      else if (el._hdrOff) el.disabled = false;   // updateOptionUI() then applies the other rules
      el._hdrOff = S.hdr;
      if (lab) lab.classList.toggle('ctl-off', S.hdr);
      for (const t of lab ? [el, lab] : [el])
      {
         if (t._tip === undefined) t._tip = t.title;
         t.title = S.hdr ? 'LDR images only.' : t._tip;
      }
   }
   for (const o of $('sel-display').options)
      if (Number(o.value) >= 2) o.disabled = o.hidden = S.hdr;   // Delta and the heat map
   const sourceOnly = S.hdr && S.fmtIndex < 0;   // no HDR format this GPU can display
   $('sel-display').options[0].disabled = sourceOnly;
   if (sourceOnly) $('sel-display').value = '1';
   $('exposure-ctl').hidden = !S.hdr;
}

function updateOptionUI()
{
   if (!S.module) return;
   updateHDRUI();
   const f = FORMATS[S.fmtIndex];
   // View: 1- and 2-channel formats only offer the channels they have (BC4 / EAC R11: R; BC5 / EAC RG11: RG, R, G).
   const allowed = S.hdr ? [1, 2, 3, 4] : !f || !f.chan ? [0, 1, 2, 3, 4, 5] : (f.chan === 1 ? [2] : [1, 2, 3]);
   const sv = $('sel-view');
   for (const o of sv.options) o.disabled = !allowed.includes(Number(o.value));
   sv.options[1].textContent = (f && f.chan === 2) ? 'RG' : 'RGB';   // 2-channel formats: the "RGB" view is their R and G
   // Use the View the user last picked when this format has it; otherwise the format's first channel set.
   const want = (S.userView !== undefined) ? S.userView : Number(sv.value);
   sv.value = String(allowed.includes(want) ? want : allowed[0]);
   const isLJ = S.img && !S.hdr && S.img.getDecoder() === S.module.jpeg_decoder.cLibJPEG.value;
   const chain = chainMode();
   $('sel-method').disabled = !isLJ || chain;
   $('method-hint').textContent = S.hdr ? '' : !isLJ ? 'The libjpeg method applies only when libjpeg decodes the image (a JPEG with the libjpeg decoder).' :
      chain ? 'The libjpeg method doesn\'t apply to mipmap chains (the whole image is decoded once).' :
      $('chk-yflip').checked ? 'Flip Y is on: the libjpeg method is ignored (the whole image is decoded into memory first).' : '';
   const mips = $('chk-mips').checked;
   $('inp-mip-smallest').disabled = !mips;
   for (const id of ['sel-mip-fixup', ...MIP_SRGB_IDS]) $(id).disabled = !mips || S.hdr;
   // The filter select: Box only with a module that predates image_mip_filter.
   if (!mipFilterSupported()) $('sel-mip-filter').value = '0';
   $('sel-mip-filter').disabled = !mips || S.hdr || !mipFilterSupported();
   $('mip-hint').textContent = (mips && S.hdr) ? 'Box filtered from the previous level, in linear light.' : (mips && !Number($('sel-mip-filter').value)) ? 'Box filtered from the previous level (an odd last row/column is folded in); sRGB channels are averaged in linear light.' :
      (!mips && chain) ? 'Mip 0 made divisible by 4 only: a one-level chain.' : '';
   updateDownloadUI();
}

// ---------------------------------------------------------------------------------------------------------------------------
// Mipmap chain ("3D API": ImageFile.getMipChainInfo() + transcodeMipChain()). Used when "Generate mipmaps" is on, or the mip 0 divisible-by-4 option is chosen
// alone (a one-level chain). The page only builds the params (pre-validated); every pixel comes from the API.
const MIP_SRGB_IDS = ['chk-mip-srgb0', 'chk-mip-srgb1', 'chk-mip-srgb2', 'chk-mip-srgb3'];
function chainMode() { return $('chk-mips').checked || Number($('sel-div4').value) !== 0; }
function mipFilterSupported() { return !!(S.module && S.module.image_mip_filter); }
function mipSmallest()
{
   const v = Number($('inp-mip-smallest').value);
   return (Number.isInteger(v) && v >= 1 && v <= 16384) ? v : 1;
}
// Level 0's size: the image's, or rounded up to multiples of 4 by the divisible-by-4 option.
function mip0Size()
{
   const w = S.img ? S.img.getWidth() : 0, h = S.img ? S.img.getHeight() : 0;
   return (chainMode() && Number($('sel-div4').value)) ? [(w + 3) & ~3, (h + 3) & ~3] : [w, h];
}
function mipParams(tf, flags, sw, yFlip)
{
   const mips = $('chk-mips').checked;
   if (S.hdr) return { format: tf, flags, yFlip: !!yFlip, div4Mode: Number($('sel-div4').value), smallestDimension: mips ? mipSmallest() : 1, maxLevels: mips ? 0 : 1 };
   let mask = 0;
   MIP_SRGB_IDS.forEach((id, i) => { if ($(id).checked) mask |= 1 << i; });
   const p = { format: tf, flags, swizzle: sw.slice(), yFlip: !!yFlip, div4Mode: Number($('sel-div4').value), smallestDimension: mips ? mipSmallest() : 1, maxLevels: mips ? 0 : 1,
      srgbMask: mips ? mask : 7, fixup: mips ? Number($('sel-mip-fixup').value) : 0 };
   // filter only when not Box (the default): modules without image_mip_filter refuse unknown keys.
   const filter = (mips && mipFilterSupported()) ? Number($('sel-mip-filter').value) : 0;
   if (filter) p.filter = filter;
   return p;
}
// The slider: shown for a chain, one position per level; the text is the level's size.
function updateMipUI()
{
   const L = S.last, c = L && L.chain;
   $('mip-ctl').hidden = !c;
   if (!c) return;
   const r = $('rng-mip');
   r.max = String(c.info.numLevels - 1);
   r.value = String(L.level);
   r.disabled = c.info.numLevels < 2;
   const l = c.info.levels[L.level];
   $('mip-value').textContent = L.level + ' of ' + (c.info.numLevels - 1) + ' (' + l.width + ' x ' + l.height + ')';
}

// ---------------------------------------------------------------------------------------------------------------------------
// Transcoding (one path for every option change; Re-run repeats)
const yieldToUI = () => new Promise((r) => setTimeout(r, 0));

function decodeFlags()
{
   const F = S.module.basisu_decode_flags;
   let flags = 0;
   if ($('chk-hq').checked) flags |= F.cDecodeFlagsHighQuality.value;
   if (S.hdr) return flags;   // the others are LDR only
   if ($('chk-nofulletc2').checked) flags |= F.cDecodeFlagsNoFullETC2Encoder.value;
   if ($('chk-bc7exact').checked) flags |= F.cDecodeFlagsBC7ExactOpaqueAlpha.value;
   if ($('chk-alpha2opaque').checked) flags |= F.cDecodeFlagsTranscodeAlphaDataToOpaqueFormats.value;
   return flags;
}

function timeOnce(fn)
{
   // Timer-resolution guard: a run under 5 ms is repeated until ~20 ms have passed (coarse browser timers), and the average reported.
   const t0 = performance.now();
   let ok = fn(), reps = 1, t1 = performance.now();
   if (ok && (t1 - t0) < 5)
      while (ok && (t1 - t0) < 20 && reps < 1000) { ok = fn(); reps++; t1 = performance.now(); }
   return { ok, ms: (t1 - t0) / reps, reps };
}

async function runTranscode()
{
   if (!S.module || !S.img || (S.fmtIndex < 0 && !S.hdr)) return;
   if (S.busy) { S.pending = true; return; }
   setBusy(true);
   try { await doTranscode(); }
   catch (e) { S.last = null; updateDownloadUI(); updateDisplayNote(); log('transcode failed with an exception: ' + e.message, true); setResults(null, 'Failed: ' + e.message); }
   // doTranscode() clears S.last at its start and sets it only on success: a failed run hides the Mip level slider (hidden here, not at the
   // start, so a successful re-run doesn't make the slider flicker).
   if (!S.last) updateMipUI();
   setBusy(false);
   if (S.pending) { S.pending = false; runTranscode(); }
   // A slider move made during the display/PSNR phase of this run (moves during the encode phase are already picked up when doTranscode()
   // reads the slider for showLevel()).
   else if (S.levelPending) { const full = S.levelPending === 2; S.levelPending = 0; runShowLevel(full); }
}

async function doTranscode()
{
   const M = S.module, img = S.img;
   const sourceOnly = S.hdr && S.fmtIndex < 0;   // no HDR format this GPU can display: only the Source view's texels are made
   const f = sourceOnly ? HDR_SOURCE_FORMAT : FORMATS[S.fmtIndex];
   if ($('chk-clearconsole').checked) { if (typeof console.clear === 'function') console.clear(); clearLog(); }
   // Download always describes the last SUCCESSFUL run: cleared now, set again only when this run succeeds.
   S.last = null;
   S.srcPixels = null;
   S.visReady = false; S.visError = '';
   updateDisplayNote();   // every failure path below leaves S.last null: no stale S.last-dependent note
   updateDownloadUI();
   const tf = M.transcoder_texture_format[f.id].value;
   const w = img.getWidth(), h = img.getHeight();
   const chain = chainMode();
   let size = chain ? 1 : img.getImageTranscodedSizeInBytes(tf);
   if (!size) { S.last = null; setResults(null, 'getImageTranscodedSizeInBytes() returned 0'); updateDownloadUI(); return; }

   // Threads: resize the pool outside the timed region (it blocks); the checkbox only adds/drops the flag.
   const threaded = S.threadsAvailable && $('chk-threads').checked;
   const want = threaded ? Number($('rng-threads').value) : S.poolCur;
   if (threaded && want !== S.poolCur) { M.setGlobalJobPoolThreads(want); S.poolCur = M.getGlobalJobPoolThreads(); }
   let flags = decodeFlags();
   if (threaded && S.poolCur > 0) flags |= M.basisu_decode_flags.cDecodeFlagsAllowJobPool.value;

   // The swizzle is captured once: everything later for this transcode (reference pixels, compare, has-alpha notes) uses S.last.sw.
   const sw = currentSwizzle();
   const method = Number($('sel-method').value);
   const yFlip = $('chk-yflip').checked;   // captured with the swizzle: the reference uses S.last.yFlip, never the live checkbox

   let dst = null, call, mc = null, hdrParams = null;
   if (chain || S.hdr)   // HDR: always this call (one level without mipmaps)
   {
      // One call writes every level (one decode); level buffers sized by getMipChainInfo() with the same params.
      const p = mipParams(tf, flags, sw, yFlip);
      const info = img.getMipChainInfo(p);
      if (!info) { S.last = null; setResults(null, 'getMipChainInfo() returned null (' + f.label + ')'); updateDownloadUI(); return; }
      let dsts;
      try { dsts = info.levels.map((l) => new Uint8Array(l.sizeInBytes)); }
      catch (e) { S.last = null; setResults(null, 'Out of memory allocating ' + info.totalSizeInBytes + ' bytes'); updateDownloadUI(); return; }
      if (S.hdr) hdrParams = p;
      if (chain) mc = { p, info, dsts, ref: null };
      else { dst = dsts[0]; size = dst.length; }
      call = () => img.transcodeMipChain(dsts, p);
   }
   else
   {
      try { dst = new Uint8Array(size); }
      catch (e) { S.last = null; setResults(null, 'Out of memory allocating ' + size + ' bytes'); updateDownloadUI(); return; }
      call = () => img.transcodeImageWithFlags(dst, tf, flags, sw[0], sw[1], sw[2], sw[3], method, yFlip);
   }

   setResults(null, 'Transcoding…');
   await yieldToUI();
   debug('transcode ' + f.label + ' flags=0x' + flags.toString(16) + ' swizzle=' + sw.join(',') + ' (' + swizzleLetters(sw) + ') method=' + method + ' yFlip=' + yFlip + ' threads=' + (threaded ? S.poolCur : 0) +
      (mc ? ' mip chain ' + JSON.stringify(mc.p) + ': ' + mc.info.numLevels + ' levels, ' + mc.info.totalSizeInBytes + ' bytes' : ''));

   if (!call())   // untimed warm-up (also the validity check)
   {
      S.last = null;
      setResults(null, ((mc || S.hdr) ? 'transcodeMipChain()' : 'transcodeImageWithFlags()') + ' returned 0 (' + f.label + ')');
      log('transcode returned 0: ' + f.label + ', ' + S.srcName, true);
      updateDownloadUI();
      return;
   }
   const runs = [];
   const n = $('chk-5x').checked ? 5 : 1;
   for (let i = 0; i < n; i++)
   {
      await yieldToUI();
      const r = timeOnce(call);
      if (!r.ok) { setResults(null, 'transcode failed on a timed run'); log('transcode failed on a timed run: ' + f.label, true); return; }
      runs.push(r.ms);
      debug('run ' + (i + 1) + ': ' + r.ms.toFixed(3) + ' ms' + (r.reps > 1 ? ' (average of ' + r.reps + ')' : ''));
   }
   const sorted = runs.slice().sort((a, b) => a - b);
   const median = sorted[sorted.length >> 1], min = sorted[0];

   S.last = { fmt: f, tf, dst, w, h, flags, sw, method, yFlip, chain: mc, level: 0, sourceOnly, hdrParams, hdrRef: null };
   // Throughput numerator: the texels actually produced = the sum of width x height over every level of the chain, from the chain info (honors
   // the smallest dimension, the level cap and a padded level 0); a single level: the image's width x height.
   const texels = mc ? mc.info.levels.reduce((a, l) => a + l.width * l.height, 0) : w * h;
   S.lastRun = { size, median, min, n, threaded, poolCur: S.poolCur, flags, method, texels, mp: texels / 1e6, mipsOn: !!(mc && mc.p.maxLevels !== 1) };
   // A chain keeps the slider's level when the new chain has it.
   await showLevel(mc ? Math.min(Number($('rng-mip').value) || 0, mc.info.numLevels - 1) : 0);
   updateDownloadUI();
}

// Displays level k of the last run (a chain; level 0 otherwise) and its PSNR / results, without transcoding again.
async function showLevel(k, withPsnr = true)
{
   const L = S.last;
   if (!L) return;
   if (L.chain)
   {
      L.level = Math.max(0, Math.min(k, L.chain.info.numLevels - 1));
      const l = L.chain.info.levels[L.level];
      L.dst = L.chain.dsts[L.level];
      L.w = l.width; L.h = l.height;
   }
   updateMipUI();
   S.srcPixels = null;
   S.visReady = false; S.visError = '';
   S.hdrReady = false;
   S.psnrPending = withPsnr && !S.hdr && $('chk-psnr').checked;   // keep the source pixels from display() for the PSNR below
   const shown = await display(L.fmt, L.dst, L.w, L.h);
   updateDisplayNote();   // also on the no-WebGL 2D fallback (display() doesn't draw through drawView() there): the background note follows S.last
   let psnr = null;
   if (S.psnrPending) psnr = await computePSNR(L.fmt, shown, L.w, L.h, L.flags, L.sw, L.method, L.yFlip);
   else if (!S.hdr && $('chk-psnr').checked) psnr = { text: '…' };   // a live slider step: the PSNR follows when the slider settles
   S.psnrPending = false;
   S.srcPixels = null;   // re-made on demand by ensureSourceTextures() if a Display mode needs it later
   const R = S.lastRun;
   setResults({ f: L.fmt, w: L.w, h: L.h, size: L.chain ? L.dst.length : R.size, median: R.median, min: R.min, n: R.n, threaded: R.threaded, poolCur: R.poolCur, psnr, shown,
      flags: R.flags, method: R.method, mp: R.mp, mipsOn: R.mipsOn, chain: L.chain, level: L.level });
}

// The slider moves between the levels already in memory (never a new transcode). While dragging ('input'), each step uploads and shows the level
// with its size and results at once; the PSNR (a GPU readback plus the reference) is computed once the slider settles (~100 ms, or on 'change').
// Requests made while a step is running are coalesced into one follow-up (the latest level).
let g_levelTimer = 0;
async function runShowLevel(full)
{
   if (!S.last || !S.last.chain) return;
   if (S.busy) { S.levelPending = Math.max(S.levelPending || 0, full ? 2 : 1); return; }
   S.busy = true;   // not setBusy(): no control flicker while dragging
   try { await showLevel(Number($('rng-mip').value), full); }
   catch (e) { log('showing the level failed with an exception: ' + e.message, true); }
   S.busy = false;
   if (S.pending) { S.pending = false; S.levelPending = 0; runTranscode(); return; }
   if (S.levelPending) { const f = S.levelPending === 2; S.levelPending = 0; runShowLevel(f); }
}
function onMipSlider(settled)
{
   clearTimeout(g_levelTimer);
   if (settled) { runShowLevel(true); return; }
   runShowLevel(false);
   g_levelTimer = setTimeout(() => runShowLevel(true), 100);
}

// ---------------------------------------------------------------------------------------------------------------------------
// Display. Returns 'gpu', 'source' (no GPU support: the RGBA32 source is shown, not the transcode), '2d' or an error string.
function alignedSize(f, w, h)
{
   if (f.kind !== 'compressed') return [w, h];
   if (f.pvrtc) return [w, h];
   return [(w + f.bw - 1) & ~(f.bw - 1), (h + f.bh - 1) & ~(f.bh - 1)];
}

function sizeCanvas(w, h)
{
   const c = $('canvas');
   if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
   applyZoom();
   if (S.gl && (S.gl.drawingBufferWidth !== w || S.gl.drawingBufferHeight !== h))
      return 'too large to display on this device (drawing buffer ' + S.gl.drawingBufferWidth + 'x' + S.gl.drawingBufferHeight + ')';
   return null;
}

// The reference image: the swizzled (and, with Flip Y, flipped) source V, i.e. an RGBA32 transcode of the same ImageFile with the same swizzle,
// libjpeg method and y_flip (flags 0): exactly the pixels the library fed the encoder. The page never decodes, swizzles or flips pixels itself.
function sourceRGBA32(w, h, sw, method, yFlip)
{
   const M = S.module, tf = M.transcoder_texture_format.cTFRGBA32.value;
   let buf;
   try { buf = new Uint8Array(w * h * 4); } catch (e) { return null; }
   return S.img.transcodeImageWithFlags(buf, tf, 0, sw[0], sw[1], sw[2], sw[3], method, !!yFlip) ? buf : null;
}
// The reference pixels of what's shown (S.last): an RGBA32 output is its own reference; a single level: sourceRGBA32() with its swizzle, method and flip;
// a chain: level k of the RGBA32 chain through the API with the same params (format RGBA32, flags 0; the same yFlip), made once per transcode and kept.
function refPixels()
{
   const L = S.last;
   if (!L) return null;
   if (L.fmt.kind === 'rgba32') return L.dst;
   if (!L.chain) return sourceRGBA32(L.w, L.h, L.sw, L.method, L.yFlip);
   if (!L.chain.ref)
   {
      const p = Object.assign({}, L.chain.p, { format: S.module.transcoder_texture_format.cTFRGBA32.value, flags: 0 });
      const info = S.img.getMipChainInfo(p);
      let d;
      try { d = info && info.levels.map((l) => new Uint8Array(l.sizeInBytes)); } catch (e) { return null; }
      if (!d || d.length !== L.chain.info.numLevels || !S.img.transcodeMipChain(d, p)) return null;
      L.chain.ref = d;
   }
   return L.chain.ref[L.level];
}

// ---------------------------------------------------------------------------------------------------------------------------
// HDR display: the transcoded texture (Compressed) or the source, x exposure -> sRGB (gl.js drawHDR()).
// The Source view's texels: the level shown of the same image through HDRImage as RGBA16F, with the transcode's own parameters.
function hdrSourcePixels()
{
   const L = S.last;
   if (L.fmt === HDR_SOURCE_FORMAT) return L.dst;
   if (!L.hdrRef)
   {
      const p = Object.assign({}, L.hdrParams, { format: S.module.transcoder_texture_format[HDR_SOURCE_FORMAT.id].value });
      const info = S.img.getMipChainInfo(p);
      let d;
      try { d = info && info.levels.map((l) => new Uint8Array(l.sizeInBytes)); } catch (e) { return null; }
      if (!d || !S.img.transcodeMipChain(d, p)) return null;
      L.hdrRef = d;
   }
   return L.hdrRef[L.level];
}

// RGBA16F pixels (non-negative) -> RGBA8: each value through fn (a float -> 0-1, clamped). For devices that can't display half-float textures.
let g_halfToFloat = null;
function halfToRGBA8(src, fn)
{
   if (!g_halfToFloat) g_halfToFloat = Float32Array.from({ length: 0x7C00 }, (_, h) => S.module.convertHalfToFloat(h));
   const halves = new Uint16Array(src.buffer, src.byteOffset, src.length >> 1), table = new Uint8Array(0x7C00), out = new Uint8Array(halves.length);
   for (let h = 0; h < 0x7C00; h++) table[h] = Math.round(Math.min(1, fn(g_halfToFloat[h])) * 255);
   for (let i = 0; i < out.length; i++) out[i] = table[halves[i]];
   return out;
}

const exposureEV = () => Number($('rng-exposure').value);
function updateExposureText()
{
   const ev = exposureEV(), n = Math.pow(2, Math.abs(ev)), t = String(Number(n.toFixed(n < 100 ? 2 : 0)));
   $('exposure-value').textContent = (ev < 0 ? '1/' + t : t) + 'x (' + (ev > 0 ? '+' : '') + ev + ' EV)';
}

// display() for an HDR image on WebGL.
function displayHDR(f, dst, w, h)
{
   let err = null;
   if (S.last.sourceOnly) S.view.dropSource();   // the previous image's
   else
   {
      const [uw, uh] = alignedSize(f, w, h);
      err = S.view.upload(f.kind, dst, w, h, uw, uh, f.gl, false);
      if (err) log(f.label + ': ' + err + ' — showing the source instead', true);
   }
   S.hdrCompressed = !S.last.sourceOnly && !err;
   S.hdrReady = true;
   drawView();
   if (err) { $('overlay').hidden = false; $('overlay').textContent = 'The GPU rejected ' + f.label + ': showing the SOURCE image'; }
   return S.hdrCompressed ? 'gpu' : 'source';
}

function drawHDRView()
{
   if (!S.last || !S.hdrReady || S.contextLost) return;
   const { w, h } = S.last, view = Number($('sel-view').value), exposure = Math.pow(2, exposureEV());
   if (!S.view)   // no WebGL: the source on a 2D canvas
   {
      const src = hdrSourcePixels(), ctx = $('canvas').getContext('2d');
      if (!src || !ctx) return;
      const px = halfToRGBA8(src, (v) => { const c = Math.min(1, v * exposure); return c < 0.0031308 ? c * 12.92 : 1.055 * Math.pow(c, 1 / 2.4) - 0.055; });
      for (let i = 0; i < px.length; i += 4)
      {
         if (view >= 2) px[i] = px[i + 1] = px[i + 2] = px[i + view - 2];
         px[i + 3] = 255;
      }
      ctx.putImageData(new ImageData(new Uint8ClampedArray(px.buffer), w, h), 0, 0);
      return;
   }
   const source = !S.hdrCompressed || $('sel-display').value === '1';
   if (source && !S.view.srcTex)
   {
      // Without half-float textures: 8-bit, clamped to 0-1, as KTX2 Studio. The exposure then scales the clamped values.
      const half = S.view.caps.has.half, src = hdrSourcePixels();
      const err = !src ? 'out of memory' : S.view.uploadHDRSource(half ? 'rgba16f' : 'rgba32', half ? src : halfToRGBA8(src, (v) => v), w, h);
      if (err) { log('source texture: ' + err, true); $('overlay').hidden = false; $('overlay').textContent = 'Unable to display: ' + err; return; }
   }
   S.view.drawHDR(source, view, exposure, w, h);
}

async function display(f, dst, w, h)
{
   const overlay = $('overlay');
   overlay.hidden = true;
   if (S.hdr && S.contextLost) return 'context lost';
   if (S.hdr && !S.view)
   {
      const c = $('canvas'); c.width = w; c.height = h; applyZoom();
      S.hdrReady = true;
      drawView();
      return '2d';
   }
   if (!S.view || S.contextLost)
   {
      // No WebGL: show the RGBA32 source on a plain canvas (2D) – the compressed result can't be shown here.
      const src = refPixels();
      if (!src) return 'unable to display';
      if (S.contextLost) return 'context lost';
      const c = $('canvas'); c.width = w; c.height = h; applyZoom();
      const ctx = c.getContext('2d');
      if (!ctx) return 'unable to display';
      ctx.putImageData(new ImageData(new Uint8ClampedArray(src.buffer, src.byteOffset, w * h * 4), w, h), 0, 0);
      if (f.kind !== 'rgba32') { overlay.hidden = false; overlay.textContent = 'No WebGL: showing the source image, not the ' + f.label + ' result'; }
      return '2d';
   }
   const caps = S.view.caps;
   const maxT = caps.info.maxTextureSize;
   if (w > maxT || h > maxT) { overlay.hidden = false; overlay.textContent = 'Too large to display on this device (MAX_TEXTURE_SIZE ' + maxT + ')'; return 'too large'; }
   const big = sizeCanvas(w, h);
   if (big) { overlay.hidden = false; overlay.textContent = 'Image is ' + big; return 'too large'; }

   if (S.hdr) return displayHDR(f, dst, w, h);

   const native = gpuCan(f);
   let err;
   if (native)
   {
      const [uw, uh] = alignedSize(f, w, h);
      const glFmt = (f.cap === 'etc1' && caps.etc1ViaEtc2) ? GLC.COMPRESSED_RGB8_ETC2 : f.gl;
      err = S.view.upload(f.kind, dst, w, h, uw, uh, glFmt, f.swapRB);
      if (!err)
      {
         const { pairs } = comparePairs(f, S.last ? S.last.flags : 0, lastSwizzle());
         S.visMap = visParamsFromPairs(f, pairs);
         S.visReady = true;   // the source textures are made on demand (ensureSourceTextures) for the non-Compressed displays
         drawView();
         return 'gpu';
      }
      log(f.label + ': ' + err + ' — showing the source instead', true);
   }
   const src = refPixels();
   if (!src) { overlay.hidden = false; overlay.textContent = 'Unable to display (out of memory)'; return 'unable to display'; }
   S.srcPixels = src;
   S.visReady = false;
   err = S.view.upload('rgba32', src, w, h, w, h, 0, false);   // also drops any source texture: Display modes need a GPU transcode
   if (err) { overlay.hidden = false; overlay.textContent = 'Unable to display: ' + err; return 'unable to display'; }
   drawView();
   overlay.hidden = false;
   overlay.textContent = 'No GPU support for ' + f.label + ' here: showing the SOURCE image, not the ' + f.label + ' result';
   return 'source';
}

function redraw() { drawView(); }

// ---------------------------------------------------------------------------------------------------------------------------
// PSNR: the GPU's decode (raw readback) vs the decoder's exact pixels (an RGBA32 transcode). Peak 255, MSE over the compared channels.
// Which output channels are compared with which channels of the reference: used by the PSNR and by the delta / heat map displays. The
// reference is always the swizzled source V (sourceRGBA32() with the transcode's swizzle), and the library stores the format's channels of V,
// so output channel i is compared with V's channel i, over the channels the format stores. One rule:
//   BC4 / EAC R11: R; BC5 / EAC RG11: R,G; alpha-to-opaque: RGB vs V.a; everything else all four (RGBA for opaque formats too, as KTX2 Studio).
// Alpha-to-opaque applies to an a2o format with the flag set when the SWIZZLED image has alpha (getSwizzledHasAlpha(), as the library decides).
// Returns { pairs: [[outChannel, refChannel], ...], a2o }.
function comparePairs(f, flags, sw)
{
   const a2o = !!(f.a2o && (flags & S.module.basisu_decode_flags.cDecodeFlagsTranscodeAlphaDataToOpaqueFormats.value) && swizzledHasAlpha(sw));
   let pairs;
   if (f.chan === 1) pairs = [[0, 0]];
   else if (f.chan === 2) pairs = [[0, 0], [1, 1]];
   else if (a2o) pairs = [[0, 3], [1, 3], [2, 3]];
   else pairs = [[0, 0], [1, 1], [2, 2], [3, 3]];
   return { pairs, a2o };
}

// The channels the output texture stores: BC4/R11 R; BC5/RG11 R,G; alpha-to-opaque and RGB-only formats R,G,B; alpha formats R,G,B,A.
// The heat map's error vector covers only these (the PSNR stays RGBA, as KTX2 Studio).
function storedMask(f, pairs)
{
   const mask = [0, 0, 0, 0];
   for (const [oc] of pairs) mask[oc] = 1;
   if (!f.alpha) mask[3] = 0;
   return mask;
}

// The shader's srcMap (column-major mat4: out = srcMap * ref) and masks from the same pairs: mask (Delta: the compared channels; others show
// no error) and heatMask (the heat map: only the channels the format stores).
function visParamsFromPairs(f, pairs)
{
   const m = new Float32Array(16), mask = [0, 0, 0, 0];
   for (const [oc, sc] of pairs) { m[sc * 4 + oc] = 1; mask[oc] = 1; }
   return { srcMap: m, mask, heatMask: storedMask(f, pairs) };
}

// The Display pulldown: 0 compressed, 1 source, 2 delta x2, 3 delta x4, 4 heat map -> the shader's vis parameters.
const HEAT_MAX = 32;   // RGB error length (0-255 units) at the top of the heat scale
// The RGBA view's background: the checkerboard, or a solid color from the color picker.
function currentBackground()
{
   if ($('sel-bg').value === 'checker') return { checker: true, rgb: [0, 0, 0] };
   const hex = $('inp-bg-color').value;   // "#rrggbb"
   return { checker: false, rgb: [1, 3, 5].map((i) => parseInt(hex.substr(i, 2), 16) / 255) };
}

function currentVis()
{
   const d = Number($('sel-display').value);
   const base = S.visMap || { srcMap: null, mask: null };
   const bg = currentBackground();
   // A premultiplied-alpha image (JPEG XL) is blended as premultiplied in the RGBA view (display only: the pixels are unchanged).
   const premultiplied = !!(S.img && typeof S.img.isAlphaPremultiplied === 'function' && S.img.isAlphaPremultiplied());
   if (d === 0) return { mode: 0, bg, premultiplied };
   if (d === 1) return { mode: 1, bg, premultiplied };
   if (d === 2 || d === 3) return { mode: 2, deltaScale: d === 2 ? 2 : 4, srcMap: base.srcMap, mask: base.mask };
   return { mode: 3, heatMax: HEAT_MAX, srcMap: base.srcMap, mask: base.heatMask || base.mask };
}

// Source / delta / heat map need the source pixels as a second texture (same block-aligned size) plus the GPU's 8-bit
// decode: made on first use for this transcode only, to save memory (phones) when only the compressed result is viewed.
function ensureSourceTextures()
{
   if (!S.visReady || S.visError || S.view.srcTex || Number($('sel-display').value) === 0 || !S.last || !S.img) return;   // tried once per run
   const { w, h } = S.last;
   const src = S.srcPixels || refPixels();
   S.srcPixels = src;
   if (!src) { S.visError = 'out of memory'; return; }
   const e = S.view.uploadSource(src, w, h);
   S.visError = e || '';
   if (e) log('source texture: ' + e, true);
   if (!S.psnrPending) S.srcPixels = null;   // the GPU has it now; the JS copy is kept only for a PSNR still to run
}

// The View used for drawing. 1- and 2-channel formats already limit the View selector to their channels (updateOptionUI).
// Alpha-to-opaque compares only RGB, so in the Delta / heat map displays its View A falls back to RGB. Returns { view, why }.
function effectiveView()
{
   const v = Number($('sel-view').value), d = Number($('sel-display').value);
   if (d < 2 || !S.last) return { view: v, why: '' };
   const f = S.last.fmt;
   const { a2o } = comparePairs(f, S.last.flags, S.last.sw);
   if (a2o && v === 5) return { view: 1, why: 'alpha-to-opaque compares RGB with the swizzled alpha: showing the RGB error' };
   return { view: v, why: '' };
}

function drawView()
{
   if (S.hdr) drawHDRView();
   else if (S.view && !S.contextLost && S.view.tex)
   {
      ensureSourceTextures();
      S.view.draw(effectiveView().view, currentVis());
   }
   updateDisplayNote();
}

// Says when the Display choice can't be honored (no GPU display of the transcode, so nothing to compare).
function updateDisplayNote()
{
   const d = Number($('sel-display').value);
   $('heat-legend').hidden = (d !== 4);
   // The background only matters where alpha is blended: View RGBA with Display Compressed or Source.
   const blended = (Number($('sel-view').value) === 0) && (d <= 1);
   $('bg-controls').hidden = !blended;
   $('inp-bg-color').hidden = !blended || ($('sel-bg').value !== 'color');
   // An opaque image never shows the background: say so rather than leave the picker looking broken. "Opaque" = the swizzled image of the
   // last transcode has no alpha (getSwizzledHasAlpha()); before any transcode (S.last null) the note stays hidden.
   const opaque = !!(S.img && !S.hdr && S.last && !swizzledHasAlpha(S.last.sw));
   $('bg-note').hidden = !blended || !opaque;
   const ev = effectiveView();
   // The heat map's channels: the View's channels that the output texture stores (storedMask()).
   const viewSel = [[1, 1, 1, 1], [1, 1, 1, 0], [1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]][ev.view] || [1, 1, 1, 0];
   const stored = (S.visMap && S.visMap.heatMask) || [1, 1, 1, 1];
   let ch = 'RGBA'.split('').filter((c, i) => viewSel[i] && stored[i]).join('');
   const none = !ch;
   if (none) ch = ['RGBA', 'RGB', 'R', 'G', 'B', 'A'][ev.view] || 'RGB';
   $('heat-legend').title = 'Per-pixel ' + ch + ' error: ' + (none ? 'not stored by this format (no error)' : ch.length > 1 ? 'the length of the ' + ch.length + 'D error vector over the ' + ch + ' channels' : 'the absolute ' + ch + ' error') +
      ', in 0-255 units, over the "Channel(s) to View" channels that the output texture stores (BC4/R11: R; BC5/RG11: R,G; RGB formats: R,G,B). Black = 0, pale yellow = 32 or more. Set by the Channel(s) to View selector.';
   $('heat-channels').textContent = ch;
   const note = $('display-note');
   if (S.hdr) { note.textContent = ''; return; }
   const ok = S.view && !S.contextLost && S.view.srcTex;
   note.textContent = (d === 0) ? '' : !ok ? ((S.visReady && S.visError) ? ('unavailable: ' + S.visError) : 'needs the transcode displayed on the GPU') : ev.why;
}

async function computePSNR(f, shown, w, h, flags, sw, method, yFlip)
{
   if (shown !== 'gpu') return { text: 'n/a (no GPU display)' };
   await yieldToUI();
   // As KTX2 Studio (basisu's image_metrics): over the block-padded size, the source padded by edge duplication.
   const uw = S.view.texInfo.uploadW, uh = S.view.texInfo.uploadH;
   const rb = S.view.readback(true);
   if (rb.error) return { text: 'n/a (' + rb.error + ')' };
   const src = S.srcPixels || refPixels();
   const ref = src && glPadRGBA(src, w, h, uw, uh);
   if (!ref) return { text: 'n/a (out of memory)' };
   const gpu = rb.pixels;

   const { pairs, a2o } = comparePairs(f, flags, sw);

   // Per-pair squared error sums (typed arrays: no allocation in the pixel loop).
   const np = pairs.length, oc = Int32Array.from(pairs, (p) => p[0]), sc = Int32Array.from(pairs, (p) => p[1]);
   const se = new Float64Array(np);
   const n = uw * uh;
   for (let i = 0; i < n; i++)
   {
      const o = i * 4;
      for (let k = 0; k < np; k++) { const d = gpu[o + oc[k]] - ref[o + sc[k]]; se[k] += d * d; }
   }
   // As KTX2 Studio: pooled MSE, peak 255, clamped to [0, 100] dB (no error = 100), 3 decimals.
   const db = (sum, cnt) => { const mse = sum / (n * cnt); const v = (mse === 0) ? 100 : Math.min(100, Math.max(0, 10 * Math.log10(255 * 255 / mse))); return v.toFixed(3) + ' dB'; };
   const all = se.reduce((a, b) => a + b, 0);
   // kind: which PSNR this is (shown in the tile's title). label: secondary info.
   const chName = (i) => 'RGBA'[i];
   let kind, label = '';
   if (f.chan) kind = pairs.map(([oc]) => chName(oc)).join('');   // "R" or "RG"
   else if (a2o) kind = 'RGB vs swizzled A';
   else { kind = 'RGBA'; label = 'RGB ' + db(se[0] + se[1] + se[2], 3) + ', A ' + db(se[3], 1); }   // RGBA is the main figure (as KTX2 Studio)
   if (f.kind === 'rgb565' || f.kind === 'rgba4444') label += (label ? '; ' : '') + '16-bit format';
   if (!isIdentitySwizzle(sw)) label += (label ? '; ' : '') + 'vs swizzled source (' + swizzleLetters(sw) + ')';
   if (yFlip) label += (label ? '; ' : '') + 'vs Y-flipped source';
   if (S.last && S.last.chain) label += (label ? '; ' : '') + 'level ' + S.last.level + ' vs the RGBA32 chain\'s level ' + S.last.level;
   return { text: db(all, np), label, kind };
}

// ---------------------------------------------------------------------------------------------------------------------------
// Results strip
function metric(k, v, s, tip)
{
   const d = document.createElement('div'); d.className = 'metric';
   if (tip) d.title = tip;
   const a = document.createElement('div'); a.className = 'k'; a.textContent = k;
   const b = document.createElement('div'); b.className = 'v'; b.textContent = v;
   d.append(a, b);
   if (s) { const c = document.createElement('div'); c.className = 's'; c.textContent = s; d.appendChild(c); }
   return d;
}

function setResults(r, message)
{
   const el = $('results');
   el.textContent = '';
   if (!r)
   {
      if (message) el.appendChild(metric('Status', message));
      if (message && message !== 'Transcoding…') setErrorLine(message);
      return;
   }
   if (!S.refused) setErrorLine(S.srcNote);
   const mp = r.mp;   // throughput: every produced texel (a chain: all levels, timed as one call)
   // With mipmaps on, the whole-chain stats (time, throughput) say so next to the value.
   const nlev = r.mipsOn ? r.chain.info.numLevels : 0;
   const chainTag = r.mipsOn ? ' (all ' + nlev + ' level' + (nlev === 1 ? '' : 's') + ', ' + mp.toFixed(2) + ' MP)' : '';
   const sec = r.median / 1000;
   // Format: the transcoded output and its bits per pixel; Input: the source file. bpp = bytes * 8 / pixels.
   const srcFmt = S.srcInfo.format, srcSize = S.srcInfo.size;
   const kb = (n) => (n < 1024) ? n + ' bytes' : (n / 1024).toFixed(1) + ' KB';
   const bppOf = (n, pixels) => { const v = n * 8 / pixels; return (v < 1 ? v.toFixed(2) : v.toFixed(1)) + ' bpp'; };
   const bpp = (n) => bppOf(n, r.w * r.h);
   const iw = S.img.getWidth(), ih = S.img.getHeight();   // the source tile describes the file, not the level shown
   const shown = r.shown === 'gpu' ? 'displayed on the GPU' : r.shown === 'source' ? 'display: source image' : String(r.shown);
   el.appendChild(metric('Source Image', srcFmt + ' (' + bppOf(srcSize, iw * ih) + ')', iw + ' x ' + ih + ', ' + kb(srcSize),
      'The input file: its format (from the extension), bits per pixel (file bytes x 8 / pixels), dimensions and file size.'));
   if (S.last && S.last.sourceOnly)   // nothing was transcoded for the user: no format, timing or thread figures
   {
      el.appendChild(metric('GPU Texture Format', 'none', 'display: source image', 'This WebGL context can display none of the HDR formats, so only the source is shown.'));
      return;
   }
   el.appendChild(metric('GPU Texture Format', r.f.label + ' (' + bpp(r.size) + ')', kb(r.size) + ', ' + shown,
      "The transcoded output: format, bits per pixel and size (of the level shown, for a mip chain). Also says whether the viewer shows the GPU's decode of it or the source image."));
   if (r.chain)
      el.appendChild(metric('Mip Level', r.level + ' of ' + (r.chain.info.numLevels - 1) + ' (' + r.w + ' x ' + r.h + ')', r.chain.info.numLevels + ' level' + (r.chain.info.numLevels === 1 ? '' : 's') + ', ' + kb(r.chain.info.totalSizeInBytes) + ' in all',
         'The level shown (pick it with the Mip level slider) and the whole chain. Every level comes from one transcodeMipChain() call (one decode); PSNR, Delta and the heat map compare it with the same level of an RGBA32 chain made through the API with the same settings.'));
   // HDRImage takes decoded pixels: its calls don't include the file decode.
   const what = (S.hdr ? '' : 'decode + ') + (r.chain ? 'mips + encode' : 'encode');
   el.appendChild(metric(what[0].toUpperCase() + what.slice(1) + (r.n > 1 ? ' (median)' : ''), r.median.toFixed(2) + ' ms' + chainTag, r.n > 1 ? 'min ' + r.min.toFixed(2) + ' ms of 5' : '1 run (after a warm-up)', S.hdr ?
      'Time of the transcode call alone (with mipmaps: the whole chain, every level, in one call). Decoding the file, upload and display are not included. One untimed warm-up runs first; very short runs are repeated and averaged because browser timers are coarse.' :
      'Time of the transcode call alone: decoding the image file plus encoding to the GPU format (with mipmaps: the whole chain, every level, in one call). Upload, display, readback and PSNR are not included. One untimed warm-up runs first; very short runs are repeated and averaged because browser timers are coarse.'));
   const mps = (ms) => (ms > 0 ? (mp / (ms / 1000)).toFixed(1) : '—') + ' MP/s';
   el.appendChild(metric('Throughput (' + what + ')', (r.n > 1 ? mps(r.min) + ' best (min time)' : mps(r.median)) + chainTag, r.n > 1 ? mps(r.median) + ' median' : '1 run', S.hdr ?
      'Megapixels per second: the texels made (with mipmaps: every level) / the time of the transcode call. Decoding the file, upload and display are not included.' :
      'Megapixels per second, end to end: the texels produced / the time of the whole transcode call, which decodes the image file (JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF) every time, ' +
      'then (with mipmaps) filters each level, then encodes to the GPU format. Not the GPU encode alone. Upload, display and PSNR are not included. ' +
      'One level: width x height. With mipmaps: the total texels of every level (the sum of each level\'s width x height; block formats encode padded blocks, but each level counts its width x height texels) / the time of the one call that makes the whole chain. ' +
      'With "Transcode 5 times": best = from the fastest run, median = from the median run.'));
   if (!S.hdr) el.appendChild(metric('Transcoded ' + (r.psnr && r.psnr.kind ? r.psnr.kind + ' ' : '') + 'PSNR', r.psnr ? r.psnr.text : 'off', r.psnr && r.psnr.label ? r.psnr.label : '',
      !r.psnr ? 'Off: turn on "Compute RGBA PSNR".' : (r.psnr.text === '…') ? 'Computed when the Mip level slider settles.' : !r.psnr.kind ? 'n/a: PSNR needs this format displayed on the GPU.' :
      (r.psnr.kind === 'RGBA' ? "The GPU's decode (read back) vs the exact decoded source pixels over RGBA, as KTX2 Studio. " :
       r.psnr.kind === 'RGB vs swizzled A' ? "The texture's RGB (read back) vs the swizzled source's alpha (alpha-to-opaque). " :
       "This format's channels (read back) vs the same channels of the swizzled source (BC4/R11: R; BC5/RG11: R,G). ") +
      'The reference is always the swizzled source: an RGBA32 transcode with the same swizzle. ' +
      'For formats without alpha the GPU returns A = 255, compared with the swizzled A (as KTX2 Studio): e.g. G into A + BC1 lowers the RGBA figure; the RGB/A breakdown shows why. ' +
      'One MSE pooled over those channels, peak 255, measured at the block-padded size, clamped to 0-100 dB (100 = identical).'));
   el.appendChild(metric('Threads', r.threaded ? String(r.poolCur + 1) + ' total' : '1 (off)', r.threaded ? r.poolCur + ' worker' + (r.poolCur === 1 ? '' : 's') + ' + the calling thread' : S.moduleName,
      'Threads this transcode was allowed to use: job pool workers plus the calling thread. RGBA32, 565, 4444 and very small images run on one thread regardless.'));
   el.appendChild(metric('Image Decoder', S.srcInfo.decoder, 'flags 0x' + r.flags.toString(16),
      'The library that decoded the image for this transcode. "flags" is the basisu_decode_flags value passed to the transcode call (0x800 = job pool allowed).'));
}

// ---------------------------------------------------------------------------------------------------------------------------
// Downloads: .dds and .ktx (KTX1), written here around the kept transcoded bytes of the last successful run.
// Byte layouts match the library's writers (write_dds_from_packed / write_ktx1_from_packed), so files equal basisu_image's.
function u32(arr, v) { arr.push(v & 0xFF, (v >>> 8) & 0xFF, (v >>> 16) & 0xFF, (v >>> 24) & 0xFF); }

// Uncompressed bytes per pixel come from the format's row (f.bpp, default 4 = RGBA32); f.rearrange[container] (optional) turns each level's
// transcoder bytes into the container's pixel layout (BGR565 in .dds/.ktx, RGBA4444 in .dds: lossless same-size bit-field permutations).
function unitBytes(f) { return (f.kind === 'compressed') ? (((f.id === 'cTFBC1_RGB') || (f.id === 'cTFBC4_R') || (f.id === 'cTFETC1_RGB') || (f.id === 'cTFETC2_RGB') || (f.id === 'cTFETC2_EAC_R11') || f.pvrtc) ? 8 : 16) : (f.bpp || 4); }
function containerLevels(f, levels, c) { const r = f.rearrange && f.rearrange[c]; return r ? levels.map(r) : levels; }

// levels: one Uint8Array per mip level (one for a single level); w, h: level 0's size. makeKTX1's dims (optional): each level's
// { width, height } (a chain's getMipChainInfo() levels); without it, level k is max(1, w >> k) x max(1, h >> k).
function makeDDS(f, levels, w, h, srgb)
{
   levels = containerLevels(f, levels, 'dds');
   const nl = levels.length;
   const dxgi = (srgb && f.dds[1]) ? f.dds[1] : f.dds[0];
   const block = f.kind === 'compressed';
   const bytes = unitBytes(f);   // bytes per block (or per pixel)
   const hd = [];
   u32(hd, 0x20534444);                                    // "DDS "
   u32(hd, 124);
   u32(hd, 0x1 | 0x2 | 0x4 | 0x1000 | (block ? 0x80000 : 0x8) | (nl > 1 ? 0x20000 : 0));   // CAPS|HEIGHT|WIDTH|PIXELFORMAT + LINEARSIZE or PITCH (+ MIPMAPCOUNT)
   u32(hd, h); u32(hd, w);
   u32(hd, block ? (((w + 3) >> 2) * ((h + 3) >> 2) * bytes) : w * bytes);
   u32(hd, 0); u32(hd, nl);                                // depth, mip count
   for (let i = 0; i < 11; i++) u32(hd, 0);
   u32(hd, 32); u32(hd, 0x4); u32(hd, 0x30315844);         // pixel format: FOURCC "DX10"
   for (let i = 0; i < 5; i++) u32(hd, 0);
   u32(hd, 0x1000 | (nl > 1 ? 0x400008 : 0)); u32(hd, 0); u32(hd, 0); u32(hd, 0); u32(hd, 0);   // caps TEXTURE (+ COMPLEX|MIPMAP)
   u32(hd, dxgi); u32(hd, 3); u32(hd, 0); u32(hd, 1); u32(hd, 0);     // DXT10: format, TEXTURE2D, misc, array size 1, misc2
   const out = new Uint8Array(hd.length + levels.reduce((a, l) => a + l.length, 0));
   out.set(hd, 0);
   let ofs = hd.length;
   for (const l of levels) { out.set(l, ofs); ofs += l.length; }   // the levels in order, no padding (as write_dds_from_packed)
   return out;
}

function makeKTX1(f, levels, w, h, srgb, dims)
{
   levels = containerLevels(f, levels, 'ktx');
   const hd = [0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A];
   u32(hd, 0x04030201);
   let glType = 0, typeSize = 1, glFormat = 0, internal, base;
   if (f.ktxRaw) { const k = f.ktxRaw; glType = k[0]; typeSize = k[1]; glFormat = k[2]; internal = (srgb && k[4]) ? k[4] : k[3]; base = k[5]; }
   else { internal = (srgb && f.ktx[1]) ? f.ktx[1] : f.ktx[0]; base = f.ktx[2]; }
   u32(hd, glType); u32(hd, typeSize); u32(hd, glFormat); u32(hd, internal); u32(hd, base);
   u32(hd, w); u32(hd, h); u32(hd, 0); u32(hd, 0); u32(hd, 1); u32(hd, levels.length); u32(hd, 0);   // depth, array, faces, levels, kv bytes
   // Per level (as create_ktx_texture_file_raw()): imageSize = the stored size (uncompressed rows padded to 4 bytes, GL_UNPACK_ALIGNMENT 4; block
   // levels as written, PVRTC1 below 8x8 texels being the 2x2 block minimum the API already wrote), the bytes, padding to 4 (mipPadding).
   const padded = (n) => (n + 3) & ~3;
   const stored = levels.map((l, k) =>
   {
      if (f.kind === 'compressed') return l;
      const lw = dims ? dims[k].width : Math.max(1, w >> k), lh = dims ? dims[k].height : Math.max(1, h >> k), row = lw * unitBytes(f), prow = padded(row);
      if (l.length !== row * lh) throw new Error('KTX1: level ' + k + ' has ' + l.length + ' bytes, expected ' + (row * lh) + ' (' + lw + 'x' + lh + ')');
      if (prow === row) return l;
      const o = new Uint8Array(prow * lh);
      for (let y = 0; y < lh; y++) o.set(l.subarray(y * row, (y + 1) * row), y * prow);
      return o;
   });
   const out = new Uint8Array(hd.length + stored.reduce((a, l) => a + 4 + padded(l.length), 0));
   out.set(hd, 0);
   let ofs = hd.length;
   for (const l of stored)
   {
      const n = padded(l.length);
      out.set([n & 0xFF, (n >>> 8) & 0xFF, (n >>> 16) & 0xFF, (n >>> 24) & 0xFF], ofs);
      out.set(l, ofs + 4);
      ofs += 4 + n;
   }
   return out;
}

// The containers and why one can't hold a format ('' = it can). Every format has a .KTX form; .DDS has no DXGI format for ETC, EAC, ASTC or PVRTC.
const CONTAINERS = ['dds', 'ktx'];
function containerReason(f, c) { return (c === 'dds' && !f.dds) ? 'DDS (DXGI) has no ' + f.label + ' format' : ''; }
function containersFor(f) { return CONTAINERS.filter((c) => !containerReason(f, c)); }
// The sRGB code of format f in container c (0 = none: the file always gets the UNORM code).
function srgbCode(f, c) { return (c === 'dds') ? (f.dds ? f.dds[1] : 0) : f.ktxRaw ? f.ktxRaw[4] : (f.ktx ? f.ktx[1] : 0); }

function updateDownloadUI()
{
   const sel = $('sel-container');
   const prev = sel.value;
   sel.textContent = '';
   const f = (S.last && !S.last.sourceOnly) ? S.last.fmt : null;
   const list = f ? containersFor(f) : [];
   // Both containers are always listed; one that can't hold the format is disabled, with the reason in its text and tooltip.
   for (const c of CONTAINERS)
   {
      const o = document.createElement('option');
      o.value = c;
      const why = f ? containerReason(f, c) : 'Transcode an image first';
      o.textContent = '.' + c.toUpperCase() + (f && why ? ' (n/a)' : '');
      o.disabled = !!why;
      o.title = why ? why + '.' : (c === 'dds' ? 'DDS with a DX10 header (DXGI format code).' : 'KTX version 1.');
      sel.appendChild(o);
   }
   sel.value = list.includes(prev) ? prev : (list[0] || prev || CONTAINERS[0]);
   sel.disabled = !list.length;
   $('btn-download').disabled = !list.length;
   $('download-card').classList.toggle('grayed', !list.length);   // no option applies (before a transcode)
   $('download-hint').textContent = (S.last && !f) ? 'No HDR format to download.' : !S.last ? 'Transcode an image first.' :
      'Downloads the bytes of the last run (' + f.label + (S.last.yFlip ? ', Y flipped' : '') + (S.last.chain ? ', all ' + S.last.chain.info.numLevels + ' mip level' + (S.last.chain.info.numLevels === 1 ? '' : 's') : '') + ').';
   updateSrgbUI();
}

// The sRGB label checkbox: disabled (its state kept, ignored) where the chosen container has no sRGB code for the format, with the reason as its tooltip.
function updateSrgbUI()
{
   const f = (S.last && !S.last.sourceOnly) ? S.last.fmt : null, c = $('sel-container').value;
   const none = !!f && containersFor(f).includes(c) && !srgbCode(f, c);
   const chk = $('chk-srgb');
   chk.disabled = !f || !containersFor(f).length || none;
   const tip = (none && f.hdr) ? 'HDR formats are always linear.' : none ? f.label + ' has no sRGB variant in .' + c.toUpperCase() + ': the file always gets the linear (UNORM) format code, whatever this box says.' : TIPS['chk-srgb'];
   chk.title = tip;
   chk.closest('label').title = tip;
}
$('sel-container').addEventListener('change', updateSrgbUI);

// The download of the last run: every level of a chain, else the single level.
function downloadFile()
{
   const L = S.last, f = L.fmt;
   const c = $('sel-container').value;
   const srgb = $('chk-srgb').checked;
   const levels = L.chain ? L.chain.dsts : [L.dst];
   const w = L.chain ? L.chain.info.levels[0].width : L.w, h = L.chain ? L.chain.info.levels[0].height : L.h;
   const data = (c === 'dds') ? makeDDS(f, levels, w, h, srgb) : makeKTX1(f, levels, w, h, srgb, L.chain ? L.chain.info.levels : null);
   const name = S.srcName.replace(/\.[^.]*$/, '') + '_' + f.label.toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/_$/, '') + (levels.length > 1 ? '_mips' : '') + '.' + c;
   return { data, name };
}

$('btn-download').addEventListener('click', () =>
{
   if (!S.last) return;
   let data, name;
   try { ({ data, name } = downloadFile()); }
   catch (e) { setErrorLine('Download failed: ' + e.message); log('download failed: ' + e.message, true); return; }
   const url = URL.createObjectURL(new Blob([data], { type: 'application/octet-stream' }));
   const a = document.createElement('a');
   a.href = url; a.download = name;
   document.body.appendChild(a); a.click(); a.remove();
   setTimeout(() => URL.revokeObjectURL(url), 60000);
   log('downloaded ' + name + ' (' + data.length + ' bytes)');
});

// ---------------------------------------------------------------------------------------------------------------------------
// Zoom (KTX2 Studio's steps: slider 0 = 0.5x, then 1x..8x), drag pan, wheel zoom about the cursor, touch pinch.
function zoomFromSlider(v) { v = Number(v); return v === 0 ? 0.5 : v; }

function applyZoom()
{
   const c = $('canvas');
   c.style.width = Math.round(c.width * S.zoom) + 'px';
   c.style.height = Math.round(c.height * S.zoom) + 'px';
   c.style.imageRendering = ($('sel-sampling').value === 'bilinear') ? 'auto' : '';   // '': the stylesheet's pixelated/crisp-edges
   $('zoom-value').textContent = S.zoom + 'x';
}

function setZoomSlider(v, cx, cy)
{
   const rng = $('rng-zoom'), viewer = $('viewer');
   v = Math.max(Number(rng.min), Math.min(Number(rng.max), v));
   const oldZoom = S.zoom, newZoom = zoomFromSlider(v);
   if (newZoom === oldZoom) return;
   const texX = (viewer.scrollLeft + cx) / oldZoom, texY = (viewer.scrollTop + cy) / oldZoom;
   rng.value = String(v);
   S.zoom = newZoom;
   applyZoom();
   viewer.scrollLeft = texX * newZoom - cx;
   viewer.scrollTop = texY * newZoom - cy;
}

(function setupViewer()
{
   const viewer = $('viewer');
   const pointers = new Map();
   let drag = null, pinch = null, lastWheel = 0;
   viewer.addEventListener('pointerdown', (e) =>
   {
      if (e.pointerType === 'mouse' && e.button !== 0) return;   // right/middle click: no drag
      if (e.target !== $('canvas') && e.pointerType === 'mouse') return;   // e.g. the scrollbar: let the browser scroll
      viewer.setPointerCapture(e.pointerId);
      pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (pointers.size === 1) { drag = { x: e.clientX, y: e.clientY, sl: viewer.scrollLeft, st: viewer.scrollTop }; viewer.classList.add('dragging'); }
      else if (pointers.size === 2) { const p = [...pointers.values()]; pinch = { d: Math.hypot(p[0].x - p[1].x, p[0].y - p[1].y), v: Number($('rng-zoom').value) }; drag = null; }
   });
   viewer.addEventListener('pointermove', (e) =>
   {
      if (!pointers.has(e.pointerId)) return;
      if (e.pointerType === 'mouse' && !e.buttons) { end(e); return; }   // the button was released outside (missed pointerup)
      pointers.set(e.pointerId, { x: e.clientX, y: e.clientY });
      if (drag) { viewer.scrollLeft = drag.sl - (e.clientX - drag.x); viewer.scrollTop = drag.st - (e.clientY - drag.y); }
      else if (pinch && pointers.size === 2)
      {
         const p = [...pointers.values()];
         const d = Math.hypot(p[0].x - p[1].x, p[0].y - p[1].y);
         if (!(pinch.d > 0) || !(d > 0)) return;
         const steps = Math.round(Math.log2(d / pinch.d) * 2);
         const rect = viewer.getBoundingClientRect();
         setZoomSlider(pinch.v + steps, (p[0].x + p[1].x) / 2 - rect.left, (p[0].y + p[1].y) / 2 - rect.top);
      }
   });
   function end(e) { pointers.delete(e.pointerId); if (pointers.size < 2) pinch = null; if (!pointers.size) { drag = null; viewer.classList.remove('dragging'); } }
   viewer.addEventListener('pointerup', end);
   viewer.addEventListener('pointercancel', end);
   viewer.addEventListener('lostpointercapture', end);
   viewer.addEventListener('wheel', (e) =>
   {
      if (!e.deltaY) return;   // horizontal swipe: let it scroll
      e.preventDefault();
      // One step per ~100 ms, so a trackpad's stream of wheel events doesn't jump straight to 0.5x or 8x.
      const now = performance.now();
      if (now - lastWheel < 100) return;
      lastWheel = now;
      const rect = viewer.getBoundingClientRect();
      setZoomSlider(Number($('rng-zoom').value) + (e.deltaY < 0 ? 1 : -1), e.clientX - rect.left, e.clientY - rect.top);
   }, { passive: false });
})();

// ---------------------------------------------------------------------------------------------------------------------------
// Copy report (device testing): UA, GL strings, extensions, module, last results.
$('btn-report').addEventListener('click', async () =>
{
   const text = [$('webgl-info-text').textContent, '', 'Image: ' + S.srcName, 'Results: ' + $('results').innerText.replace(/\n+/g, ' | ')].join('\n');
   const ta = $('report-text');
   try { await navigator.clipboard.writeText(text); log('report copied to the clipboard'); ta.hidden = true; }
   catch (e) { ta.hidden = false; ta.value = text; ta.select(); log('clipboard not available here: the report is in the text box (select and copy it)'); }
});

// ---------------------------------------------------------------------------------------------------------------------------
// Wiring
$('btn-open').addEventListener('click', () => { $('file-input').value = ''; $('file-input').click(); });
$('file-input').addEventListener('change', () => loadFile($('file-input').files[0]));
// Copy URI (KTX2 Studio's handler): the async clipboard API, else a hidden textarea + execCommand('copy') (non-secure contexts).
$('btn-copy-uri').addEventListener('click', async () =>
{
   const btn = $('btn-copy-uri');
   const uri = S.img ? (S.srcURI || S.srcName) : '';
   if (!uri) return;
   const originalText = btn.textContent;
   try
   {
      await navigator.clipboard.writeText(uri);
      btn.textContent = 'Copied!';
   }
   catch (err)
   {
      try
      {
         const ta = document.createElement('textarea');
         ta.value = uri;
         ta.style.position = 'fixed';
         ta.style.opacity = '0';
         document.body.appendChild(ta);
         ta.select();
         document.execCommand('copy');
         document.body.removeChild(ta);
         btn.textContent = 'Copied!';
      }
      catch (err2)
      {
         btn.textContent = 'Copy failed';
         log('Copy to clipboard failed: ' + err2, true);
      }
   }
   setTimeout(() => { btn.textContent = originalText; }, 1200);
});
document.addEventListener('dragover', (e) => e.preventDefault());
document.addEventListener('drop', (e) => { e.preventDefault(); loadFile(e.dataTransfer && e.dataTransfer.files[0]); });
$('sel-image').addEventListener('change', loadBuiltin);
$('sel-image-type').addEventListener('change', loadBuiltin);
$('sel-decoder').addEventListener('change', openImage);   // the decoder is fixed at construction: rebuild the ImageFile
for (const id of ['sel-method', 'chk-hq', 'chk-nofulletc2', 'chk-bc7exact', 'chk-alpha2opaque', ...SW_IDS, 'chk-yflip', 'chk-threads', 'chk-5x', 'chk-psnr'])
   $(id).addEventListener('change', runTranscode);
$('rng-threads').addEventListener('input', () => { $('threads-value').textContent = threadsText($('rng-threads').value); });
$('rng-threads').addEventListener('change', runTranscode);
$('chk-yflip').addEventListener('change', updateOptionUI);   // the libjpeg method hint says the method is ignored with Flip Y
$('btn-rerun').addEventListener('click', runTranscode);
// Mipmaps: options re-transcode; the mip 0 size can change PVRTC1's usability (square power of 2); the slider only re-displays.
function onMipOptionChange()
{
   if (S.img)
   {
      pickFormat();
      buildFormatList();
   }
   updateOptionUI();
   runTranscode();
}
for (const id of ['chk-mips', 'sel-div4', 'sel-mip-filter', ...MIP_SRGB_IDS]) $(id).addEventListener('change', onMipOptionChange);
$('inp-mip-smallest').addEventListener('change', () => { $('inp-mip-smallest').value = String(mipSmallest()); onMipOptionChange(); });
// Choosing the normal map fix-up makes R,G,B linear (normals aren't sRGB); they can be turned back on (then honored as asked). Going back to None
// restores the R,G,B boxes the fix-up cleared, unless the user changed one of them since.
$('sel-mip-fixup').addEventListener('change', () =>
{
   if (Number($('sel-mip-fixup').value))
   {
      if (!S.srgbSaved) S.srgbSaved = [0, 1, 2].map((i) => $(MIP_SRGB_IDS[i]).checked);
      for (let i = 0; i < 3; i++) $(MIP_SRGB_IDS[i]).checked = false;
   }
   else if (S.srgbSaved)
   {
      for (let i = 0; i < 3; i++) $(MIP_SRGB_IDS[i]).checked = S.srgbSaved[i];
      S.srgbSaved = null;
   }
   onMipOptionChange();
});
for (let i = 0; i < 3; i++) $(MIP_SRGB_IDS[i]).addEventListener('change', () => { S.srgbSaved = null; });   // the user's choice now wins
$('rng-mip').addEventListener('input', () => onMipSlider(false));
$('rng-mip').addEventListener('change', () => onMipSlider(true));
$('btn-sw-reset').addEventListener('click', () => { const def = String(swizzleDefault()); for (const id of SW_IDS) $(id).value = def; runTranscode(); });
$('sel-view').addEventListener('change', () => { S.userView = Number($('sel-view').value); redraw(); });
$('sel-bg').addEventListener('change', redraw);
$('inp-bg-color').addEventListener('input', redraw);   // live while the picker is open
$('sel-display').addEventListener('change', redraw);
$('rng-exposure').addEventListener('input', () => { updateExposureText(); redraw(); });
$('chk-debug').addEventListener('change', () =>
{
   const on = $('chk-debug').checked;
   $('log-panel').hidden = !on; $('log-resizer').hidden = !on;
   document.body.classList.toggle('log-open', on);
   if (on) { const p = $('log-panel'); p.textContent = g_log.join('\n'); p.scrollTop = p.scrollHeight; }
});
// Drag the bar above the debug panel to make it taller or shorter.
(function setupLogResizer()
{
   const bar = $('log-resizer'), panel = $('log-panel');
   let start = null;
   bar.addEventListener('pointerdown', (e) => { bar.setPointerCapture(e.pointerId); start = { y: e.clientY, h: panel.getBoundingClientRect().height }; e.preventDefault(); });
   bar.addEventListener('pointermove', (e) =>
   {
      if (!start) return;
      // keep some of the viewer visible; at the bottom (touch/narrow screens) up to 80% of the screen height
      const maxH = document.body.classList.contains('log-bottom') ? Math.max(80, Math.round(window.innerHeight * 0.8)) :
         Math.max(80, panel.parentElement.getBoundingClientRect().height - 120);
      panel.style.height = Math.round(Math.min(maxH, Math.max(40, start.h + (start.y - e.clientY)))) + 'px';
   });
   const end = () => { start = null; };
   bar.addEventListener('pointerup', end);
   bar.addEventListener('pointercancel', end);
   bar.addEventListener('lostpointercapture', end);
})();
// Touch and narrow screens: the debug output goes at the very bottom of the page (below the options), so it never squeezes the viewer or the
// results; the page scrolls down to it. Mouse desktops wider than 1000 px keep it under the results.
(function placeLogPanel()
{
   const mq = window.matchMedia ? window.matchMedia('(max-width: 1000px), (pointer: coarse)') : null;
   const bar = $('log-resizer'), panel = $('log-panel'), results = $('results');
   const place = () =>
   {
      const bottom = !!(mq && mq.matches);
      document.body.classList.toggle('log-bottom', bottom);
      if (bottom) { document.body.appendChild(bar); document.body.appendChild(panel); }
      else { results.after(bar, panel); }
   };
   place();
   if (mq) { if (mq.addEventListener) mq.addEventListener('change', place); else mq.addListener(place); }
})();
$('sel-sampling').addEventListener('change', applyZoom);
// Reset view: only the view settings go back to a fresh page load's defaults (zoom 1x, no pan, Point upscaling, Display Compressed, Checkerboard
// background and its default color, Channel(s) to View RGBA or the format's first channel set). No transcode setting changes, nothing is
// transcoded again, and the mip level slider keeps its level. Loading a new image does the same (setSource()) and also starts at mip level 0.
function resetViewControls()
{
   $('rng-zoom').value = '1';
   S.zoom = zoomFromSlider(1);
   $('sel-sampling').value = 'point';
   applyZoom();
   const v = $('viewer');
   v.scrollLeft = 0; v.scrollTop = 0;
   $('sel-display').value = '0';
   $('rng-exposure').value = '0';
   updateExposureText();
   $('sel-bg').value = 'checker';
   $('inp-bg-color').value = '#ff00ff';
   S.userView = 0;
   $('sel-view').value = '0';   // before a load updateOptionUI() returns early: RGBA, as at page load
}
function resetView()
{
   resetViewControls();
   updateOptionUI();   // picks the View for the current format (as at load); updates only the options' derived state
   redraw();   // drawView() also updates the Display note
}
$('btn-view-reset').addEventListener('click', resetView);
$('rng-zoom').addEventListener('input', () => { const v = $('viewer'); setZoomSlider(Number($('rng-zoom').value), v.clientWidth / 2, v.clientHeight / 2); });
// ---------------------------------------------------------------------------------------------------------------------------
// Tooltips (title text). Keys are element ids; "id/value" targets one <option>. Labels get the same text as their control.
const TIPS = {
   'badge-module': 'The transcoder WebAssembly module in use, picked by feature detection (threads, SIMD, wasm64). Override with ?nothreads, ?nosimd, ?nowasm64 or ?debugmodule.',
   'badge-features': 'The active module\'s WebAssembly features: WASM64 (64-bit memory) or WASM32, WASM threads, and WASM SIMD. Override with ?nothreads, ?nosimd or ?nowasm64.',
   'badge-threads': "Whether this module can transcode on multiple threads, and its job pool's maximum worker count. Threads need a cross-origin isolated page (COOP/COEP headers, HTTPS or localhost).",
   'sel-image': 'A test image shipped with the page. It loads in the file type chosen below.',
   'sel-image/proc': 'Raw RGBA pixels generated by this page (253 x 189: gradients, 1-pixel checker and lines, solid blocks, rings; the alpha one adds alpha ramps, holes and solid alpha) and opened with ImageFile.fromRGBA32(): no file, no decoder. The file type and JPEG decoder don\'t apply.',
   'sel-image/proc-hdr': 'Linear light float pixels generated by this page (253 x 189) and opened with HDRImage.fromFloat32(): ramps from 1/256 to 256, and a spot at 65504, the brightest half float. Lower the exposure to see them.',
   'sel-image/exr': "One of KTX2 Studio's .exr test images, read with tinyexr in its own module. The file type and JPEG decoder don't apply.",
   'sel-image/uhdr': "An Ultra HDR (gain map) JPEG, read with libultrahdr in its own module. The file type and JPEG decoder don't apply.",
   'sel-image-type': 'Which copy of the built-in test image to load: JPEG, PNG, WebP, JPEG XL (only with a module built with libjxl), QOI, TGA, BMP, GIF, or RGB JPEG (a JPEG that stores R, G, B directly, with no YCbCr transform: Adobe marker transform 0, 4:4:4; only some images have one). If the image has no copy of that type, the PNG is used.',
   'sel-image-type/jxl': 'cjxl copies of the PNGs (quality 75; rgb_channels and kodim18_64x64 lossless).',
   'sel-image-type/qoi': 'Lossless QOI copies of the PNGs.',
   'sel-image-type/tga': 'Lossless TGA copies (RLE, top-down) of the PNGs.',
   'sel-image-type/bmp': 'Lossless BMP copies of the PNGs (24-bit; RGBA images 32-bit).',
   'sel-image-type/gif': '256-color GIF copies of the PNGs (RGBA images: alpha below 128 is transparent).',
   'btn-open': 'Load your own JPEG, PNG, WebP, JPEG XL, QOI, TGA, BMP, GIF or EXR (or drop a file on the page). The format comes from the file extension only (.jpg/.jpeg/.jfif, .png, .webp, .jxl, .qoi, .tga, .bmp, .gif, .exr); the bytes are never sniffed, so a wrong extension is an error. A .jpg that libultrahdr can decode as Ultra HDR opens as HDR.',
   'sel-decoder': 'Which library decodes JPEG files. PNG, WebP, QOI, TGA, BMP and GIF always use Wuffs, JPEG XL always libjxl. Changing it reopens the image.',
   'sel-decoder/0': 'libjpeg / libjpeg-turbo if this module was built with it, otherwise Wuffs.',
   'sel-decoder/1': 'The Wuffs decoder. It decodes the whole image to memory before encoding.',
   'sel-decoder/2': 'The libjpeg this module was compiled against, as the transcoder reports it (getImageLibJPEGVersion()). It decodes rows in a stream. Unavailable if not compiled in.',
   'sel-method': 'How the libjpeg path decodes and encodes. Every method writes identical bytes; only speed and temporary memory differ. Used only when libjpeg decodes the image.',
   'sel-method/0': "The library's default: Streaming, or Groups with threads when the image fits one streaming buffer and has fewer than twice as many steps as Groups' bands (small images).",
   'sel-method/1': 'Encodes small steps of block rows as they are decoded, using the least memory. With threads, decoding overlaps the encode.',
   'sel-method/2': 'Decodes large groups of rows (up to 64 MB each) and encodes each group in one call.',
   'chk-hq': 'Slower, higher quality encoding for BC1, BC3 (color), BC7, ETC2 RGB/RGBA and EAC R11/RG11, and for BC6H and ASTC HDR 4x4. No effect on ASTC LDR 4x4.',
   'chk-nofulletc2': 'ETC2 RGB and ETC2 RGBA only: encodes color as plain ETC1 blocks, not with the full ETC2 encoder (planar, T, H and ETC1 modes). Faster, lower quality.',
   'chk-bc7exact': 'BC7 only: fully opaque blocks decode alpha as exactly 255 (by default they may decode as 254). Costs about 0.1-0.2 dB RGB PSNR; not slower.',
   'chk-alpha2opaque': "ETC1, ETC2 RGB and PVRTC1 RGB, when the swizzled image has alpha (the image API's getSwizzledHasAlpha()): encodes the swizzled image's alpha (as gray) instead of RGB, for keeping alpha in a second opaque texture. Ignored otherwise.",
   'swizzle-title': 'The source channel each output channel reads, or the constant 0 or 255, applied right after decoding (before everything else). Default = the same channel (R from R, ...). A = 255 forces an opaque image. BC4 / EAC R11 store the swizzled R, BC5 / EAC RG11 the swizzled R,G; slots a format doesn\'t store are ignored. A of an image without alpha reads 255. PSNR, Delta and the heat map compare against the swizzled source.',
   'sel-sw0': 'Source channel of output R. Default = R. BC4 / EAC R11 store this channel; BC5 / EAC RG11 store it as their first channel.',
   'sel-sw1': 'Source channel of output G. Default = G. BC5 / EAC RG11 store it as their second channel.',
   'sel-sw2': 'Source channel of output B. Default = B.',
   'sel-sw3': 'Source of output A. Default = A (255 for an image without alpha). E.g. G puts the green channel in alpha; with Alpha to opaque formats, ETC1 / ETC2 RGB / PVRTC1 RGB then encode it as gray. 255 makes the image opaque; 0 fully transparent.',
   'sel-sw0/4': 'The constant 0 (cImageSwizzleZero).', 'sel-sw0/5': 'The constant 255 (cImageSwizzleOne).',
   'sel-sw1/4': 'The constant 0 (cImageSwizzleZero).', 'sel-sw1/5': 'The constant 255 (cImageSwizzleOne).',
   'sel-sw2/4': 'The constant 0 (cImageSwizzleZero).', 'sel-sw2/5': 'The constant 255 (cImageSwizzleOne).',
   'sel-sw3/4': 'The constant 0 (cImageSwizzleZero): fully transparent.', 'sel-sw3/5': 'The constant 255 (cImageSwizzleOne): forces an opaque image.',
   'btn-sw-reset': 'Sets all four swizzle selects back to Default (no swizzle).',
   'chk-yflip': 'Flips the image vertically right after decoding and the swizzle (for a bottom-left texture origin, as in OpenGL). The reference for PSNR / Delta / heat map is flipped the same way. The whole image is decoded into memory first; the libjpeg method is ignored.',
   'chk-threads': "Lets the transcode use the module's job pool (cDecodeFlagsAllowJobPool). Needs a threaded module. RGBA32, 565, 4444 and very small images always run on one thread.",
   'rng-threads': 'Number of job pool workers. The calling thread also works, so total = workers + 1. The pool is resized before the timed runs, so resizing is not in the timing.',
   'chk-5x': 'Times five transcodes (after one untimed warm-up) and reports the fastest and the median. Use it for steadier numbers.',
   'btn-rerun': 'Transcodes again with the current settings, for a fresh timing.',
   'chk-psnr': "Compares the GPU's decode (read back) with the exact decoded source pixels, over RGBA for every format, opaque ones too (as KTX2 Studio). BC4/BC5/EAC compare their channels; alpha-to-opaque compares RGB with the swizzled alpha. The reference is the swizzled source (an RGBA32 transcode with the same swizzle). Needs the format displayed on the GPU.",
   'chk-debug': "Shows a log panel under the results with per-transcode details (flags, the swizzle sent, each run's time). Module messages always go there and to the browser console.",
   'chk-clearconsole': 'Clears the browser console and the log panel before each transcode.',
   'sel-container': 'Container for the download. .DDS (DX10 header): BC1, BC3, BC4, BC5, BC7, RGBA32, RGB565 and BGR565 (DXGI B5G6R5_UNORM; BGR565 stored with R and B swapped) and RGBA4444 (DXGI B4G4R4A4_UNORM, stored A on top); DDS has no ETC, EAC, ASTC or PVRTC formats. .KTX (KTX version 1): every format (RGB565 / BGR565: GL_RGB565, BGR565 with R and B swapped; RGBA4444: GL_RGBA4).',
   'chk-srgb': 'Writes the sRGB format code in the file header in place of the linear (UNORM) one. The texture bytes are identical either way. Disabled for formats without an sRGB code (BC4, BC5, ETC1, EAC, RGB565, BGR565, RGBA4444).',
   'btn-download': "Saves the last successful transcode's bytes in the chosen container. LDR files match basisu_image -dds / -ktx byte for byte.",
   'btn-report': 'Copies the WebGL info, the image name and the last results to the clipboard, for device test reports. If the clipboard is unavailable, the text appears in a box to copy by hand.',
   'chk-mips': 'Makes the whole mipmap chain in one call (ImageFile.transcodeMipChain(): one decode, then each level filtered from the previous one (Filter) and encoded). The Mip level slider above the image picks the level shown; downloads hold every level.',
   'inp-mip-smallest': "Levels are added while the larger dimension (max of width and height) is above this, as basisu's -mip_smallest: 1 = down to 1x1; 4 = the last level's larger dimension is 4 or less (e.g. 4x2 for a 64x32 image).",
   'mip-srgb-title': 'Channels averaged in linear light (sRGB data). Default R,G,B sRGB, A linear. Uncheck all for normal maps and other non-color data.',
   'sel-mip-filter': 'How each level is made from the previous one. Box: the 2x2 average (the default; the fastest). 4-tap (cr4): Catmull-Rom [-1 9 9 -1]/16, crisper, but more aliasing (moire, shimmer) than the box. Edges are clamped.',
   'sel-mip-fixup': 'Normal map: R,G,B are tangent-space X,Y,Z; every level below 0 is renormalized to unit length (A untouched). Picking it clears the R,G,B sRGB boxes; going back to None restores them unless you changed them meanwhile.',
   'sel-div4': 'D3D11/12 require mip 0\'s width and height to be multiples of 4 (whole blocks). This makes them so, before the mips are made. Works without "Generate mipmaps" too (one level).',
   'sel-div4/0': 'Keep the image\'s size (no change).',
   'sel-div4/1': 'Pad up to the next multiples of 4 by repeating the last column and row (the texels the block encoders see anyway).',
   'sel-div4/2': 'Point resample up to the next multiples of 4: each new texel is the nearest source texel (no blur); up to 3 rows/columns are duplicated, spread evenly.',
   'rng-mip': 'The mip level shown (and compared). Moving it re-displays the levels already transcoded; it doesn\'t transcode again.',
   'sheet-toggle': 'Show or hide the options panel.',
   'rng-zoom': 'Zoom from 0.5x to 8x. Also: mouse wheel, pinch on touch screens; drag the image to pan.',
   'btn-view-reset': 'Reset zoom, pan, upscaling, Display, background and channels to defaults',
   'sel-sampling': 'How the browser scales the canvas when zoomed: Point (sharp texels) or Bilinear (smooth). The texture itself is always sampled one texel per pixel.',
   'rng-exposure': 'Multiplies the linear HDR values before the conversion to sRGB, clamped to 0-1 (display only, no tone mapping). At 1/64x, white is the value 64. 1 EV = a factor of 2.',
   'sel-display': 'What the viewer draws. Source, Delta and the heat map need the format displayed on the GPU.',
   'sel-display/0': "The GPU's decode of the transcoded texture.",
   'sel-display/1': 'The exact pixels the encoder was fed: the decoded image after the swizzle (an RGBA32 transcode with the same swizzle). HDR: the half float source pixels.',
   'sel-display/2': 'Per channel: 128 + 2 x (compressed - source), clamped to 0-255. Mid-gray means no error. In the RGBA view only RGB is drawn; use Channel(s) to View = A for the alpha error.',
   'sel-display/3': 'As Delta x2 with the error scaled by 4, to show smaller errors.',
   'sel-display/4': "Length of each pixel's error vector over the \"Channel(s) to View\" channels that the output texture stores (BC4/R11 1D, BC5/RG11 2D, RGB formats 3D even in the RGBA view, alpha formats 4D in RGBA / 3D in RGB, one channel 1D), in 0-255 units. Inferno colors: black = 0, pale yellow = 32 or more.",
   'display-note': "Source, Delta and the heat map compare against the GPU's decode, so they need a format this WebGL context can display.",
   'sel-view': 'Which channels are drawn. RGBA blends over the background; RGB ignores alpha; R, G, B and A show one channel as grayscale. It also picks the channels the error heat map measures.',
   'overlay': 'The transcoded texture can\'t be displayed here, so this is the decoded source image. Timing and download still apply to the transcoded result.',
};
function applyTooltips()
{
   for (const [key, tip] of Object.entries(TIPS))
   {
      const [id, val] = key.split('/');
      const el = $(id);
      if (!el) continue;
      if (val !== undefined) { const o = [...el.options].find((x) => x.value === val); if (o) o.title = tip; continue; }
      el.title = tip;
      const lab = el.closest('label');
      if (lab && !lab.title) lab.title = tip;
   }
}
applyTooltips();
updateDownloadUI();   // the initial state: grayed (select, Download and sRGB label disabled) until a transcode

// Phones (the page scrolls there, style.css): opening the options brings them to the top of the screen.
const g_phoneMQ = window.matchMedia ? window.matchMedia('(max-width: 600px), (max-width: 1000px) and (max-height: 500px)') : null;
$('sheet-toggle').addEventListener('click', () =>
{
   const open = !$('sidebar').classList.toggle('collapsed');
   if (open && g_phoneMQ && g_phoneMQ.matches) $('sheet-toggle').scrollIntoView({ block: 'start' });
});
// Help / About (as KTX2 Studio's): the URL options that pick the module (shared text: ../url_options_help.js), the module each gives in this
// browser (moduleScript()'s rule, first candidate), and the module loaded now.
$('btn-help').addEventListener('click', async () =>
{
   $('help-dialog').showModal();
   const det = await detectWasmFeatures();
   const pick = async (names) =>
   {
      const on = (n) => names.includes(n);
      const threads = !on('nothreads') && det.threads && det.coi;
      const src = moduleScript(threads, threads && det.memory64 && !on('nowasm64'), !on('nosimd') && det.simd);
      return (on('debugmodule') ? 'build_debug/' : 'build/') + src.replace(/^.*\//, '');
   };
   await fillUrlOptionsHelp($('help-url-options'), { options: ['nothreads', 'nosimd', 'nowasm64', 'debugmodule'], combos: [['nothreads', 'nosimd'], ['nowasm64', 'nosimd']],
      pick, loaded: S.moduleName ? (S.moduleIsDebug ? 'build_debug/' : 'build/') + S.moduleName + '.js' : '',
      why: [S.threadsReason ? 'no threads: ' + S.threadsReason : (S.threadsAvailable ? 'threads' : 'no threads'),
            'WASM SIMD ' + (det.simd ? 'supported' : 'not supported'), 'WASM64 ' + (det.memory64 ? 'supported' : 'not supported'),
            'a module that fails to load falls back to the next one'].join('; ') });
});
// Licenses / Attribution dialog
{
   const btnLicenses = $('btn-licenses');
   const licensesDlg = $('licenses-dialog');
   const licensesBody = $('licenses-dialog-body');
   const btnLicensesClose = $('btn-licenses-close');
   const btnLicensesCloseX = $('btn-licenses-close-x');
   if (btnLicenses && licensesDlg)
   {
      const closeLicensesDialog = () =>
      {
         if (typeof licensesDlg.close === 'function')
         {
            if (licensesDlg.open) licensesDlg.close();
         }
         else
         {
            if (typeof licensesDlg.removeAttribute === 'function') licensesDlg.removeAttribute('open');
            btnLicenses.focus();
         }
      };
      btnLicenses.addEventListener('click', () =>
      {
         if (typeof licensesDlg.showModal === 'function')
         {
            if (!licensesDlg.open) licensesDlg.showModal();
         }
         else if (typeof licensesDlg.setAttribute === 'function')
         {
            licensesDlg.setAttribute('open', '');
         }
         if (licensesBody) licensesBody.scrollTop = 0;
      });
      licensesDlg.addEventListener('click', (e) => { if (e.target === licensesDlg) closeLicensesDialog(); });
      if (btnLicensesClose) btnLicensesClose.addEventListener('click', closeLicensesDialog);
      if (btnLicensesCloseX) btnLicensesCloseX.addEventListener('click', closeLicensesDialog);
      // Fallback Escape handling only for browsers without native showModal()
      document.addEventListener('keydown', (e) =>
      {
         if (e.key === 'Escape' && typeof licensesDlg.hasAttribute === 'function' && licensesDlg.hasAttribute('open') && typeof licensesDlg.showModal !== 'function')
            closeLicensesDialog();
      });
   }
}
// Phones start with the options sheet collapsed, so the image and results get the screen; "Options" opens it.
if (window.matchMedia && window.matchMedia('(max-width: 1000px)').matches) $('sidebar').classList.add('collapsed');

// Shut down the module's job pool before the page exits: otherwise Safari leaks its threads on every reload (see the WARNING at the top of
// basis_wrappers.cpp). If the page comes back (the Back button), the next threaded transcode creates the pool again.
window.addEventListener('pagehide', () =>
{
   if (S.module && S.poolCur > 0) { S.module.setGlobalJobPoolThreads(0); S.poolCur = 0; }
});

document.addEventListener('DOMContentLoaded', async () => { startUltraHDR(); await loadManifest(); loadModule(); });
