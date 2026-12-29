/**
 * Basis Universal — .KTX2 / .basis / .DDS Texture Transcoding Test & Viewer
 * Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0
 *
 * Developer Reference & Testing Tool:
 *   - Uses ONLY the transcoder-only WASM builds (`../transcoder/build/basis_transcoder*.js`).
 *     Zero encoder footprint, zero third-party runtime dependencies.
 *   - Automatically selects the optimal WASM build (WASM64 vs WASM32, pthreads vs ST, SIMD vs scalar)
 *     using feature detection (`wasm-feature-detect.js` + `self.crossOriginIsolated`).
 *   - Classifies uploaded/fetched files by initial magic bytes (ignoring extension) and opens them
 *     through the high-level JS wrappers `Module.KTX2File`, `Module.BasisFile`, or `Module.DDSFile`.
 *   - Supports both:
 *       * 2D Texture Mode (KTX2 Studio style): single mip/face/layer uploaded as a non-mipmapped,
 *         block-padded level-0 texture with UV bounds clamping + KTX2 Studio's 2D deblocking shader.
 *       * 3D Preview Mode (shader_deblocking style): Cube / Sphere / Torus / Teapot / Floor / Quad
 *         using a real mipmapped TEXTURE_2D or TEXTURE_CUBE_MAP + mipmap-aware dFdx/dFdy (and optional
 *         aniso-aware Jacobian singular-value) deblocking shader, with automatic mipmap disabling +
 *         UI warning if mip 0 is not divisible by 4 for BC/ETC formats.
 */
'use strict';

(function () {

// ===========================================================================
// 1. Constants, Sample Catalog & URL Parameters
// ===========================================================================
const ZOOM_STEPS = [0.125, 0.25, 0.5, 1, 1.5, 2, 3, 4, 6, 8, 12, 16];
const FACE_NAMES = ['+X', '-X', '+Y', '-Y', '+Z', '-Z'];
const BASIS_TEX_TYPES = ['2D', '2D Array', 'Cubemap Array', 'Video Frames', 'Volume (3D)'];

// Curated sample groups covering .basis, .ktx2, and .dds (LDR, HDR, alpha, mips, cubemap, non-div4).
const BUILTIN_SAMPLES = [
   { group: '.KTX2 — Mipmapped, Deblocking, Cubemap & HDR', items: [
      { label: 'kodim23.ktx2 — XUASTC 12×12 (mipmapped, deblocking)', url: '../shader_deblocking/assets/kodim23.ktx2' },
      { label: 'cubemap_etc1s_mipmapped.ktx2 — ETC1S 6-face Cubemap (mips)', url: 'assets/cubemap_etc1s_mipmapped.ktx2' },
      { label: 'kodim23_250x186_xuastc_10x8.ktx2 — Non-div-4 XUASTC 10×8 (mips)', url: 'assets/kodim23_250x186_xuastc_10x8.ktx2' },
      { label: 'desk.ktx2 — UASTC HDR (HDR)', url: '../ktx2_studio/assets/desk.ktx2' },
      { label: 'yucca.ktx2 — UASTC HDR (HDR)', url: '../ktx2_studio/assets/yucca.ktx2' },
      { label: 'poster_hdr.ktx2 — UASTC HDR (HDR)', url: '../ktx2_studio/assets/poster_hdr.ktx2' },
   ]},
   { group: '.DDS — Built-in DDSFile Transcoder API', items: [
      { label: 'kodim18_bc7_mipmapped.dds — BC7 LDR (mipmapped)', url: 'assets/kodim18_bc7_mipmapped.dds' },
      { label: 'desk_bc6h_hdr_mipmapped.dds — BC6H HDR (mipmapped)', url: 'assets/desk_bc6h_hdr_mipmapped.dds' },
   ]},
   { group: '.basis — LDR, Alpha, Mipmapped & XUASTC', items: [
      { label: 'kodim01_mipmapped.basis — ETC1S (10 mip levels)', url: 'assets/kodim01_mipmapped.basis' },
      { label: 'alpha3.basis — ETC1S + Alpha', url: 'assets/alpha3.basis' },
      { label: 'lake.basis — XUASTC LDR 5×4', url: 'assets/lake.basis' },
      { label: 'kodim03.basis — ETC1S', url: 'assets/kodim03.basis' },
      { label: 'kodim03_uastc.basis — UASTC LDR 4×4', url: 'assets/kodim03_uastc.basis' },
      { label: 'kodim18_uastc.basis — UASTC LDR 4×4', url: 'assets/kodim18_uastc.basis' },
      { label: 'kodim20.basis — ETC1S', url: 'assets/kodim20.basis' },
      { label: 'kodim20_1024x1024.basis — ETC1S 1024×1024 (square PoT)', url: 'assets/kodim20_1024x1024.basis' },
      { label: 'frymire_uastc_1024.basis — UASTC 1024×1024 (square PoT)', url: 'assets/frymire_uastc_1024.basis' },
   ]},
   { group: '.basis — HDR (UASTC HDR 4×4, ASTC HDR 6×6 & 6×6i)', items: [
      { label: 'desk.basis — UASTC HDR 4×4', url: 'assets/desk.basis' },
      { label: 'desk_6x6.basis — ASTC HDR 6×6', url: 'assets/desk_6x6.basis' },
      { label: 'desk_6x6i.basis — UASTC HDR 6×6i', url: 'assets/desk_6x6i.basis' },
      { label: 'kodim23_hdr.basis — UASTC HDR 4×4', url: 'assets/kodim23_hdr.basis' },
   ]},
   { group: 'Synthetic 32bpp RGBA8 — Deblocking Diagnostics', items: [
      { label: 'Synthetic 512×512 — Mip-Colored Checker (12×12)', url: 'synthetic:mip_checker:512x512:12x12' },
      { label: 'Synthetic 512×512 — Red/Blue Checker (12×12, all mips)', url: 'synthetic:rb_checker:512x512:12x12' },
      { label: 'Synthetic 512×512 — Solid Color Per Mip (R/B/G/Y)', url: 'synthetic:mip_solid:512x512:12x12' },
      { label: 'Synthetic 512×512 — Quantized Smooth Ramp (12×12)', url: 'synthetic:quant_ramp:512x512:12x12' },
      { label: 'Synthetic 500×370 NPOT — Mip-Colored Checker (12×12)', url: 'synthetic:mip_checker:500x370:12x12' },
   ]},
];

const DEFAULT_SAMPLE_URL = '../shader_deblocking/assets/kodim23.ktx2';

// Parse URL query options (matching ktx2_studio / basisu_image / video_test conventions).
const URL_PARAMS = new URLSearchParams(window.location.search);
function hasUrlFlag(name) {
   if (!URL_PARAMS.has(name)) return false;
   const v = (URL_PARAMS.get(name) || '').trim().toLowerCase();
   return v !== '0' && v !== 'false';
}
const OPT_NO_THREADS  = hasUrlFlag('nothreads');
const OPT_NO_SIMD     = hasUrlFlag('nosimd');
const OPT_NO_WASM64   = hasUrlFlag('nowasm64');
const OPT_NO_WEBGL    = hasUrlFlag('nowebgl');
const OPT_DEBUG_MOD   = hasUrlFlag('debugmodule');
const OPT_FILE        = URL_PARAMS.get('file') || URL_PARAMS.get('sample') || '';
const OPT_INIT_MODE   = (URL_PARAMS.get('mode') || '').trim().toLowerCase();
const OPT_INIT_TARGET = (URL_PARAMS.get('target') || '').trim().toLowerCase();
const OPT_INIT_DEBLOCK = (URL_PARAMS.get('deblock') || '').trim().toLowerCase();

// WebGL2 compressed texture internalFormat enums (all linear/UNORM — shader handles Linear->sRGB).
const GL_FMT = {
   // ASTC LDR/HDR (linear enums; W-major order differs from Basis enum order — keyed by 'W,H')
   ASTC_4x4:   0x93B0, ASTC_5x4:   0x93B1, ASTC_5x5:   0x93B2, ASTC_6x5:   0x93B3,
   ASTC_6x6:   0x93B4, ASTC_8x5:   0x93B5, ASTC_8x6:   0x93B6, ASTC_8x8:   0x93B7,
   ASTC_10x5:  0x93B8, ASTC_10x6:  0x93B9, ASTC_10x8:  0x93BA, ASTC_10x10: 0x93BB,
   ASTC_12x10: 0x93BC, ASTC_12x12: 0x93BD,
   // BPTC
   BC7:  0x8E8C, // COMPRESSED_RGBA_BPTC_UNORM_EXT
   BC6H: 0x8E8F, // COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT
   // S3TC
   BC1:  0x83F0, // COMPRESSED_RGB_S3TC_DXT1_EXT
   BC3:  0x83F3, // COMPRESSED_RGBA_S3TC_DXT5_EXT
   // RGTC
   BC4:  0x8DBB, // COMPRESSED_RED_RGTC1_EXT
   BC5:  0x8DBD, // COMPRESSED_RED_GREEN_RGTC2_EXT
   // ETC2 / EAC
   ETC2_RGB:  0x9274, // COMPRESSED_RGB8_ETC2
   ETC2_RGBA: 0x9278, // COMPRESSED_RGBA8_ETC2_EAC
   EAC_R11:   0x9270, // COMPRESSED_R11_EAC
   EAC_RG11:  0x9272, // COMPRESSED_RG11_EAC
   // ETC1
   ETC1_RGB:  0x8D64, // COMPRESSED_RGB_ETC1_WEBGL
   // PVRTC1
   PVRTC1_RGB:  0x8C00, // COMPRESSED_RGB_PVRTC_4BPPV1_IMG
   PVRTC1_RGBA: 0x8C02, // COMPRESSED_RGBA_PVRTC_4BPPV1_IMG
};

const ASTC_FOOTPRINTS = [
   [4,4], [5,4], [5,5], [6,5], [6,6], [8,5], [8,6],
   [8,8], [10,5], [10,6], [10,8], [10,10], [12,10], [12,12],
];

// ===========================================================================
// 2. Application State & DOM Helpers
// ===========================================================================
const $ = (id) => document.getElementById(id);

const state = {
   Module: null,
   moduleFile: '',
   moduleWhy: '',
   wasmFeatures: null,
   threadedModule: false,
   poolMax: 0,
   workerCount: 1,
   useThreads: false,

   renderer: null,
   caps: null,
   targets: [],            // Built dynamically from Module.transcoder_texture_format at init

   // Active loaded texture handle (kept open for instant mip/face/layer/target switching)
   handle: null,
   fileBytes: 0,
   fileName: '',
   loadedUri: '',

   // View & subresource state
   viewMode: '2d',         // '2d' | '3d'
   targetChoice: 'auto',   // 'auto' | target.id
   activeTarget: null,
   mipLevel: 0,
   faceIndex: 0,
   layerIndex: 0,

   // Display parameters
   zoom: 1.0,
   fitMode: true,
   mesh3D: 'cube',         // 'cube' | 'sphere' | 'torus' | 'teapot' | 'floor' | 'quad'
   autoSpin: false,
   dragging3D: false,      // Pauses auto-spin while the user is actively dragging/pinching in 3D
   forceMip0: false,       // Clamps TEXTURE_MAX_LOD = 0 & uMaxLod = 0 in 3D mode
   filterMode: 'bilinear', // 'point' | 'bilinear' | 'trilinear' | 'aniso'
   lastFilter3D: 'trilinear', // Preserves 3D filter choice across 2D <-> 3D mode switches
   glErrCounts: new Map(), // Rate-limits identical WebGL error log messages to <= 10 occurrences
   channel: 0,             // 0=RGBA, 1=RGB, 2=R, 3=G, 4=B, 5=A, 6=Normal
   bgMode: 'checker',      // 'checker' | 'color'
   bgRgb: [1.0, 0.0, 1.0],
   lin2srgb: false,
   exposureEV: 0,
   toneMap: 0,             // 0=Clamp, 1=ACES, 2=Reinhard

   // Deblocking & channel overrides
   deblockEnabled: true,
   deblockMode: 'auto',
   deblockVis: 0,          // 0=Normal, 1=Edge weights, 2=Delta * 8, 3=Split compare (Off | On)
   splitPos: 0.5,          // [0.05..0.95] horizontal split divider for deblockVis === 3
   anisoDeblockLod: true,
   deblockState: null,
   texCpuDeblocked: false, // Belt-and-suspenders guard: tracks whether active glTex was CPU-deblocked
   channel0: -1,           // [-1..3]: transcoder channel0 override (R for BC4/EAC R11/BC5/EAC RG11)
   channel1: -1,           // [-1..3]: transcoder channel1 override (G for BC5/EAC RG11)

   // Active GPU texture & upload metadata
   glTex: null,
   glIsCubemap: false,
   uploadedLevels: 1,
   uploadW: 1,
   uploadH: 1,
   origW: 1,
   origH: 1,
   gpuBytes: 0,
   lastTranscodeMs: 0,
   lastBenchSummary: '',
   mipDisabledWarning: '',

   // 3D camera & animation
   cam: { x: 0, y: 0, z: -2.0, yaw: 28, pitch: 18 },
   heldKeys: Object.create(null),
   rafId: 0,
   lastFrameTs: 0,

   // Async race guard, startup queue & log entries
   loadGen: 0,
   helpGen: 0,
   pendingLoad: null,
   userInitiatedLoad: false,
   logs: [],
   logOpen: false,
};

// ===========================================================================
// 3. Collapsible Log Pane & UI Status Helpers
// ===========================================================================
function appendLog(level, msg) {
   const now = new Date();
   const ts = now.toTimeString().slice(0, 8) + '.' + String(now.getMilliseconds()).padStart(3, '0');
   const entry = { ts, level, msg: String(msg) };
   state.logs.push(entry);
   if (state.logs.length > 1000) state.logs.shift();

   const panel = $('log-panel');
   if (panel) {
      const div = document.createElement('div');
      div.className = 'log-entry' + (level === 'warn' ? ' warn' : level === 'err' ? ' err' : level === 'ok' ? ' ok' : '');
      const span = document.createElement('span');
      span.className = 'ts';
      span.textContent = '[' + ts + ']';
      div.append(span, document.createTextNode(entry.msg));
      panel.appendChild(div);
      if (panel.childElementCount > 1000) panel.removeChild(panel.firstChild);
      panel.scrollTop = panel.scrollHeight;
   }
   const cnt = $('log-count');
   if (cnt) cnt.textContent = '(' + state.logs.length + ')';

   if (level === 'err') console.error('[texture_test]', msg);
   else if (level === 'warn') console.warn('[texture_test]', msg);
   else console.log('[texture_test]', msg);
}

function setLogOpen(open) {
   state.logOpen = !!open;
   $('log-wrap').hidden = !state.logOpen;
   $('log-resizer').hidden = !state.logOpen;
   $('btn-toggle-log').classList.toggle('active', state.logOpen);
   if (state.logOpen) {
      const panel = $('log-panel');
      panel.scrollTop = panel.scrollHeight;
   }
   if (state.viewMode === '2d' && state.fitMode) applyFitZoom();
   else if (state.viewMode === '3d') renderCurrent();
}

const MAX_GL_ERROR_LOGS_PER_KEY = 10;

function reportGlError(msg) {
   if (!msg) return;
   const prev = state.glErrCounts.get(msg) || 0;
   const next = prev + 1;
   state.glErrCounts.set(msg, next);
   if (next <= MAX_GL_ERROR_LOGS_PER_KEY) {
      setErrorLine(msg);
      appendLog('err', msg);
   } else if (next === MAX_GL_ERROR_LOGS_PER_KEY + 1) {
      appendLog('warn', msg + ' — further identical WebGL2 errors suppressed after ' + MAX_GL_ERROR_LOGS_PER_KEY + ' occurrences.');
   }
}

function setBanner(msg, isError) {
   const el = $('banner');
   if (!msg) { el.hidden = true; el.textContent = ''; el.className = 'banner'; return; }
   el.hidden = false;
   el.className = 'banner' + (isError ? ' error' : '');
   el.textContent = msg;
}

function setWarnLine(msg) {
   $('warn-line').textContent = msg || '';
}

function setErrorLine(msg) {
   $('error-line').textContent = msg || '';
}

function setStageOverlay(msg) {
   const el = $('overlay');
   el.textContent = msg || '';
   el.hidden = !msg;
}

function formatBytes(n) {
   if (!Number.isFinite(n) || n < 0) return '-';
   if (n < 1024) return n + ' B';
   if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KB';
   return (n / (1024 * 1024)).toFixed(2) + ' MB';
}

function formatExposureLabel(ev) {
   // Exact basisu_image EV label formatter: e.g. "1x (0 EV)", "1/64x (-6 EV)", "4x (+2 EV)"
   const n = Math.pow(2, Math.abs(ev));
   const t = String(Number(n.toFixed(n < 100 ? 2 : 0)));
   return (ev < 0 ? '1/' + t : t) + 'x (' + (ev > 0 ? '+' : '') + ev + ' EV)';
}

function isPow2(v) {
   return v > 0 && (v & (v - 1)) === 0;
}

function alignUp(v, a) {
   return Math.ceil(v / a) * a;
}

function copyTextToClipboard(text, btnEl, what) {
   if (!text) return;
   const flash = () => {
      appendLog('info', 'Copied ' + what + ' to clipboard.');
      if (btnEl) {
         const orig = btnEl.dataset.origLabel || btnEl.textContent;
         btnEl.dataset.origLabel = orig;
         btnEl.textContent = 'Copied!';
         clearTimeout(btnEl._copyTimer);
         btnEl._copyTimer = setTimeout(() => { btnEl.textContent = orig; }, 1200);
      }
   };
   const fallback = () => {
      try {
         const ta = document.createElement('textarea');
         ta.value = text;
         ta.setAttribute('readonly', '');
         ta.style.position = 'fixed';
         ta.style.top = '-9999px';
         ta.style.opacity = '0';
         document.body.appendChild(ta);
         ta.select();
         const ok = document.execCommand('copy');
         ta.remove();
         if (ok) flash();
         else appendLog('warn', 'Clipboard copy unavailable on this origin.');
      } catch (e) {
         appendLog('warn', 'Clipboard copy failed: ' + (e.message || e));
      }
   };
   if (navigator.clipboard && typeof navigator.clipboard.writeText === 'function') {
      navigator.clipboard.writeText(text).then(flash).catch(fallback);
   } else {
      fallback();
   }
}

function hexToRgb01(hex) {
   const h = hex.replace('#', '');
   if (h.length !== 6) return [0.15, 0.17, 0.2];
   return [
      parseInt(h.slice(0, 2), 16) / 255,
      parseInt(h.slice(2, 4), 16) / 255,
      parseInt(h.slice(4, 6), 16) / 255,
   ];
}

// ===========================================================================
// 4. Automatic WASM Module Selection & Thread Pool Lifecycle
// ===========================================================================
function chooseWasmCandidates(feats, opts) {
   const allowThreads = !opts.nothreads && feats.threads && feats.coi;
   const allowSimd    = !opts.nosimd && feats.simd;
   const allowWasm64  = !opts.nowasm64 && feats.memory64;
   const list = [];

   if (allowThreads) {
      if (allowWasm64 && allowSimd) list.push({ file: 'basis_transcoder_threads_wasm64_simd.js', threaded: true, wasm64: true, simd: true });
      if (allowWasm64)              list.push({ file: 'basis_transcoder_threads_wasm64.js',      threaded: true, wasm64: true, simd: false });
      if (allowSimd)                list.push({ file: 'basis_transcoder_threads_simd.js',        threaded: true, wasm64: false, simd: true });
      list.push(                              { file: 'basis_transcoder_threads.js',             threaded: true, wasm64: false, simd: false });
   }
   if (allowSimd) list.push({ file: 'basis_transcoder_simd.js', threaded: false, wasm64: false, simd: true });
   list.push(               { file: 'basis_transcoder.js',      threaded: false, wasm64: false, simd: false });
   return list;
}

function loadScriptOnce(url) {
   return new Promise((resolve, reject) => {
      const s = document.createElement('script');
      s.src = url;
      s.async = true;
      s.onload = () => resolve();
      s.onerror = () => {
         s.remove();
         reject(new Error('Failed to load script ' + url));
      };
      document.head.appendChild(s);
   });
}

async function initWasmTranscoder() {
   const feats = await detectWasmFeatures();
   state.wasmFeatures = feats;
   appendLog('info', 'WASM feature detect: threads=' + feats.threads +
      ', simd=' + feats.simd + ', memory64=' + feats.memory64 + ', crossOriginIsolated=' + feats.coi);

   const candidates = chooseWasmCandidates(feats, {
      nothreads: OPT_NO_THREADS,
      nosimd: OPT_NO_SIMD,
      nowasm64: OPT_NO_WASM64,
   });

   // 60-second slow-load safeguard (matching basisu_image); never clobber an active error banner (e.g., ?nowebgl).
   let slowBannerShown = false;
   const slowTimer = setTimeout(() => {
      const b = $('banner');
      if (!b.hidden && b.classList.contains('error')) return;
      slowBannerShown = true;
      b.hidden = false;
      b.className = 'banner';
      b.textContent = '';
      b.append('WASM module is taking a long time to start. Try ');
      const a = document.createElement('a');
      a.href = urlWithOptions(['nothreads']);
      a.textContent = '?nothreads';
      b.append(a, ' if pthread workers are blocked in this browser.');
   }, 60000);

   const attempts = [];
   if (OPT_DEBUG_MOD) {
      for (const c of candidates) attempts.push({ dir: '../transcoder/build_debug/', cand: c, isDebug: true });
   }
   for (const c of candidates) attempts.push({ dir: '../transcoder/build/', cand: c, isDebug: false });

   let lastErr = null;
   let debugFallbackLogged = false;
   let skipThreadedInDir = null;
   for (const { dir, cand, isDebug } of attempts) {
      if (skipThreadedInDir === dir && cand.threaded) continue;
      if (OPT_DEBUG_MOD && !isDebug && !debugFallbackLogged) {
         debugFallbackLogged = true;
         appendLog('warn', 'Debug WASM modules (../transcoder/build_debug/) were unavailable; falling back to release modules in ' + dir);
      }
      const scriptUrl = dir + cand.file;
      try {
         // Reset global factory before loading next candidate
         window.BASIS = undefined;
         appendLog('info', 'Loading transcoder module: ' + scriptUrl);
         await loadScriptOnce(scriptUrl);
         if (typeof window.BASIS !== 'function') {
            throw new Error('BASIS factory not exported by ' + cand.file);
         }
         // Declare `mod` before awaiting BASIS() so synchronous onAbort never hits a TDZ ReferenceError.
         // Emscripten's loadWasmModuleToWorker() never rejects BASIS() if a pthread worker fetch fails
         // ("worker sent an error!"), so guard startup with a mutually exclusive winner state + two-stage timer (60s outer / 15s post-fetch).
         let mod = null;
         let winner = null; // null | 'factory' | 'guard'
         let workerStartupFailed = false;
         let startupTimer = null;
         let rejectStartup = null;
         let modCfg = null;
         const startupGuard = new Promise((_, reject) => { rejectStartup = reject; });
         const terminateSpawnedWorkers = (m) => {
            const tgt = m || modCfg;
            try { if (tgt && typeof tgt.setGlobalJobPoolThreads === 'function') tgt.setGlobalJobPoolThreads(0); } catch (_) {}
            try { if (tgt && tgt.PThread && typeof tgt.PThread.terminateAllThreads === 'function') tgt.PThread.terminateAllThreads(); } catch (_) {}
         };
         const armStartupTimer = (ms, label) => {
            if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; }
            if (winner !== null) return;
            startupTimer = setTimeout(() => {
               failStartup(new Error('WASM ' + label + ' timed out after ' + ms + ' ms (' + cand.file + ')'), true);
            }, ms);
         };
         const failStartup = (err, isWorkerFailure = false) => {
            if (winner !== null) return;
            winner = 'guard';
            if (isWorkerFailure) workerStartupFailed = true;
            if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; }
            terminateSpawnedWorkers();
            rejectStartup(err);
         };
         if (cand.threaded) armStartupTimer(60000, 'threaded download/startup');
         modCfg = {
            preRun: cand.threaded ? [() => { if (winner === null) armStartupTimer(15000, 'pthread worker startup'); }] : [],
            printErr: (text) => {
               if (text !== undefined) console.error(text);
               if (winner === null && cand.threaded && typeof text === 'string' && text.indexOf('worker sent an error!') !== -1) {
                  failStartup(new Error('WASM pthread worker failed during startup: ' + text), true);
               }
            },
            onAbort: (why) => {
               const msg = 'WASM aborted: ' + why;
               appendLog('err', msg);
               if (winner === null) {
                  failStartup(new Error(msg), false);
               }
               if (winner !== 'guard' && (!state.Module || state.Module === mod)) setErrorLine(msg);
            },
         };
         const factoryPromise = Promise.resolve().then(() => window.BASIS(modCfg)).then((resolvedMod) => {
            if (winner === null) {
               winner = 'factory';
               if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; }
               return resolvedMod;
            }
            terminateSpawnedWorkers(resolvedMod);
            return null;
         }, (err) => {
            terminateSpawnedWorkers();
            throw err;
         });
         factoryPromise.catch(() => {});
         try {
            mod = await Promise.race([factoryPromise, startupGuard]);
         } catch (raceErr) {
            if (workerStartupFailed) skipThreadedInDir = dir;
            throw raceErr;
         } finally {
            if (startupTimer !== null) { clearTimeout(startupTimer); startupTimer = null; }
         }

         const isThreaded = cand.threaded && typeof mod.initializeBasisMT === 'function';
         const poolMax = (typeof mod.BASISU_WASM_PTHREAD_POOL_SIZE === 'number') ? mod.BASISU_WASM_PTHREAD_POOL_SIZE : 0;
         const hc = Math.max(1, navigator.hardwareConcurrency || 4);
         let workerCount = 0;
         let useThreads = false;
         if (isThreaded && poolMax > 0) {
            workerCount = Math.min(poolMax, Math.max(1, hc - 1), 7);
            useThreads = true;
            mod.initializeBasisMT(workerCount);
         } else {
            mod.initializeBasis();
         }

         clearTimeout(slowTimer);
         if (slowBannerShown && !$('banner').classList.contains('error')) setBanner('');
         setErrorLine('');

         // Commit state.Module ONLY after initializeBasis*() has succeeded.
         state.Module = mod;
         state.moduleFile = cand.file;
         state.moduleIsDebug = isDebug;
         state.threadedModule = isThreaded;
         state.poolMax = poolMax;
         state.workerCount = workerCount;
         state.useThreads = useThreads;

         const reasons = [];
         if (isDebug) reasons.push('debug');
         else if (OPT_DEBUG_MOD) reasons.push('release fallback');
         if (OPT_NO_THREADS) reasons.push('?nothreads');
         else if (!feats.coi) reasons.push('non-COI page');
         else if (!feats.threads) reasons.push('no threads');
         if (OPT_NO_SIMD) reasons.push('?nosimd');
         if (OPT_NO_WASM64) reasons.push('?nowasm64');
         state.moduleWhy = reasons.length ? reasons.join(', ') : 'auto-selected';

         const buildInfo = (typeof mod.getBuildInfo === 'function') ? mod.getBuildInfo() : 'basis_universal transcoder';
         $('build-info').textContent = buildInfo;
         appendLog('ok', 'Initialized ' + cand.file + ' (' + state.moduleWhy + ') — ' + buildInfo);

         updateRuntimeBadges(cand);
         configureThreadControls();
         buildTargetCatalog();
         return true;
      } catch (e) {
         lastErr = e;
         appendLog('warn', 'Candidate ' + cand.file + ' failed (' + (e.message || e) + '), trying fallback...');
      }
   }
   clearTimeout(slowTimer);
   throw lastErr || new Error('No Basis Universal WASM transcoder module could be loaded.');
}

/**
 * Safari/WebKit bug 328618: terminate pthreads cleanly on pagehide so reloads never leak workers,
 * and lazily re-spawn them before transcoding if the page returns from bfcache.
 */
function ensureJobPoolActive() {
   const mod = state.Module;
   if (!mod || !state.threadedModule || typeof mod.setGlobalJobPoolThreads !== 'function') return;
   const desired = state.useThreads ? state.workerCount : 0;
   const current = (typeof mod.getGlobalJobPoolThreads === 'function') ? mod.getGlobalJobPoolThreads() : desired;
   if (current !== desired) {
      const ok = mod.setGlobalJobPoolThreads(desired);
      if (ok !== false) appendLog('info', 'Job pool workers set to ' + desired);
      else appendLog('warn', 'setGlobalJobPoolThreads(' + desired + ') was refused by WASM runtime');
   }
}

window.addEventListener('pagehide', () => {
   const mod = state.Module;
   if (mod && state.threadedModule && typeof mod.setGlobalJobPoolThreads === 'function') {
      try { mod.setGlobalJobPoolThreads(0); } catch (_) {}
   }
});
window.addEventListener('pageshow', (e) => {
   if (e.persisted) {
      ensureJobPoolActive();
      updateThreadBadge();
   }
});

function updateRuntimeBadges(cand) {
   const modEl = $('badge-module');
   modEl.textContent = state.moduleFile + (state.moduleIsDebug ? ' (DEBUG)' : '');
   modEl.className = 'badge' + (state.moduleIsDebug ? ' warn' : '');

   const simdKind = (state.Module && typeof state.Module.transcoderSIMDKind === 'function')
      ? state.Module.transcoderSIMDKind() : (cand.simd ? 'SIMD' : 'scalar');
   $('badge-features').textContent =
      (cand.wasm64 ? 'WASM64' : 'WASM32') + ' · ' +
      (cand.simd ? ('SIMD (' + simdKind + ')') : 'Scalar') + ' · ' +
      (state.threadedModule ? 'Threads' : 'ST');

   updateThreadBadge();
}

function updateThreadBadge() {
   const el = $('badge-threads');
   if (state.threadedModule && state.useThreads && state.workerCount > 0) {
      el.textContent = 'Threads: ' + (state.workerCount + 1) + ' (' + state.workerCount + 'w + main)';
      el.className = 'badge ok';
      el.title = 'Multithreaded job pool enabled (cDecodeFlagsAllowJobPool)';
   } else if (state.threadedModule) {
      el.textContent = 'Threads: 1 (paused)';
      el.className = 'badge muted';
      el.title = 'Threaded WASM loaded, job pool disabled by checkbox';
   } else {
      el.textContent = state.wasmFeatures && !state.wasmFeatures.coi
         ? 'Threads: 1 (no COOP/COEP)'
         : 'Threads: 1 (ST)';
      el.className = 'badge muted';
      el.title = 'Serve with Cross-Origin-Opener-Policy: same-origin and Cross-Origin-Embedder-Policy: require-corp for WASM pthreads';
   }
}

function configureThreadControls() {
   const chk = $('chk-threads');
   const rng = $('rng-threads');
   const lbl = $('lbl-threads');
   const lblC = $('lbl-thread-count');
   const hint = $('threads-hint');
   const val = $('threads-value');

   if (state.threadedModule && state.poolMax > 0) {
      const hc = Math.max(2, navigator.hardwareConcurrency || 4);
      const maxW = Math.min(state.poolMax, Math.max(1, hc - 1));
      rng.min = '1';
      rng.max = String(maxW);
      rng.value = String(Math.min(state.workerCount, maxW));
      state.workerCount = parseInt(rng.value, 10);
      chk.disabled = false;
      chk.checked = state.useThreads;
      rng.disabled = !state.useThreads;
      lbl.classList.remove('ctl-off');
      lblC.classList.toggle('ctl-off', !state.useThreads);
      val.textContent = state.workerCount + 'w (' + (state.workerCount + 1) + ' total)';
      hint.textContent = 'Job pool active via COOP/COEP SharedArrayBuffer.';
   } else {
      chk.checked = false;
      chk.disabled = true;
      rng.disabled = true;
      lbl.classList.add('ctl-off');
      lblC.classList.add('ctl-off');
      val.textContent = '1 (ST)';
      hint.textContent = (state.wasmFeatures && !state.wasmFeatures.coi)
         ? 'Single-threaded: enable COOP/COEP headers (e.g. webserver_cross_origin.py) for WASM pthreads.'
         : 'Single-threaded WASM module loaded.';
   }
}

// ===========================================================================
// 5. Target Texture Format Catalog & GPU Capability Matrix
// ===========================================================================
function buildTargetCatalog() {
   const M = state.Module;
   const TF = M.transcoder_texture_format;
   const val = (name) => (TF && TF[name] !== undefined) ? TF[name].value : -1;
   const c = state.caps || {};

   const list = [];
   const push = (entry) => { if (entry.tf >= 0) list.push(entry); };

   // --- LDR Compressed Formats ---
   for (const [bw, bh] of ASTC_FOOTPRINTS) {
      const is4x4 = (bw === 4 && bh === 4);
      const enumName = is4x4 ? 'cTFASTC_4x4_RGBA' : ('cTFASTC_LDR_' + bw + 'x' + bh + '_RGBA');
      push({
         id: 'astc' + bw + 'x' + bh,
         label: 'ASTC LDR ' + bw + '×' + bh,
         short: 'ASTC ' + bw + '×' + bh,
         tf: val(enumName),
         hdr: false,
         compressed: true,
         family: 'astc',
         glInternalFormat: GL_FMT['ASTC_' + bw + 'x' + bh],
         blockW: bw, blockH: bh,
         gpuSupported: !!c.astcLdr,
         needsDiv4Mip0: false, // ASTC natively handles arbitrary non-multiple dimensions
         needsSquarePoT: false,
      });
   }

   push({ id: 'bc7', label: 'BC7 RGBA (BPTC)', short: 'BC7', tf: val('cTFBC7_RGBA'), hdr: false, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC7, blockW: 4, blockH: 4, gpuSupported: !!c.bc7, needsDiv4Mip0: true });
   push({ id: 'bc3', label: 'BC3 RGBA (DXT5)', short: 'BC3', tf: val('cTFBC3_RGBA'), hdr: false, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC3, blockW: 4, blockH: 4, gpuSupported: !!c.s3tc, needsDiv4Mip0: true });
   push({ id: 'bc1', label: 'BC1 RGB (DXT1)', short: 'BC1', tf: val('cTFBC1_RGB'), hdr: false, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC1, blockW: 4, blockH: 4, gpuSupported: !!c.s3tc, needsDiv4Mip0: true, opaqueOnly: true });
   push({ id: 'bc4', label: 'BC4 R (RGTC1)', short: 'BC4', tf: val('cTFBC4_R'), hdr: false, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC4, blockW: 4, blockH: 4, gpuSupported: !!c.rgtc, needsDiv4Mip0: true });
   push({ id: 'bc5', label: 'BC5 RG (RGTC2)', short: 'BC5', tf: val('cTFBC5_RG'), hdr: false, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC5, blockW: 4, blockH: 4, gpuSupported: !!c.rgtc, needsDiv4Mip0: true });

   push({ id: 'etc2_rgba', label: 'ETC2 RGBA (EAC)', short: 'ETC2 RGBA', tf: val('cTFETC2_RGBA'), hdr: false, compressed: true, family: 'etc', glInternalFormat: GL_FMT.ETC2_RGBA, blockW: 4, blockH: 4, gpuSupported: !!c.etc2, needsDiv4Mip0: false, retrySingleOnErr: true });
   push({ id: 'etc2_rgb',  label: 'ETC2 RGB', short: 'ETC2 RGB', tf: val('cTFETC2_RGB'), hdr: false, compressed: true, family: 'etc', glInternalFormat: GL_FMT.ETC2_RGB, blockW: 4, blockH: 4, gpuSupported: !!c.etc2, needsDiv4Mip0: false, retrySingleOnErr: true, opaqueOnly: true });
   push({ id: 'eac_r11',   label: 'EAC R11 (1ch)', short: 'EAC R11', tf: val('cTFETC2_EAC_R11'), hdr: false, compressed: true, family: 'etc', glInternalFormat: GL_FMT.EAC_R11, blockW: 4, blockH: 4, gpuSupported: !!c.etc2, needsDiv4Mip0: false, retrySingleOnErr: true });
   push({ id: 'eac_rg11',  label: 'EAC RG11 (2ch)', short: 'EAC RG11', tf: val('cTFETC2_EAC_RG11'), hdr: false, compressed: true, family: 'etc', glInternalFormat: GL_FMT.EAC_RG11, blockW: 4, blockH: 4, gpuSupported: !!c.etc2, needsDiv4Mip0: false, retrySingleOnErr: true });
   push({
      id: 'etc1', label: c.etc1 ? 'ETC1 RGB' : 'ETC1 RGB (via ETC2)', short: 'ETC1',
      tf: val('cTFETC1_RGB'), hdr: false, compressed: true, family: 'etc',
      glInternalFormat: c.etc1 ? GL_FMT.ETC1_RGB : GL_FMT.ETC2_RGB,
      blockW: 4, blockH: 4, gpuSupported: !!(c.etc1 || c.etc2), needsDiv4Mip0: false, retrySingleOnErr: true, opaqueOnly: true,
   });

   push({ id: 'pvrtc1_rgba', label: 'PVRTC1 4bpp RGBA', short: 'PVRTC1 RGBA', tf: val('cTFPVRTC1_4_RGBA'), hdr: false, compressed: true, family: 'pvrtc', glInternalFormat: GL_FMT.PVRTC1_RGBA, blockW: 4, blockH: 4, gpuSupported: !!c.pvrtc, needsSquarePoT: true });
   push({ id: 'pvrtc1_rgb',  label: 'PVRTC1 4bpp RGB',  short: 'PVRTC1 RGB',  tf: val('cTFPVRTC1_4_RGB'),  hdr: false, compressed: true, family: 'pvrtc', glInternalFormat: GL_FMT.PVRTC1_RGB,  blockW: 4, blockH: 4, gpuSupported: !!c.pvrtc, needsSquarePoT: true, opaqueOnly: true });

   // --- LDR Uncompressed Fallbacks ---
   push({ id: 'rgba32',   label: 'RGBA32 (Uncompressed)', short: 'RGBA32', tf: val('cTFRGBA32'),   hdr: false, compressed: false, family: 'uncompressed', uncompressedKind: 'rgba8',    blockW: 1, blockH: 1, gpuSupported: true });
   push({ id: 'rgb565',   label: 'RGB565 (16-bit)',       short: 'RGB565', tf: val('cTFRGB565'),   hdr: false, compressed: false, family: 'uncompressed', uncompressedKind: 'rgb565',   blockW: 1, blockH: 1, gpuSupported: true });
   push({ id: 'bgr565',   label: 'BGR565 (16-bit)',       short: 'BGR565', tf: val('cTFBGR565'),   hdr: false, compressed: false, family: 'uncompressed', uncompressedKind: 'bgr565',   blockW: 1, blockH: 1, gpuSupported: true, swapRB: true });
   push({ id: 'rgba4444', label: 'RGBA4444 (16-bit)',     short: 'RGBA4444', tf: val('cTFRGBA4444'), hdr: false, compressed: false, family: 'uncompressed', uncompressedKind: 'rgba4444', blockW: 1, blockH: 1, gpuSupported: true });

   // --- HDR Compressed Formats ---
   push({ id: 'bc6h', label: 'BC6H RGB HDR (BPTC)', short: 'BC6H', tf: val('cTFBC6H'), hdr: true, compressed: true, family: 'bc', glInternalFormat: GL_FMT.BC6H, blockW: 4, blockH: 4, gpuSupported: !!c.bc6h, needsDiv4Mip0: true });
   for (const [bw, bh] of ASTC_FOOTPRINTS) {
      const enumName = 'cTFASTC_HDR_' + bw + 'x' + bh + '_RGBA';
      push({
         id: 'astc_hdr_' + bw + 'x' + bh,
         label: 'ASTC HDR ' + bw + '×' + bh,
         short: 'ASTC HDR ' + bw + '×' + bh,
         tf: val(enumName),
         hdr: true,
         compressed: true,
         family: 'astc',
         glInternalFormat: GL_FMT['ASTC_' + bw + 'x' + bh],
         blockW: bw, blockH: bh,
         gpuSupported: !!c.astcHdr,
         needsDiv4Mip0: false,
      });
   }

   // --- HDR Uncompressed Fallbacks (WebGL2 core) ---
   push({ id: 'rgba16f', label: 'RGBA16F Half-Float (Uncompressed)', short: 'RGBA16F', tf: val('cTFRGBA_HALF'), hdr: true, compressed: false, family: 'uncompressed', uncompressedKind: 'rgba16f', blockW: 1, blockH: 1, gpuSupported: !!c.halfFloat });
   push({ id: 'rgb16f',  label: 'RGB16F Half-Float (Uncompressed)',  short: 'RGB16F',  tf: val('cTFRGB_HALF'),  hdr: true, compressed: false, family: 'uncompressed', uncompressedKind: 'rgb16f',  blockW: 1, blockH: 1, gpuSupported: !!c.halfFloat });
   push({ id: 'rgb9e5',  label: 'RGB9_E5 Shared Exponent',           short: 'RGB9E5',  tf: val('cTFRGB_9E5'),   hdr: true, compressed: false, family: 'uncompressed', uncompressedKind: 'rgb9e5',  blockW: 1, blockH: 1, gpuSupported: !!c.rgb9e5 });

   state.targets = list;
}

// ===========================================================================
// 6. Magic-Byte Container Detection & Unified TextureHandle Adapter
//    Directly wraps Module.KTX2File, Module.BasisFile, and Module.DDSFile.
// ===========================================================================
function detectContainerByMagic(u8) {
   if (u8.byteLength >= 12 &&
       u8[0] === 0xAB && u8[1] === 0x4B && u8[2] === 0x54 && u8[3] === 0x58 &&
       u8[4] === 0x20 && u8[5] === 0x32 && u8[6] === 0x30 && u8[7] === 0xBB &&
       u8[8] === 0x0D && u8[9] === 0x0A && u8[10] === 0x1A && u8[11] === 0x0A) {
      return 'ktx2';
   }
   if (u8.byteLength >= 4 &&
       u8[0] === 0x44 && u8[1] === 0x44 && u8[2] === 0x53 && u8[3] === 0x20) {
      return 'dds'; // "DDS "
   }
   if (u8.byteLength >= 2 && u8[0] === 0x73 && u8[1] === 0x42) {
      return 'basis'; // "sB"
   }
   return null;
}

function reverseEnumName(enumObj, value) {
   if (!enumObj) return String(value);
   for (const k of Object.keys(enumObj)) {
      if (enumObj[k] && enumObj[k].value === value) return k;
   }
   return String(value);
}

function formatBasisTexName(M, btf) {
   const name = reverseEnumName(M.basis_tex_format, btf);
   return name.startsWith('c') ? name.slice(1) : name;
}

function formatDdsName(M, ddsFmtVal) {
   // Note: DDSFile.getDDSFormatString() is encoder-only (#if BASISU_SUPPORT_ENCODING).
   // In transcoder-only builds, format cleanly via Module.dds_format.
   const name = reverseEnumName(M.dds_format, ddsFmtVal);
   return name.startsWith('c') ? name.slice(1) : name;
}

function openTextureBuffer(u8, displayName) {
   const M = state.Module;
   const kind = detectContainerByMagic(u8);
   if (!kind) {
      const hex = Array.from(u8.subarray(0, Math.min(8, u8.length)))
         .map((b) => b.toString(16).padStart(2, '0')).join(' ');
      throw new Error('Unrecognized file magic bytes [' + hex + '] in "' + displayName + '" (expected .KTX2, .basis, or .DDS).');
   }

   if (kind === 'ktx2')  return openKTX2Handle(M, u8, displayName);
   if (kind === 'basis') return openBasisHandle(M, u8, displayName);
   return openDDSHandle(M, u8, displayName);
}

function openKTX2Handle(M, u8, displayName) {
   const f = new M.KTX2File(u8);
   try {
      if (!f.isValid()) throw new Error('Invalid .KTX2 file: ' + displayName);
      if (!f.startTranscoding()) throw new Error('KTX2File.startTranscoding() failed: ' + displayName);

      const width = f.getWidth();
      const height = f.getHeight();
      const levels = Math.max(1, f.getLevels());
      const rawLayers = f.getLayers();
      const layers = Math.max(1, rawLayers);
      const faces = Math.max(1, f.getFaces());
      const isHDR = !!f.isHDR();
      const isSRGB = !isHDR && !!f.isSRGB();
      const hasAlpha = !!f.getHasAlpha();
      const btf = f.getBasisTexFormat();
      const blockW = Math.max(1, f.getBlockWidth() || 4);
      const blockH = Math.max(1, f.getBlockHeight() || 4);
      const deblockId = (typeof f.getDeblockingFilterIndex === 'function') ? f.getDeblockingFilterIndex() : 0;
      const nitMult = (typeof f.getLDRHDRUpconversionNitMultiplier === 'function') ? f.getLDRHDRUpconversionNitMultiplier() : 0;
      const isVideo = (typeof f.isVideo === 'function') ? !!f.isVideo() : false;
      const isETC1S = (typeof f.isETC1S === 'function') ? !!f.isETC1S() : false;
      const isXUASTC = (typeof f.isXUASTC_LDR === 'function') ? !!f.isXUASTC_LDR() : false;
      const isASTCLDR = (typeof f.isASTC_LDR === 'function') ? !!f.isASTC_LDR() : false;
      const isXUBC7 = (typeof f.isXUBC7 === 'function') ? !!f.isXUBC7() : false;
      const isBC = (typeof f.isBC === 'function') ? !!f.isBC() : false;

      // Compute exact total texels across all mips x layers x faces for effective overall bitrate (bpp).
      let totalTexels = 0;
      const levelInfos = [];
      for (let lvl = 0; lvl < levels; lvl++) {
         const info = f.getImageLevelInfo(lvl, 0, 0);
         const ow = info ? info.origWidth : Math.max(1, width >> lvl);
         const oh = info ? info.origHeight : Math.max(1, height >> lvl);
         totalTexels += ow * oh * layers * faces;
         levelInfos.push({ level: lvl, origWidth: ow, origHeight: oh });
      }

      // Build detailed metadata dump (KTX2 Studio style).
      const dumpLines = [
         'Container: KTX2 (' + u8.byteLength.toLocaleString() + ' bytes)',
         'Codec: ' + formatBasisTexName(M, btf) + ' (vkFormat=' + f.getVkFormat() + ')',
         'Dimensions: ' + width + 'x' + height + '  Block: ' + blockW + 'x' + blockH,
         'Levels: ' + levels + '  Layers: ' + rawLayers + ' (effective ' + layers + ')  Faces: ' + faces,
         'Flags: HDR=' + isHDR + '  sRGB=' + isSRGB + '  Alpha=' + hasAlpha + '  Video=' + isVideo + '  DeblockID=' + deblockId,
         'DFD: colorModel=' + f.getDFDColorModel() + ' primaries=' + f.getDFDColorPrimaries() +
            ' transfer=' + f.getDFDTransferFunc() + ' samples=' + f.getDFDTotalSamples() +
            ' ch0=' + f.getDFDChannelID0() + ' ch1=' + f.getDFDChannelID1(),
      ];
      if (nitMult > 0) dumpLines.push('LDR->HDR Upconversion Nit Multiplier: ' + nitMult + ' (auto display scale 1/' + nitMult + ')');
      if (typeof f.getTotalKeys === 'function') {
         const nk = f.getTotalKeys();
         if (nk > 0) {
            dumpLines.push('Key/Value Data (' + nk + '):');
            for (let i = 0; i < Math.min(nk, 24); i++) {
               const k = f.getKey(i);
               const sz = f.getKeyValueSize(k);
               dumpLines.push('  ' + k + ' (' + sz + ' B)');
            }
         }
      }
      dumpLines.push('Mip levels:');
      for (const li of levelInfos) {
         let stripeNote = '';
         if (typeof f.getImageLevelNumStripes === 'function') {
            try {
               const si = f.getImageLevelNumStripes(li.level, 0, 0);
               if (si && !si.stripesValid) stripeNote = ' (stripes: invalid)';
               else if (si && si.numStripes > 1) stripeNote = ' (' + si.numStripes + ' stripes)';
               if (si && si.stripesValid && si.primingApplies) {
                  stripeNote += si.primedModels ? ' [primed]' : ' [unprimed]';
               }
            } catch (_) {}
         }
         dumpLines.push('  [' + li.level + '] ' + li.origWidth + 'x' + li.origHeight + stripeNote);
      }

      return {
         container: 'ktx2',
         containerLabel: '.KTX2',
         raw: f,
         width, height, levels, layers, faces,
         isCubemap: faces === 6,
         isArray: layers > 1,
         isHDR, isSRGB, hasAlpha,
         basisTexFormat: btf,
         codecName: formatBasisTexName(M, btf),
         blockW, blockH, deblockId,
         ldrHdrScale: (isHDR && nitMult > 0) ? (1.0 / nitMult) : 1.0,
         nitMult,
         isVideo, isETC1S, isXUASTC, isASTCLDR, isXUBC7, isBC,
         ddsSourceKind: -1,
         totalTexels,
         fileBytes: u8.byteLength,
         metadataDump: dumpLines.join('\n'),

         getNumLevels(layer, face) { return levels; },
         getLevelDims(lvl, layer, face) {
            const info = f.getImageLevelInfo(lvl, layer, face);
            return info
               ? { origW: info.origWidth, origH: info.origHeight, iframe: !!info.iframeFlag }
               : { origW: Math.max(1, width >> lvl), origH: Math.max(1, height >> lvl), iframe: true };
         },
         isFormatSupported(tf) {
            return (typeof f.isTranscodeFormatSupported === 'function')
               ? !!f.isTranscodeFormatSupported(tf)
               : !!M.isFormatSupported(tf, btf);
         },
         willDeblock(tf, flags) {
            return (typeof f.willDeblock === 'function') ? !!f.willDeblock(tf, flags) : false;
         },
         getTranscodedSize(lvl, layer, face, tf) {
            return f.getImageTranscodedSizeInBytes(lvl, layer, face, tf);
         },
         transcode(dst, lvl, layer, face, tf, flags, ch0, ch1) {
            return !!f.transcodeImageWithFlags(dst, lvl, layer, face, tf, flags, ch0, ch1);
         },
         close() {
            try { f.close(); } catch (_) {}
            try { f.delete(); } catch (_) {}
         },
      };
   } catch (e) {
      try { f.close(); } catch (_) {}
      try { f.delete(); } catch (_) {}
      throw e;
   }
}

function openBasisHandle(M, u8, displayName) {
   const f = new M.BasisFile(u8);
   try {
      if ((typeof f.isValid === 'function' && !f.isValid()) || !f.startTranscoding()) {
         throw new Error('Invalid .basis file or startTranscoding() failed: ' + displayName);
      }

      const numImages = Math.max(1, f.getNumImages());
      let desc = null;
      if (typeof f.getFileDesc === 'function') {
         try { desc = f.getFileDesc(); } catch (_) {}
      }
      let texType = 0;
      if (typeof f.getTextureType === 'function') {
         const tt = f.getTextureType();
         texType = (typeof tt === 'object' && tt !== null) ? tt.value : tt;
      } else if (desc && desc.texType !== undefined) {
         texType = (typeof desc.texType === 'object' && desc.texType !== null) ? desc.texType.value : desc.texType;
      }
      const isHDR    = !!f.isHDR();
      const isSRGB   = !isHDR && (typeof f.isSRGB === 'function' ? !!f.isSRGB() : !!(desc && desc.srgb));
      const isCubemap = (texType === 2 && (numImages % 6) === 0);
      const faces  = isCubemap ? 6 : 1;
      const layers = isCubemap ? (numImages / 6) : numImages;
      const hasAlpha = !!f.getHasAlpha();
      const btf = f.getBasisTexFormat();
      const blockW = Math.max(1, f.getBlockWidth() || 4);
      const blockH = Math.max(1, f.getBlockHeight() || 4);
      const deblockId = (typeof f.getDeblockingFilterIndex === 'function') ? f.getDeblockingFilterIndex() : 0;
      const nitMult = (typeof f.getLDRHDRUpconversionNitMultiplier === 'function')
         ? f.getLDRHDRUpconversionNitMultiplier() : 0;
      const ldrHdrScale = (isHDR && nitMult > 0) ? (1.0 / nitMult) : 1.0;
      const width = f.getImageWidth(0, 0);
      const height = f.getImageHeight(0, 0);
      const levels = Math.max(1, f.getNumLevels(0));
      const isETC1S = !!f.isETC1S();
      const isXUASTC = !!f.isXUASTC_LDR();
      const isASTCLDR = !!f.isASTC_LDR();
      const isXUBC7 = !!f.isXUBC7();
      const isVideo = (typeof f.isVideo === 'function')
         ? !!f.isVideo()
         : (texType === 3 || !!(desc && desc.usPerFrame > 0));

      let totalTexels = 0;
      for (let img = 0; img < numImages; img++) {
         const nl = Math.max(1, f.getNumLevels(img));
         for (let lvl = 0; lvl < nl; lvl++) {
            totalTexels += f.getImageWidth(img, lvl) * f.getImageHeight(img, lvl);
         }
      }

      const texTypeLabel = BASIS_TEX_TYPES[texType] || ('Unknown (' + texType + ')');
      const dumpLines = [
         'Container: .basis (' + u8.byteLength.toLocaleString() + ' bytes)',
         'Codec: ' + formatBasisTexName(M, btf) + '  TexType: ' + texTypeLabel,
         'Image 0 Dimensions: ' + width + 'x' + height + '  Block: ' + blockW + 'x' + blockH,
         'Images: ' + numImages + ' (Layers=' + layers + ', Faces=' + faces + ')  Levels(img 0): ' + levels,
         'Flags: HDR=' + isHDR + '  sRGB=' + isSRGB + '  Alpha=' + hasAlpha + '  Video=' + isVideo + '  DeblockID=' + deblockId,
      ];
      if (nitMult > 0) dumpLines.push('LDR->HDR Upconversion Nit Multiplier: ' + nitMult);
      if (typeof f.getTotalKeys === 'function') {
         const numKeys = f.getTotalKeys();
         if (numKeys > 0) {
            dumpLines.push('Key/Value Data (' + numKeys + '):');
            for (let ki = 0; ki < numKeys; ki++) {
               const kname = f.getKey(ki);
               const ksz = f.getKeyValueSize(kname);
               let valStr = '(' + ksz + ' B)';
               if (ksz > 0 && ksz <= 256) {
                  const kb = new Uint8Array(ksz);
                  if (f.getKeyValue(kname, kb)) {
                     let end = kb.length;
                     while (end > 0 && kb[end - 1] === 0) end--;
                     let printable = true;
                     for (let b = 0; b < end; b++) {
                        if (kb[b] < 0x20 || kb[b] > 0x7E) { printable = false; break; }
                     }
                     if (printable && end > 0) valStr = JSON.stringify(String.fromCharCode(...kb.subarray(0, end)));
                  }
               }
               dumpLines.push('  ' + kname + ' = ' + valStr);
            }
         }
      }
      dumpLines.push('Mip levels (image 0):');
      for (let lvl = 0; lvl < levels; lvl++) {
         dumpLines.push('  [' + lvl + '] ' + f.getImageWidth(0, lvl) + 'x' + f.getImageHeight(0, lvl));
      }

      const toImageIdx = (layer, face) => isCubemap ? (layer * 6 + face) : layer;

      return {
         container: 'basis',
         containerLabel: '.basis',
         raw: f,
         width, height, levels, layers, faces,
         isCubemap,
         isArray: layers > 1,
         isHDR, isSRGB, hasAlpha,
         basisTexFormat: btf,
         codecName: formatBasisTexName(M, btf),
         blockW, blockH, deblockId,
         ldrHdrScale,
         nitMult,
         isVideo, isETC1S, isXUASTC, isASTCLDR, isXUBC7,
         isBC: (typeof f.isBC === 'function') ? !!f.isBC() : false,
         ddsSourceKind: -1,
         totalTexels,
         fileBytes: u8.byteLength,
         metadataDump: dumpLines.join('\n'),

         getNumLevels(layer, face) {
            return Math.max(1, f.getNumLevels(toImageIdx(layer, face)));
         },
         getLevelDims(lvl, layer, face) {
            const img = toImageIdx(layer, face);
            let iframe = true;
            if (isVideo && typeof f.getImageDesc === 'function') {
               try {
                  const desc = f.getImageDesc(img);
                  if (desc && typeof desc.iframeFlag !== 'undefined') iframe = !!desc.iframeFlag;
               } catch (_) {}
            }
            return {
               origW: f.getImageWidth(img, lvl),
               origH: f.getImageHeight(img, lvl),
               iframe,
            };
         },
         isFormatSupported(tf) {
            return (typeof f.isTranscodeFormatSupported === 'function')
               ? !!f.isTranscodeFormatSupported(tf)
               : !!M.isFormatSupported(tf, btf);
         },
         willDeblock(tf, flags) {
            return (typeof f.willDeblock === 'function') ? !!f.willDeblock(tf, flags) : false;
         },
         getTranscodedSize(lvl, layer, face, tf) {
            return f.getImageTranscodedSizeInBytes(toImageIdx(layer, face), lvl, tf);
         },
         transcode(dst, lvl, layer, face, tf, flags, ch0, ch1) {
            if (typeof f.transcodeImageWithFlagsAndChannels === 'function') {
               return !!f.transcodeImageWithFlagsAndChannels(dst, toImageIdx(layer, face), lvl, tf, flags, ch0, ch1);
            }
            return !!f.transcodeImageWithFlags(dst, toImageIdx(layer, face), lvl, tf, flags, ch0, ch1);
         },
         close() {
            try { f.close(); } catch (_) {}
            try { f.delete(); } catch (_) {}
         },
      };
   } catch (e) {
      try { f.close(); } catch (_) {}
      try { f.delete(); } catch (_) {}
      throw e;
   }
}

function openDDSHandle(M, u8, displayName) {
   if (typeof M.DDSFile !== 'function') {
      throw new Error('This WASM transcoder build does not expose Module.DDSFile.');
   }
   const f = new M.DDSFile(u8);
   try {
      if (!f.isValid()) throw new Error('Invalid or unsupported .DDS file: ' + displayName);
      if (!f.startTranscoding()) throw new Error('DDSFile.startTranscoding() failed: ' + displayName);

      const width = f.getWidth();
      const height = f.getHeight();
      const levels = Math.max(1, f.getLevels());
      const rawLayers = f.getLayers();
      const layers = Math.max(1, rawLayers);
      const faces = Math.max(1, f.getFaces());
      const isCubemap = !!f.getIsCubemap() || faces === 6;
      const isHDR = !!f.isHDR();
      const isSRGB = !isHDR && !!f.isSRGB();
      const hasAlpha = !!f.getHasAlpha();
      const ddsFmt = f.getDDSFormat();
      const srcKind = f.getSourceKind();
      const ddsName = formatDdsName(M, ddsFmt);
      const rawKindName = reverseEnumName(M.dds_source_kind, srcKind);
      const srcKindName = rawKindName.startsWith('c') ? rawKindName.slice(1) : rawKindName;
      const blockW = (srcKind === M.dds_source_kind.cUncompressed.value) ? 1 : 4;
      const blockH = blockW;

      let totalTexels = 0;
      const levelInfos = [];
      for (let lvl = 0; lvl < levels; lvl++) {
         const info = f.getImageLevelInfo(lvl, 0, 0);
         const ow = info ? info.origWidth : Math.max(1, width >> lvl);
         const oh = info ? info.origHeight : Math.max(1, height >> lvl);
         totalTexels += ow * oh * layers * faces;
         levelInfos.push({ level: lvl, origWidth: ow, origHeight: oh });
      }

      const dumpLines = [
         'Container: .DDS (' + u8.byteLength.toLocaleString() + ' bytes)',
         'DDS Format: ' + ddsName + '  SourceKind: ' + srcKindName,
         'Dimensions: ' + width + 'x' + height + '  Block: ' + blockW + 'x' + blockH,
         'Levels: ' + levels + '  Layers: ' + rawLayers + ' (effective ' + layers + ')  Faces: ' + faces + '  Cubemap: ' + isCubemap,
         'Flags: HDR=' + isHDR + '  sRGB=' + isSRGB + '  Alpha=' + hasAlpha,
         'Mip levels:',
      ];
      for (const li of levelInfos) {
         dumpLines.push('  [' + li.level + '] ' + li.origWidth + 'x' + li.origHeight);
      }

      return {
         container: 'dds',
         containerLabel: '.DDS',
         raw: f,
         width, height, levels, layers, faces,
         isCubemap,
         isArray: layers > 1,
         isHDR, isSRGB, hasAlpha,
         basisTexFormat: -1,
         codecName: 'DDS ' + ddsName,
         blockW, blockH, deblockId: 0,
         ldrHdrScale: 1.0,
         nitMult: 0,
         isVideo: false, isETC1S: false, isXUASTC: false, isASTCLDR: false, isXUBC7: false, isBC: false,
         ddsFormat: ddsFmt,
         ddsSourceKind: srcKind,
         totalTexels,
         fileBytes: u8.byteLength,
         metadataDump: dumpLines.join('\n'),

         getNumLevels(layer, face) { return levels; },
         getLevelDims(lvl, layer, face) {
            const info = f.getImageLevelInfo(lvl, layer, face);
            return info
               ? { origW: info.origWidth, origH: info.origHeight, iframe: true }
               : { origW: Math.max(1, width >> lvl), origH: Math.max(1, height >> lvl), iframe: true };
         },
         isFormatSupported(tf) {
            return !!f.isTranscodeFormatSupported(tf);
         },
         willDeblock() { return false; },
         getTranscodedSize(lvl, layer, face, tf) {
            return f.getImageTranscodedSizeInBytes(lvl, layer, face, tf);
         },
         transcode(dst, lvl, layer, face, tf, flags, ch0, ch1) {
            return !!f.transcodeImageWithFlags(dst, lvl, layer, face, tf, flags, ch0, ch1);
         },
         close() {
            try { f.close(); } catch (_) {}
            try { f.delete(); } catch (_) {}
         },
      };
   } catch (e) {
      try { f.close(); } catch (_) {}
      try { f.delete(); } catch (_) {}
      throw e;
   }
}

// Distinct high-contrast color pairs per mip level so hardware mip transitions and
// GPU deblocking LOD alignment are immediately obvious on 3D Floor (Mip Sweep).
const SYNTH_MIP_PALETTE = [
   { name: 'Red / Blue',        a: [255,   0,   0], b: [  0,   0, 255] },
   { name: 'Green / Magenta',   a: [ 28, 210,  72], b: [228,  36, 216] },
   { name: 'Yellow / Cyan',     a: [240, 215,  24], b: [ 24, 212, 226] },
   { name: 'Orange / Teal',     a: [244, 128,  24], b: [ 18, 132, 152] },
   { name: 'Lime / Indigo',     a: [152, 232,  32], b: [ 96,  44, 224] },
   { name: 'Pink / Navy',       a: [244, 108, 168], b: [ 24,  52, 148] },
   { name: 'Gold / Violet',     a: [224, 176,  44], b: [140,  60, 210] },
   { name: 'White / Charcoal',  a: [242, 242, 242], b: [ 42,  46,  56] },
   { name: 'Coral / Mint',      a: [240,  96,  80], b: [ 64, 216, 168] },
   { name: 'Sky / Crimson',     a: [ 72, 184, 248], b: [196,  24,  68] },
];

const SYNTH_SOLID_MIP_COLORS = [
   { name: 'Red',     rgb: [255,   0,   0] },
   { name: 'Blue',    rgb: [  0,  64, 255] },
   { name: 'Green',   rgb: [  0, 220,  40] },
   { name: 'Yellow',  rgb: [255, 225,   0] },
   { name: 'Cyan',    rgb: [  0, 225, 235] },
   { name: 'Magenta', rgb: [235,   0, 220] },
   { name: 'Orange',  rgb: [255, 128,   0] },
   { name: 'White',   rgb: [245, 245, 245] },
   { name: 'Purple',  rgb: [150,  50, 240] },
   { name: 'Gray',    rgb: [130, 135, 145] },
];

function openSyntheticHandle(M, opts) {
   const rawPat = opts && opts.pattern;
   const pattern = (rawPat === 'quant_ramp' || rawPat === 'rb_checker' || rawPat === 'mip_solid') ? rawPat : 'mip_checker';
   const width  = Math.max(16, Math.min(2048, (opts && opts.width)  | 0 || 512));
   const height = Math.max(16, Math.min(2048, (opts && opts.height) | 0 || 512));
   const blockW = Math.max(4, Math.min(12, (opts && opts.blockW) | 0 || 12));
   const blockH = Math.max(4, Math.min(12, (opts && opts.blockH) | 0 || 12));
   const levels = 1 + Math.floor(Math.log2(Math.max(width, height)));
   const rgba32Tf = (M && M.transcoder_texture_format && M.transcoder_texture_format.cTFRGBA32)
      ? M.transcoder_texture_format.cTFRGBA32.value : -1;

   const patLabel = (pattern === 'quant_ramp') ? 'Quantized Smooth Ramp'
      : (pattern === 'rb_checker') ? 'Red/Blue Block Checkerboard (all mips)'
      : (pattern === 'mip_solid') ? 'Solid Color Per Mip (R/B/G/Y)'
      : 'Mip-Colored Block Checkerboard';
   const mipBuffers = [];
   const dumpLines = [
      'Container: Synthetic 32bpp RGBA8 (JS-generated diagnostic mip chain)',
      'Pattern: ' + patLabel,
      'Dimensions: ' + width + 'x' + height + '  Simulated Block: ' + blockW + 'x' + blockH,
      'Levels: ' + levels + '  Layers: 1  Faces: 1  Format: RGBA8 (32 bpp lossless)',
      'Mip levels:',
   ];

   let totalTexels = 0;
   let totalBytes = 0;
   for (let lvl = 0; lvl < levels; lvl++) {
      const mw = Math.max(1, width >> lvl);
      const mh = Math.max(1, height >> lvl);
      const buf = new Uint8Array(mw * mh * 4);
      const pal = (pattern === 'rb_checker') ? SYNTH_MIP_PALETTE[0] : SYNTH_MIP_PALETTE[lvl % SYNTH_MIP_PALETTE.length];

      if (pattern === 'mip_solid') {
         const sc = SYNTH_SOLID_MIP_COLORS[lvl % SYNTH_SOLID_MIP_COLORS.length];
         for (let p = 0; p < buf.length; p += 4) {
            buf[p]     = sc.rgb[0];
            buf[p + 1] = sc.rgb[1];
            buf[p + 2] = sc.rgb[2];
            buf[p + 3] = 255;
         }
         dumpLines.push('  [' + lvl + '] ' + mw + 'x' + mh + '  (' + sc.name + ')');
      } else if (pattern === 'mip_checker' || pattern === 'rb_checker') {
         for (let y = 0; y < mh; y++) {
            const by = Math.floor(y / blockH);
            const rowOff = y * mw * 4;
            for (let x = 0; x < mw; x++) {
               const bx = Math.floor(x / blockW);
               const col = ((bx + by) & 1) ? pal.b : pal.a;
               const p = rowOff + x * 4;
               buf[p]     = col[0];
               buf[p + 1] = col[1];
               buf[p + 2] = col[2];
               buf[p + 3] = 255;
            }
         }
         dumpLines.push('  [' + lvl + '] ' + mw + 'x' + mh + '  (' + pal.name + ')');
      } else {
         // Flat-color block-quantized smooth gradient: directly mimics worst-case ASTC 12x12 blocking.
         for (let y = 0; y < mh; y++) {
            const by = Math.floor(y / blockH);
            const cy = Math.min(mh - 1, by * blockH + blockH * 0.5);
            const v = (mh > 1) ? (cy / (mh - 1)) : 0.5;
            const rowOff = y * mw * 4;
            for (let x = 0; x < mw; x++) {
               const bx = Math.floor(x / blockW);
               const cx = Math.min(mw - 1, bx * blockW + blockW * 0.5);
               const u = (mw > 1) ? (cx / (mw - 1)) : 0.5;
               const dx = u - 0.5, dy = v - 0.5;
               const glow = Math.max(0.0, 1.0 - Math.sqrt(dx * dx + dy * dy) * 1.65) * 42.0;
               const r = Math.min(255, Math.max(0, Math.round(22 + 205 * u + glow)));
               const g = Math.min(255, Math.max(0, Math.round(30 + 185 * v + glow * 0.85)));
               const b = Math.min(255, Math.max(0, Math.round(220 - 165 * (0.5 * u + 0.5 * v) + glow * 0.6)));
               const p = rowOff + x * 4;
               buf[p]     = r;
               buf[p + 1] = g;
               buf[p + 2] = b;
               buf[p + 3] = 255;
            }
         }
         dumpLines.push('  [' + lvl + '] ' + mw + 'x' + mh + '  (quantized ' + blockW + 'x' + blockH + ' ramp)');
      }

      mipBuffers.push({ w: mw, h: mh, data: buf });
      totalTexels += mw * mh;
      totalBytes += buf.byteLength;
   }

   return {
      container: 'synthetic',
      containerLabel: 'Synthetic RGBA8',
      raw: null,
      width, height, levels, layers: 1, faces: 1,
      isCubemap: false,
      isArray: false,
      isHDR: false, isSRGB: true, hasAlpha: false,
      basisTexFormat: -1,
      codecName: 'Synthetic ' + (pattern === 'quant_ramp' ? 'Quantized Ramp' : (pattern === 'rb_checker' ? 'Red/Blue Checker' : (pattern === 'mip_solid' ? 'Solid Mips' : 'Mip Checker'))) + ' ' + blockW + '×' + blockH,
      blockW, blockH, deblockId: 1,
      ldrHdrScale: 1.0,
      nitMult: 0,
      isVideo: false, isETC1S: false, isXUASTC: false, isASTCLDR: false, isXUBC7: false, isBC: false,
      isSynthetic: true,
      synthOpts: { pattern, width, height, blockW, blockH },
      ddsSourceKind: -1,
      totalTexels,
      fileBytes: totalBytes,
      metadataDump: dumpLines.join('\n'),

      getNumLevels() { return levels; },
      getLevelDims(lvl) {
         const m = mipBuffers[Math.max(0, Math.min(levels - 1, lvl))];
         return { origW: m.w, origH: m.h, iframe: true };
      },
      isFormatSupported(tf) {
         return tf === rgba32Tf;
      },
      willDeblock() { return false; },
      getTranscodedSize(lvl) {
         const m = mipBuffers[Math.max(0, Math.min(levels - 1, lvl))];
         return m.data.byteLength;
      },
      transcode(dst, lvl) {
         const m = mipBuffers[Math.max(0, Math.min(levels - 1, lvl))];
         dst.set(m.data);
         return true;
      },
      close() {},
   };
}

// ===========================================================================
// 7. Target Compatibility, Auto Selection & Dropdown Population
// ===========================================================================
function targetById(id) {
   return state.targets.find((t) => t.id === id) || null;
}

function checkTargetEligibility(t, h, refW, refH) {
   if (t.hdr !== h.isHDR) return { ok: false, reason: h.isHDR ? 'LDR target' : 'HDR target' };
   if (!t.gpuSupported) return { ok: false, reason: 'No GPU ext' };
   if (t.needsSquarePoT && !(refW === refH && isPow2(refW) && refW >= 8)) {
      return { ok: false, reason: 'Needs square PoT >=8' };
   }
   if (!h.isFormatSupported(t.tf)) {
      return { ok: false, reason: 'Unsupported by source' };
   }
   return { ok: true, reason: '' };
}

function chooseAutoTarget(h, refW, refH) {
   const M = state.Module;
   const usable = (id) => {
      const t = targetById(id);
      return (t && checkTargetEligibility(t, h, refW, refH).ok) ? t : null;
   };

   if (h.isHDR) {
      // 1. Native lossless passthrough for BC6H DDS/KTX2 or standard ASTC HDR WxH
      const BTF = M.basis_tex_format;
      if ((h.container === 'dds' && M.dds_source_kind && h.ddsSourceKind === M.dds_source_kind.cBC6H.value) ||
          (h.isBC && BTF && BTF.cBC6H && h.basisTexFormat === BTF.cBC6H.value)) {
         const t = usable('bc6h'); if (t) return t;
      }
      const isStdAstcHdr4x4 = !!(BTF && BTF.cASTC_HDR_4x4 && h.basisTexFormat === BTF.cASTC_HDR_4x4.value);
      const nativeAstcHdr = usable('astc_hdr_' + h.blockW + 'x' + h.blockH);
      if (nativeAstcHdr && (isStdAstcHdr4x4 || h.blockW !== 4 || h.blockH !== 4 || !usable('bc6h'))) return nativeAstcHdr;
      for (const id of ['bc6h', 'astc_hdr_6x6', 'astc_hdr_4x4', 'rgba16f', 'rgb9e5', 'rgb16f']) {
         const t = usable(id); if (t) return t;
      }
      return state.targets.find((t) => t.hdr && t.gpuSupported) || state.targets[0];
   }

   // LDR Auto Priority:
   // 1. Native lossless passthrough for ASTC/XUASTC LDR exact block size, XUBC7, standard BC KTX2, or DDS BCn / 1-2ch
   if (h.isASTCLDR || h.isXUASTC) {
      const nativeAstc = usable('astc' + h.blockW + 'x' + h.blockH);
      if (nativeAstc) return nativeAstc;
   }
   if (h.isXUBC7) {
      const t = usable('bc7'); if (t) return t;
   }
   if (h.isBC && M.basis_tex_format) {
      const BTF = M.basis_tex_format;
      const bcMap = [
         [BTF.cBC7, 'bc7'], [BTF.cBC3, 'bc3'], [BTF.cBC2, 'bc3'],
         [BTF.cBC1, 'bc1'], [BTF.cBC4, 'bc4'], [BTF.cBC5, 'bc5'],
      ];
      for (const [ev, tid] of bcMap) {
         if (ev && h.basisTexFormat === ev.value) {
            const t = usable(tid); if (t) return t;
         }
      }
   }
   if (h.container === 'dds' && M.dds_source_kind) {
      const SK = M.dds_source_kind;
      const DF = M.dds_format;
      if (h.ddsSourceKind === SK.cBC7.value) { const t = usable('bc7'); if (t) return t; }
      if (h.ddsSourceKind === SK.cBC3.value || h.ddsSourceKind === SK.cBC2.value) { const t = usable('bc3'); if (t) return t; }
      if (h.ddsSourceKind === SK.cBC1.value) { const t = usable('bc1'); if (t) return t; }
      if (h.ddsSourceKind === SK.cBC4.value || (DF && (h.ddsFormat === DF.cR8.value || h.ddsFormat === DF.cL8.value))) {
         const t = usable('bc4') || usable('eac_r11'); if (t) return t;
      }
      if (h.ddsSourceKind === SK.cBC5.value || (DF && (h.ddsFormat === DF.cR8G8.value || h.ddsFormat === DF.cA8L8.value))) {
         const t = usable('bc5') || usable('eac_rg11'); if (t) return t;
      }
   }

   // 2. General LDR ladder (preserving alpha when present)
   const alpha = h.hasAlpha;
   const ladder = alpha
      ? ['astc4x4', 'bc7', 'bc3', 'etc2_rgba', 'pvrtc1_rgba', 'rgba32']
      : ['astc4x4', 'bc7', 'bc1', 'etc2_rgb', 'etc1', 'pvrtc1_rgb', 'rgba32'];
   for (const id of ladder) {
      const t = usable(id);
      if (t) return t;
   }
   return usable('rgba32') || state.targets.find((t) => !t.hdr && t.gpuSupported) || state.targets[0];
}

function rebuildTargetDropdown() {
   const sel = $('sel-target');
   const h = state.handle;
   sel.textContent = '';
   if (!h) return;

   const dims = (state.viewMode === '3d')
      ? h.getLevelDims(0, state.layerIndex, state.faceIndex)
      : h.getLevelDims(state.mipLevel, state.layerIndex, state.faceIndex);
   const autoTarget = chooseAutoTarget(h, dims.origW, dims.origH);

   const optAuto = document.createElement('option');
   optAuto.value = 'auto';
   optAuto.textContent = 'Auto → ' + (autoTarget ? autoTarget.label : 'Best GPU Format');
   sel.appendChild(optAuto);

   const gComp = document.createElement('optgroup');
   gComp.label = h.isHDR ? 'Compressed HDR GPU Formats' : 'Compressed LDR GPU Formats';
   const gUncomp = document.createElement('optgroup');
   gUncomp.label = h.isHDR ? 'Uncompressed HDR Fallbacks' : 'Uncompressed LDR Fallbacks';
   const gUnavail = document.createElement('optgroup');
   gUnavail.label = 'Unavailable / Incompatible on This GPU or Source';

   let selectedStillValid = (state.targetChoice === 'auto');

   for (const t of state.targets) {
      if (t.hdr !== h.isHDR) continue;
      // Keep ASTC non-4x4 clutter clean: show non-4x4 footprints only if source supports them (e.g., matching XUASTC/ASTC footprint)
      if (t.family === 'astc' && !(t.blockW === 4 && t.blockH === 4) && !(t.hdr && t.blockW === 6 && t.blockH === 6)) {
         if (!h.isFormatSupported(t.tf)) continue;
      }

      const elig = checkTargetEligibility(t, h, dims.origW, dims.origH);
      const opt = document.createElement('option');
      opt.value = t.id;
      if (elig.ok) {
         opt.textContent = t.label;
         if (t.compressed) gComp.appendChild(opt);
         else gUncomp.appendChild(opt);
         if (t.id === state.targetChoice) selectedStillValid = true;
      } else {
         opt.disabled = true;
         opt.textContent = t.label + ' [' + elig.reason + ']';
         gUnavail.appendChild(opt);
      }
   }

   if (gComp.childElementCount) sel.appendChild(gComp);
   if (gUncomp.childElementCount) sel.appendChild(gUncomp);
   if (gUnavail.childElementCount) sel.appendChild(gUnavail);

   if (!selectedStillValid) {
      state.targetChoice = 'auto';
   }
   sel.value = state.targetChoice;
}

function getEffectiveTarget(h, refW, refH) {
   if (state.targetChoice !== 'auto') {
      const chosen = targetById(state.targetChoice);
      if (chosen && checkTargetEligibility(chosen, h, refW, refH).ok) {
         return { target: chosen, isAuto: false };
      }
   }
   return { target: chooseAutoTarget(h, refW, refH), isAuto: true };
}

// ===========================================================================
// 8. Deblocking State Resolution (Strictly Mutually Exclusive CPU vs GPU)
// ===========================================================================
function buildBaseDecodeFlags() {
   const M = state.Module;
   const DF = M.basisu_decode_flags;
   let flags = 0;
   const activeWorkers = (typeof M.getGlobalJobPoolThreads === 'function') ? M.getGlobalJobPoolThreads() : 0;
   if (state.threadedModule && state.useThreads && activeWorkers > 0 && DF.cDecodeFlagsAllowJobPool) {
      flags |= DF.cDecodeFlagsAllowJobPool.value;
   }
   if ($('chk-hq').checked && DF.cDecodeFlagsHighQuality) flags |= DF.cDecodeFlagsHighQuality.value;
   if ($('chk-etc1s-hq').checked && DF.cDecodeFlagsETC1SHighQualityChromaFiltering) flags |= DF.cDecodeFlagsETC1SHighQualityChromaFiltering.value;
   if ($('chk-no-fast-xuastc').checked && DF.cDecodeFlagXUASTCLDRDisableFastBC7Transcoding) flags |= DF.cDecodeFlagXUASTCLDRDisableFastBC7Transcoding.value;
   if ($('chk-bc7-exact').checked && DF.cDecodeFlagsBC7ExactOpaqueAlpha) flags |= DF.cDecodeFlagsBC7ExactOpaqueAlpha.value;
   if ($('chk-alpha2opaque').checked && DF.cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) flags |= DF.cDecodeFlagsTranscodeAlphaDataToOpaqueFormats.value;
   return flags;
}

function describeDecodeFlags(flags) {
   const DF = state.Module && state.Module.basisu_decode_flags;
   if (!DF || !flags) return '0x0';
   const names = [];
   const map = [
      ['cDecodeFlagsAllowJobPool', 'JobPool'],
      ['cDecodeFlagsHighQuality', 'HQ'],
      ['cDecodeFlagsETC1SHighQualityChromaFiltering', 'ETC1S_HQChroma'],
      ['cDecodeFlagXUASTCLDRDisableFastBC7Transcoding', 'NoFastXUASTCBC7'],
      ['cDecodeFlagsBC7ExactOpaqueAlpha', 'BC7ExactAlpha'],
      ['cDecodeFlagsTranscodeAlphaDataToOpaqueFormats', 'AlphaToOpaque'],
      ['cDecodeFlagsForceDeblockFiltering', 'ForceDeblock'],
      ['cDecodeFlagsNoDeblockFiltering', 'NoDeblock'],
   ];
   for (const [k, shortName] of map) {
      if (DF[k] && (flags & DF[k].value)) names.push(shortName);
   }
   return '0x' + flags.toString(16) + (names.length ? (' [' + names.join(',') + ']') : '');
}

function inferDeblockBlockSize(h, target) {
   if (h.blockW >= 4 && h.blockH >= 4) {
      return { blockW: h.blockW, blockH: h.blockH, inferred: false, source: 'file' };
   }
   if (target && target.blockW >= 4 && target.blockH >= 4) {
      return { blockW: target.blockW, blockH: target.blockH, inferred: true, source: 'target' };
   }
   return { blockW: 4, blockH: 4, inferred: true, source: 'fallback' };
}

/**
 * Resolves exact decode flags + GPU shader toggle so CPU and GPU deblocking
 * NEVER double-apply. Always passes either ForceDeblock or NoDeblock explicitly.
 * Always available for every container/codec (infers block size when needed):
 *   - Auto activates only when the file carries a DeblockFilterID > 0 key (ASTC/XUASTC LDR or Synthetic).
 *   - Force GPU works on any 2D/Array/HDR/DDS/ETC1S/UASTC/ASTC/XUASTC texture using its inferred block size.
 */
function resolveDeblockingState(h, target) {
   const DF = state.Module.basisu_decode_flags;
   const hasForce = !!(DF && DF.cDecodeFlagsForceDeblockFiltering);
   const hasNo    = !!(DF && DF.cDecodeFlagsNoDeblockFiltering);
   const forceFlag = hasForce ? DF.cDecodeFlagsForceDeblockFiltering.value : 0;
   const noFlag    = hasNo ? DF.cDecodeFlagsNoDeblockFiltering.value : 0;
   const baseFlags = buildBaseDecodeFlags();

   const blk = inferDeblockBlockSize(h, target);
   const bw = blk.blockW, bh = blk.blockH;
   const blkDesc = !blk.inferred
      ? (bw + '×' + bh + ' blocks')
      : (blk.source === 'target'
         ? (bw + '×' + bh + ' target grid (source has no blocks)')
         : (bw + '×' + bh + ' fallback grid (source has no blocks)'));

   // Fail closed on GPU deblocking if the WASM module lacks cDecodeFlagsNoDeblockFiltering (prevents double-deblocking).
   const canSuppressCpu = hasNo;
   const is3DCubemap = (state.viewMode === '3d' && h.isCubemap);
   const isLargeBlock = (bw * bh) >= 80; // >= 10x8 blocks
   const hasDeblockKey = !!h.isSynthetic || ((h.container === 'ktx2' || h.container === 'basis') && !h.isHDR && (h.isASTCLDR || h.isXUASTC) && h.deblockId > 0);
   const mode = state.deblockMode;

   if (!state.deblockEnabled) {
      return {
         decodeFlags: baseFlags | noFlag,
         gpuActive: false, cpuActive: false, applicable: true,
         blockW: bw, blockH: bh, hasDeblockKey,
         tone: 'muted', label: 'Off',
         detail: 'Deblocking disabled.',
      };
   }

   if (mode === 'auto') {
      if (!hasDeblockKey) {
         return {
            decodeFlags: baseFlags | noFlag,
            gpuActive: false, cpuActive: false, applicable: true,
            blockW: bw, blockH: bh, hasDeblockKey: false,
            tone: 'muted', label: 'Off (no deblock key)',
            detail: 'Auto is off (no DeblockFilterID key in file) — choose Force GPU to deblock on ' + blkDesc + '.',
         };
      }
      if (is3DCubemap) {
         const canCpu = hasForce && h.willDeblock(target.tf, baseFlags | forceFlag);
         if (canCpu) {
            return {
               decodeFlags: baseFlags | forceFlag,
               gpuActive: false, cpuActive: true, applicable: true,
               blockW: bw, blockH: bh, hasDeblockKey,
               tone: 'ok', label: 'CPU (3D Cubemap)',
               detail: '3D cubemap uses CPU deblocking (DeblockID=' + h.deblockId + ').',
            };
         }
         return {
            decodeFlags: baseFlags | noFlag,
            gpuActive: false, cpuActive: false, applicable: true,
            blockW: bw, blockH: bh, hasDeblockKey,
            tone: 'warn', label: 'Off (3D Cubemap)',
            detail: 'GPU shader deblocking is N/A on samplerCube; switch to 2D mode or ASTC 4×4 / BC7 / ETC2 / RGBA32.',
         };
      }
      if (!canSuppressCpu) {
         return {
            decodeFlags: baseFlags | noFlag,
            gpuActive: false, cpuActive: false, applicable: true,
            blockW: bw, blockH: bh, hasDeblockKey,
            tone: 'warn', label: 'Off',
            detail: 'GPU deblocking unavailable in this WASM build (missing NoDeblock flag).',
         };
      }
      return {
         decodeFlags: baseFlags | noFlag,
         gpuActive: true, cpuActive: false, applicable: true,
         blockW: bw, blockH: bh, hasDeblockKey,
         tone: 'ok',
         label: state.viewMode === '3d' ? 'GPU (Mip-Aware)' : 'GPU (2D)',
         detail: h.isSynthetic
            ? ('Synthetic GPU shader deblocking active (sim ' + bw + '×' + bh + ' blocks).')
            : ('Auto GPU shader deblocking active (DeblockID=' + h.deblockId + ', ' + blkDesc + '; CPU deblock suppressed).'),
      };
   }

   if (mode === 'gpu_large' || mode === 'gpu_all') {
      if (is3DCubemap) {
         return {
            decodeFlags: baseFlags | noFlag,
            gpuActive: false, cpuActive: false, applicable: true,
            blockW: bw, blockH: bh, hasDeblockKey,
            tone: 'warn', label: 'Off (3D Cubemap)',
            detail: 'GPU 2D UV deblocking is N/A on 3D samplerCube. Switch to 2D mode to inspect faces with GPU deblocking.',
         };
      }
      const okSize = canSuppressCpu && ((mode === 'gpu_all') || isLargeBlock);
      return {
         decodeFlags: baseFlags | noFlag,
         gpuActive: okSize, cpuActive: false, applicable: true,
         blockW: bw, blockH: bh, hasDeblockKey,
         tone: okSize ? 'ok' : 'muted',
         label: okSize ? (state.viewMode === '3d' ? 'GPU (Mip-Aware)' : 'GPU (2D)') : 'Off (<10×8 block)',
         detail: okSize
            ? ('Forced GPU shader deblocking on ' + blkDesc + ' — CPU deblock suppressed.')
            : ('Block size ' + blkDesc + ' is smaller than 10×8 (choose Force GPU (all blocks) to apply).'),
      };
   }

   // Force CPU modes
   const okSize = hasForce && ((mode === 'cpu_all') || isLargeBlock);
   if (!okSize) {
      return {
         decodeFlags: baseFlags | noFlag,
         gpuActive: false, cpuActive: false, applicable: true,
         blockW: bw, blockH: bh, hasDeblockKey,
         tone: 'muted', label: 'Off (<10×8 block)',
         detail: 'Block size ' + blkDesc + ' is smaller than 10×8.',
      };
   }
   const testFlags = baseFlags | forceFlag;
   const willCpu = h.willDeblock(target.tf, testFlags);
   if (willCpu) {
      return {
         decodeFlags: testFlags,
         gpuActive: false, cpuActive: true, applicable: true,
         blockW: bw, blockH: bh, hasDeblockKey,
         tone: 'ok', label: 'CPU (Transcoder)',
         detail: 'CPU deblocking active during transcode (GPU shader off to prevent double-deblocking).',
      };
   }
   const isAstcOrXuastc = !!(h.isXUASTC || h.isASTCLDR);
   return {
      decodeFlags: baseFlags | noFlag,
      gpuActive: false, cpuActive: false, applicable: true,
      blockW: bw, blockH: bh, hasDeblockKey,
      tone: 'warn', label: 'Unavailable (CPU)',
      detail: isAstcOrXuastc
         ? ('Transcoder cannot CPU-deblock native ' + target.short + ' passthrough. Use Auto / Force GPU or target ASTC 4×4 / BC7 / ETC2 / RGBA32.')
         : ('CPU deblocking only applies to XUASTC LDR and ASTC LDR codecs (use Force GPU shader deblocking instead).'),
   };
}

// ===========================================================================
// 9. Transcode & WebGL2 Upload Pipeline (2D Single-Slice vs 3D Mipmapped)
// ===========================================================================
function releaseActiveGlTexture() {
   if (state.glTex && state.renderer) {
      state.renderer.deleteTexture(state.glTex);
   }
   state.glTex = null;
   state.texCpuDeblocked = false;
}

function transcodeSliceWithKeyframeReplay(h, dst, lvl, layer, face, tf, flags, ch0, ch1) {
   // For ETC1S video P-frames, decode sequentially from the latest preceding I-frame so frame stepping works cleanly.
   let startLayer = layer;
   if (h.isETC1S && h.isVideo && layer > 0) {
      const d = h.getLevelDims(lvl, layer, face);
      if (!d.iframe) {
         for (let k = layer - 1; k >= 0; k--) {
            if (h.getLevelDims(lvl, k, face).iframe) { startLayer = k; break; }
         }
      }
   }
   for (let fl = startLayer; fl <= layer; fl++) {
      if (!h.transcode(dst, lvl, fl, face, tf, flags, ch0, ch1)) return false;
   }
   return true;
}

function transcodeAndUpload(benchIterations) {
   const h = state.handle;
   const r = state.renderer;
   if (!h || !r || !r.isValid()) return;

   ensureJobPoolActive();
   state.glErrCounts.clear();
   setErrorLine('');
   setWarnLine('');
   setStageOverlay('');
   if ($('bench-result')) { $('bench-result').textContent = ''; $('bench-result').className = 'status-pill muted'; }
   state.mipDisabledWarning = '';

   // Clamp indices safely
   state.layerIndex = Math.max(0, Math.min(state.layerIndex, h.layers - 1));
   state.faceIndex  = Math.max(0, Math.min(state.faceIndex, h.faces - 1));
   const maxLvls = h.getNumLevels(state.layerIndex, state.faceIndex);
   state.mipLevel = Math.max(0, Math.min(state.mipLevel, maxLvls - 1));

   rebuildTargetDropdown();

   const refLvl = (state.viewMode === '3d') ? 0 : state.mipLevel;
   const refDims = h.getLevelDims(refLvl, state.layerIndex, state.faceIndex);
   const { target, isAuto } = getEffectiveTarget(h, refDims.origW, refDims.origH);
   const deb = resolveDeblockingState(h, target);

   const runs = Math.max(1, benchIterations || 1);
   let times = [];

   if (state.viewMode === '2d') {
      // ---- 2D TEXTURE MODE (Single non-mipmapped slice, padded level 0 for non-ASTC + UV clamp) ----
      const dims = refDims;
      const lvl = state.mipLevel;
      const layer = state.layerIndex;
      const face = state.faceIndex;

      const dstSize = h.getTranscodedSize(lvl, layer, face, target.tf);
      if (!dstSize) {
         const msg = 'getImageTranscodedSizeInBytes returned 0 for ' + target.label;
         setErrorLine(msg);
         appendLog('err', msg);
         return;
      }
      const dst = new Uint8Array(dstSize);

      for (let i = 0; i < runs; i++) {
         const t0 = performance.now();
         const ok = transcodeSliceWithKeyframeReplay(h, dst, lvl, layer, face, target.tf, deb.decodeFlags, state.channel0, state.channel1);
         const t1 = performance.now();
         if (!ok) {
            const extra = (h.isETC1S && h.isVideo && !dims.iframe)
               ? ' (ETC1S video P-frame requires preceding I-frame)' : '';
            const msg = 'Transcode failed for ' + target.label + ' (mip ' + lvl + ', layer ' + layer + ', face ' + face + ')' + extra;
            setErrorLine(msg);
            appendLog('err', msg);
            return;
         }
         times.push(t1 - t0);
      }

      // ASTC natively accepts arbitrary non-multiple dimensions (even at MAX_TEXTURE_SIZE); only pad non-ASTC block formats.
      const padNonAstc = target.compressed && target.family !== 'astc';
      const uploadW = padNonAstc ? alignUp(dims.origW, target.blockW) : dims.origW;
      const uploadH = padNonAstc ? alignUp(dims.origH, target.blockH) : dims.origH;
      const tex = r.upload2DSingleSlice(dst, uploadW, uploadH, target);
      if (!tex) {
         const msg = 'WebGL2 upload failed (' + r.formatGlError(r.lastGlError) + ') for ' + target.label + ' ' + uploadW + '×' + uploadH;
         setErrorLine(msg);
         appendLog('err', msg);
         return;
      }

      // Commit state ONLY after upload succeeds (guarantees texCpuDeblocked & activeTarget always match glTex).
      releaseActiveGlTexture();
      state.glTex = tex;
      state.glIsCubemap = false;
      state.activeTarget = target;
      state.deblockState = deb;
      state.texCpuDeblocked = !!deb.cpuActive;
      state.uploadedLevels = 1;
      state.origW = dims.origW;
      state.origH = dims.origH;
      state.uploadW = uploadW;
      state.uploadH = uploadH;
      state.gpuBytes = dstSize;
      updateDeblockingUI(deb);
      finishTranscodeMetrics(times, runs, isAuto, target, deb, '2D slice mip=' + lvl + ' layer=' + layer + ' face=' + face);
   } else {
      // ---- 3D PREVIEW MODE (Real mipmapped TEXTURE_2D or TEXTURE_CUBE_MAP) ----
      const layer = state.layerIndex;
      const isCube = h.isCubemap;
      const totalLevels = h.getNumLevels(layer, 0);
      const baseDims = h.getLevelDims(0, layer, 0);
      const baseDiv4 = (baseDims.origW % 4 === 0) && (baseDims.origH % 4 === 0);

      let wantMips = totalLevels > 1;
      let mipWarn = '';
      if (target.needsDiv4Mip0 && !baseDiv4) {
         if (wantMips) {
            mipWarn = 'Mipmaps disabled in 3D mode: mip 0 (' + baseDims.origW + '×' + baseDims.origH +
               ') is not divisible by 4 for ' + target.short + ' (D3D/ANGLE requirement). Displaying level 0 only — switch target to ASTC or an uncompressed pixel format for full mipmaps.';
         }
         wantMips = false;
      }

      const transcode3D = (useMips) => {
         const lvlCount = useMips ? totalLevels : 1;
         const padSingle = !useMips && target.compressed && target.family !== 'astc';
         let totalGpuBytes = 0;
         const t0 = performance.now();
         if (isCube) {
            const faceLevels = [];
            for (let face = 0; face < 6; face++) {
               const arr = [];
               for (let lvl = 0; lvl < lvlCount; lvl++) {
                  const d = h.getLevelDims(lvl, layer, face);
                  const sz = h.getTranscodedSize(lvl, layer, face, target.tf);
                  if (!sz) throw new Error('getImageTranscodedSizeInBytes returned 0 (face ' + face + ', mip ' + lvl + ')');
                  const buf = new Uint8Array(sz);
                  if (!transcodeSliceWithKeyframeReplay(h, buf, lvl, layer, face, target.tf, deb.decodeFlags, state.channel0, state.channel1)) {
                     throw new Error('Cubemap transcode failed (face ' + face + ', mip ' + lvl + ')');
                  }
                  const uw = padSingle ? alignUp(d.origW, target.blockW) : d.origW;
                  const uh = padSingle ? alignUp(d.origH, target.blockH) : d.origH;
                  arr.push({ level: lvl, width: uw, height: uh, data: buf });
                  totalGpuBytes += sz;
               }
               faceLevels.push(arr);
            }
            return { isCube: true, data: faceLevels, lvlCount, totalGpuBytes, padSingle, ms: performance.now() - t0 };
         } else {
            const arr = [];
            for (let lvl = 0; lvl < lvlCount; lvl++) {
               const d = h.getLevelDims(lvl, layer, 0);
               const sz = h.getTranscodedSize(lvl, layer, 0, target.tf);
               if (!sz) throw new Error('getImageTranscodedSizeInBytes returned 0 (mip ' + lvl + ')');
               const buf = new Uint8Array(sz);
               if (!transcodeSliceWithKeyframeReplay(h, buf, lvl, layer, 0, target.tf, deb.decodeFlags, state.channel0, state.channel1)) {
                  throw new Error('3D transcode failed (mip ' + lvl + ')');
               }
               const uw = padSingle ? alignUp(d.origW, target.blockW) : d.origW;
               const uh = padSingle ? alignUp(d.origH, target.blockH) : d.origH;
               arr.push({ level: lvl, width: uw, height: uh, data: buf });
               totalGpuBytes += sz;
            }
            return { isCube: false, data: arr, lvlCount, totalGpuBytes, padSingle, ms: performance.now() - t0 };
         }
      };

      let pack;
      try {
         for (let i = 0; i < runs; i++) {
            pack = transcode3D(wantMips);
            times.push(pack.ms);
         }
      } catch (e) {
         setErrorLine(e.message || String(e));
         appendLog('err', e.message || String(e));
         return;
      }

      let tex = pack.isCube
         ? r.upload3DCubemap(pack.data, target)
         : r.upload3DTexture2D(pack.data, target);

      // Defensive fallback: if an ETC1/ETC2 driver rejected a non-div-4 mip chain, retry single-level padded.
      if (!tex && wantMips && target.retrySingleOnErr) {
         appendLog('warn', 'Driver rejected ' + target.short + ' mip chain (' + r.formatGlError(r.lastGlError) + '); retrying level 0 padded.');
         wantMips = false;
         mipWarn = 'Mipmaps disabled in 3D mode: WebGL driver rejected non-4-aligned ' + target.short +
            ' mip chain (' + baseDims.origW + '×' + baseDims.origH + '). Displaying level 0 only.';
         try {
            times = [];
            for (let i = 0; i < runs; i++) {
               pack = transcode3D(false);
               times.push(pack.ms);
            }
         } catch (e) {
            setErrorLine(e.message || String(e));
            appendLog('err', e.message || String(e));
            return;
         }
         tex = pack.isCube
            ? r.upload3DCubemap(pack.data, target)
            : r.upload3DTexture2D(pack.data, target);
      }

      if (!tex) {
         const msg = 'WebGL2 3D upload failed (' + r.formatGlError(r.lastGlError) + ') for ' + target.label;
         setErrorLine(msg);
         appendLog('err', msg);
         return;
      }

      // Commit state ONLY after upload succeeds.
      releaseActiveGlTexture();
      state.glTex = tex;
      state.glIsCubemap = pack.isCube;
      state.activeTarget = target;
      state.deblockState = deb;
      state.texCpuDeblocked = !!deb.cpuActive;
      state.uploadedLevels = pack.lvlCount;
      state.origW = baseDims.origW;
      state.origH = baseDims.origH;
      state.uploadW = pack.padSingle ? alignUp(baseDims.origW, target.blockW) : baseDims.origW;
      state.uploadH = pack.padSingle ? alignUp(baseDims.origH, target.blockH) : baseDims.origH;
      state.gpuBytes = pack.totalGpuBytes;
      state.mipDisabledWarning = mipWarn;

      r.updateQuad3DAspect(baseDims.origW / Math.max(1, baseDims.origH));

      updateDeblockingUI(deb);
      if (mipWarn) {
         const combined = (deb.tone === 'warn') ? (mipWarn + ' | ' + deb.detail) : mipWarn;
         setWarnLine(combined);
         appendLog('warn', mipWarn);
      }
      finishTranscodeMetrics(times, runs, isAuto, target, deb,
         '3D ' + (pack.isCube ? 'cubemap' : '2D') + ' (' + pack.lvlCount + '/' + totalLevels + ' mips, layer=' + layer + ')');
   }

   updateSubresourceUI();
   if (state.viewMode === '2d') {
      if (state.fitMode) applyFitZoom();
      else applyCanvas2DSize();
   }
   renderCurrent();
}

function finishTranscodeMetrics(times, runs, isAuto, target, deb, desc) {
   times.sort((a, b) => a - b);
   const median = times[Math.floor(times.length / 2)];
   const min = times[0];
   const max = times[times.length - 1];
   const isSynth = !!(state.handle && state.handle.isSynthetic);
   state.lastTranscodeMs = median;
   state.lastBenchSummary = isSynth
      ? (runs > 1 ? (runs + '× JS RGBA8 copy') : 'JS RGBA8 copy (no WASM)')
      : ((runs > 1)
         ? ('med ' + median.toFixed(2) + ' ms · min ' + min.toFixed(2) + ' ms (' + runs + '×)')
         : ((state.threadedModule && state.useThreads ? (state.workerCount + 1) + ' threads' : '1 thread')));

   const benchEl = $('bench-result');
   if (benchEl) {
      if (runs > 1) {
         benchEl.textContent = runs + '×: med ' + median.toFixed(2) + ' ms · min ' + min.toFixed(2) + ' ms · max ' + max.toFixed(2) + ' ms' + (isSynth ? ' (JS copy)' : '');
         benchEl.className = 'status-pill ok';
      } else {
         benchEl.textContent = '';
         benchEl.className = 'status-pill muted';
      }
   }

   const chNote = (!isSynth && (state.channel0 !== -1 || state.channel1 !== -1))
      ? (' · ch=(' + state.channel0 + ',' + state.channel1 + ')') : '';
   const note = $('target-note');
   note.textContent = (isAuto ? 'Auto selected ' : 'Manual target: ') + target.label +
      ' · ' + formatBytes(state.gpuBytes) + ' GPU' + chNote;
   note.className = 'status-pill ' + (target.compressed ? 'ok' : 'muted');

   const prefix = isSynth ? (runs > 1 ? ('BENCH ' + runs + '× Synthetic ') : 'Uploaded Synthetic ') : ((runs > 1) ? ('BENCH ' + runs + '× ') : 'Transcoded ');
   const flagsPart = isSynth ? '' : (' | flags=' + describeDecodeFlags(deb.decodeFlags) + (chNote ? (' | ' + chNote.slice(3)) : ''));
   appendLog('ok', prefix + '[' + desc + '] → ' + target.short +
      ' (' + formatBytes(state.gpuBytes) + ') ' +
      (runs > 1 ? ('med=' + median.toFixed(2) + 'ms min=' + min.toFixed(2) + 'ms max=' + max.toFixed(2) + 'ms') : ('in ' + median.toFixed(2) + ' ms')) +
      flagsPart + ' | Deblock: ' + deb.label);
   updateTelemetryTiles(isAuto);
   updateInspector();
}

function updateDeblockingUI(deb) {
   const st = $('deblock-status');
   st.textContent = deb.label + ' — ' + deb.detail;
   st.className = 'status-pill ' + deb.tone;

   const applicable = (deb.applicable !== false);
   const chkDeb = $('chk-deblock');
   const lblEn  = $('lbl-deblock-enable');
   const selDeb = $('sel-deblock');
   const lblDeb = $('lbl-deblock-mode');
   chkDeb.checked = state.deblockEnabled;
   chkDeb.disabled = !applicable;
   if (lblEn) lblEn.classList.toggle('ctl-off', !applicable);
   const modeOff = !applicable || !state.deblockEnabled;
   selDeb.disabled = modeOff;
   if (lblDeb) lblDeb.classList.toggle('ctl-off', modeOff);
   const autoOpt = selDeb.querySelector('option[value="auto"]');
   if (autoOpt) {
      autoOpt.textContent = deb.hasDeblockKey ? 'Auto (GPU if file requests)' : 'Auto (Off — no deblock key)';
   }

   const selVis = $('sel-deblock-vis');
   const lblVis = $('lbl-deblock-vis');
   const lblSplit = $('lbl-split-pos');
   if (selVis) {
      selVis.disabled = !deb.gpuActive;
      if (lblVis) lblVis.classList.toggle('ctl-off', !deb.gpuActive);
      selVis.value = String(state.deblockVis);
   }
   if (lblSplit) {
      const showSplit = !!(deb.gpuActive && state.deblockVis === 3);
      lblSplit.hidden = !showSplit;
      $('rng-split').value = String(Math.round(state.splitPos * 100));
      $('split-value').textContent = Math.round(state.splitPos * 100) + '%';
   }
   const splitLine = $('split-line');
   if (splitLine) {
      const showLine = !!(deb.gpuActive && state.deblockVis === 3 && state.glTex);
      splitLine.hidden = !showLine;
      splitLine.style.left = (state.splitPos * 100) + '%';
   }

   const chkAnisoLod = $('chk-aniso-lod');
   const lblAnisoLod = $('lbl-aniso-lod');
   if (chkAnisoLod) {
      const anisoLodActive = (state.viewMode === '3d' && deb.gpuActive);
      chkAnisoLod.checked = state.anisoDeblockLod;
      chkAnisoLod.disabled = !anisoLodActive;
      if (lblAnisoLod) lblAnisoLod.classList.toggle('ctl-off', !anisoLodActive);
   }

   if (deb.tone === 'warn' && !state.mipDisabledWarning) {
      setWarnLine(deb.detail);
   }
}

// ===========================================================================
// 10. Inspector, Telemetry Tiles & Subresource UI
// ===========================================================================
function updateInspector() {
   const h = state.handle;
   const dl = $('tex-inspector');
   dl.textContent = '';
   if (!h) return;

   const bpp = h.totalTexels > 0 ? ((h.fileBytes * 8.0) / h.totalTexels) : 0;
   const rows = [
      ['Container', h.containerLabel],
      ['Codec', h.codecName],
      ['Base Size', h.width + ' × ' + h.height + ' px'],
      ['File Size', formatBytes(h.fileBytes) + ' (' + h.fileBytes.toLocaleString() + ' B)'],
      ['Effective Bitrate', bpp.toFixed(3) + ' bpp (all mips/layers/faces)'],
      ['Subresources', h.levels + ' mip' + (h.levels === 1 ? '' : 's') +
         ' · ' + h.layers + (h.container === 'basis' ? ' img' : ' layer') + (h.layers === 1 ? '' : 's') +
         ' · ' + h.faces + ' face' + (h.faces === 1 ? '' : 's') + (h.isCubemap ? ' (Cubemap)' : '')],
      ['Color / Alpha', (h.isHDR ? 'HDR Linear' : (h.isSRGB ? 'LDR sRGB' : 'LDR Linear')) +
         (h.hasAlpha ? ' · Has Alpha' : ' · Opaque')],
      ['Source Block', h.blockW + '×' + h.blockH],
   ];
   if (h.isSynthetic || ((h.container === 'ktx2' || h.container === 'basis') && !h.isHDR && (h.isASTCLDR || h.isXUASTC || h.deblockId > 0))) {
      rows.push([
         'Deblock Metadata',
         h.isSynthetic
            ? ('Synthetic diagnostic (' + h.blockW + '×' + h.blockH + ' GPU shader test)')
            : (h.deblockId > 0
               ? ('Present — DeblockFilterID = ' + h.deblockId + ' (deblocking recommended)')
               : 'Not set (DeblockFilterID = 0)'),
      ]);
   }
   if (h.nitMult > 0) {
      rows.push(['LDR→HDR Scale', '1/' + h.nitMult + ' (' + h.nitMult + ' nit)']);
   }
   // Show WebGL2 dimension/alignment restrictions for the active target format
   const t = state.activeTarget;
   if (t) {
      const div4Ok = (h.width % 4 === 0) && (h.height % 4 === 0);
      let rule = 'No size restriction (WebGL2 NPOT & full mipmaps)';
      if (t.family === 'astc') {
         rule = 'ASTC: no size restriction (arbitrary W×H at all mip levels)';
      } else if (t.family === 'bc') {
         rule = 'BC/D3D/ANGLE: mip 0 must be divisible by 4 — ' +
            (div4Ok ? (h.width + '×' + h.height + ' OK') : (h.width + '×' + h.height + ' NOT div-4 (3D mips disabled)'));
      } else if (t.family === 'etc') {
         rule = 'ETC/EAC: arbitrary W×H per GLES3 spec (auto-falls back to lvl-0 padded if driver requires div-4)';
      } else if (t.family === 'pvrtc') {
         rule = 'PVRTC1: square power-of-two >= 8×8 required';
      }
      rows.push(['WebGL2 Rules', rule]);
   }
   for (const [k, v] of rows) {
      const dt = document.createElement('dt'); dt.textContent = k;
      const dd = document.createElement('dd'); dd.textContent = v;
      dl.append(dt, dd);
   }
   $('metadata-dump').textContent = h.metadataDump;
}

function updateTelemetryTiles(isAuto) {
   const h = state.handle;
   const t = state.activeTarget;
   const deb = state.deblockState;
   const box = $('results');
   box.textContent = '';
   if (!h || !t) return;

   const bpp = h.totalTexels > 0 ? ((h.fileBytes * 8.0) / h.totalTexels) : 0;
   const rawRgbaBpp = h.isHDR ? 64 : 32;
   const ratio = bpp > 0 ? (rawRgbaBpp / bpp).toFixed(1) + ':1' : '-';
   const activeLvls = h.getNumLevels(state.layerIndex, state.faceIndex);
   const visSuffix = (deb && deb.gpuActive && state.deblockVis !== 0)
      ? (state.deblockVis === 3 ? ' · Split' : state.deblockVis === 2 ? ' · Delta ×8' : ' · Edges')
      : '';
   const mip0Suffix = (state.viewMode === '3d' && state.forceMip0 && state.uploadedLevels > 1) ? ' · MAX_LOD=0' : '';
   const tiles = [
      {
         k: 'GPU Target',
         v: t.short,
         s: (isAuto ? 'Auto' : 'Manual') + ' · ' + formatBytes(state.gpuBytes) + ' VRAM',
         cls: t.compressed ? 'ok' : '',
      },
      {
         k: state.viewMode === '3d' ? '3D Texture' : 'Active Slice',
         v: state.origW + '×' + state.origH,
         s: state.viewMode === '3d'
            ? (state.uploadedLevels + '/' + activeLvls + ' mips' + mip0Suffix + (h.isCubemap ? ' · Cubemap' : '') + (h.layers > 1 ? (' · L' + state.layerIndex) : ''))
            : ('Mip ' + state.mipLevel + '/' + activeLvls + (h.isCubemap ? (' · ' + FACE_NAMES[state.faceIndex]) : '') + (h.layers > 1 ? (' · #' + state.layerIndex) : '')),
         cls: state.mipDisabledWarning ? 'warn' : '',
      },
      {
         k: 'File Size & Bitrate',
         v: bpp.toFixed(2) + ' bpp',
         s: formatBytes(h.fileBytes) + ' (' + h.containerLabel + ') · ' + ratio,
         cls: '',
      },
      {
         k: 'Source Codec',
         v: h.codecName,
         s: (h.isHDR ? 'HDR' : (h.isSRGB ? 'sRGB' : 'Linear')) + ' · ' + (h.hasAlpha ? 'RGBA' : 'RGB'),
         cls: '',
      },
      {
         k: 'Deblocking',
         v: (deb ? deb.label : 'Off') + visSuffix,
         s: h.isSynthetic
            ? ('Synthetic · ' + h.blockW + '×' + h.blockH + ' sim blocks')
            : (h.deblockId ? ('DeblockID=' + h.deblockId + ' · ' + ((deb && deb.blockW) || h.blockW) + '×' + ((deb && deb.blockH) || h.blockH)) : (((deb && deb.blockW) || h.blockW) + '×' + ((deb && deb.blockH) || h.blockH) + ' blocks')),
         cls: deb && deb.tone === 'ok' ? 'ok' : (deb && deb.tone === 'warn' ? 'warn' : ''),
      },
      {
         k: 'Transcode Time',
         v: state.lastTranscodeMs.toFixed(2) + ' ms',
         s: state.lastBenchSummary,
         cls: '',
      },
   ];

   for (const m of tiles) {
      const d = document.createElement('div');
      d.className = 'metric' + (m.cls ? ' ' + m.cls : '');
      const k = document.createElement('div'); k.className = 'k'; k.textContent = m.k;
      const v = document.createElement('div'); v.className = 'v'; v.textContent = m.v; v.title = m.v;
      const s = document.createElement('div'); s.className = 's'; s.textContent = m.s; s.title = m.s;
      d.append(k, v, s);
      box.appendChild(d);
   }
}

function updateSubresourceUI() {
   const h = state.handle;
   const bar = $('subresource-bar');
   if (!h) { bar.hidden = true; return; }

   const numLvls = h.getNumLevels(state.layerIndex, state.faceIndex);
   const hasAny = (numLvls > 1 || h.faces > 1 || h.layers > 1);
   bar.hidden = !hasAny;

   // Mip controls (dropdown in 2D; live badge in 3D)
   const is3D = (state.viewMode === '3d');
   $('ctl-mip').hidden = is3D || (numLvls <= 1);
   $('ctl-mip-3d-badge').hidden = !is3D || (numLvls <= 1);
   if (is3D && numLvls > 1) {
      $('ctl-mip-3d-badge').textContent = state.uploadedLevels > 1
         ? ('3D Mip Chain: ' + state.uploadedLevels + ' levels' + (state.forceMip0 ? ' (MAX_LOD=0)' : ''))
         : ('3D Mips Disabled (Level 0 only)');
   } else if (numLvls > 1) {
      const selMip = $('sel-mip');
      selMip.textContent = '';
      for (let lvl = 0; lvl < numLvls; lvl++) {
         const d = h.getLevelDims(lvl, state.layerIndex, state.faceIndex);
         const opt = document.createElement('option');
         opt.value = String(lvl);
         opt.textContent = 'Mip ' + lvl + ' — ' + d.origW + '×' + d.origH;
         selMip.appendChild(opt);
      }
      selMip.value = String(state.mipLevel);
   }

   // Cubemap face controls (6 buttons in 2D; badge in 3D)
   $('ctl-face').hidden = is3D || !h.isCubemap;
   $('ctl-face-3d-badge').hidden = !is3D || !h.isCubemap;
   if (h.isCubemap && !is3D) {
      for (const btn of $('face-btns').querySelectorAll('button')) {
         btn.classList.toggle('active', parseInt(btn.dataset.face, 10) === state.faceIndex);
      }
   }

   // Array layer / image controls (active in BOTH 2D and 3D modes, supporting 1000s of frames!)
   $('ctl-layer').hidden = (h.layers <= 1);
   if (h.layers > 1) {
      $('lbl-layer-name').textContent = (h.container === 'basis' && !h.isCubemap) ? 'Image' : 'Layer';
      const maxIdx = h.layers - 1;
      const rng = $('rng-layer');
      const num = $('inp-layer-num');
      rng.max = String(maxIdx);
      rng.value = String(state.layerIndex);
      num.max = String(maxIdx);
      num.value = String(state.layerIndex);
      $('layer-total').textContent = '/ ' + h.layers;
      $('btn-layer-prev').disabled = (state.layerIndex <= 0);
      $('btn-layer-next').disabled = (state.layerIndex >= maxIdx);
   }

   // Disable Force mip 0 checkbox when only 1 mip level is uploaded in 3D mode
   const chkMip0 = $('chk-force-mip0');
   const lblMip0 = $('lbl-force-mip0');
   if (chkMip0) {
      const canForce = is3D && state.uploadedLevels > 1;
      chkMip0.disabled = !canForce;
      if (lblMip0) lblMip0.classList.toggle('ctl-off', !canForce);
   }
}

function updateToolbarModeUI() {
   const is3D = (state.viewMode === '3d');
   const h = state.handle;
   const isHDR = !!(h && h.isHDR);

   $('btn-mode-2d').classList.toggle('active', !is3D);
   $('btn-mode-3d').classList.toggle('active', is3D);
   $('ctl-2d-zoom').hidden = is3D;
   $('ctl-3d-mesh').hidden = !is3D;
   $('viewer').classList.toggle('mode-3d', is3D);

   // In 3D mode with a cubemap, Quad and Floor don't apply — force Cube, Sphere, or Torus
   const selMesh = $('sel-mesh');
   const quadOpt = selMesh.querySelector('option[value="quad"]');
   const floorOpt = selMesh.querySelector('option[value="floor"]');
   if (quadOpt) quadOpt.disabled = !!(h && h.isCubemap);
   if (floorOpt) floorOpt.disabled = !!(h && h.isCubemap);
   if (h && h.isCubemap && (state.mesh3D === 'quad' || state.mesh3D === 'floor')) {
      state.mesh3D = 'sphere';
      selMesh.value = 'sphere';
      // Reset camera away from Floor's deep z-range so Sphere is never behind the camera.
      state.cam = { x: 0, y: 0, z: -2.0, yaw: 28, pitch: 18 };
      clampCam3D();
   }

   // Trilinear & Aniso apply in 3D mode only; clamp to bilinear in 2D mode
   const selFilter = $('sel-filter');
   const triOpt = selFilter.querySelector('option[value="trilinear"]');
   const anisoOpt = selFilter.querySelector('option[value="aniso"]');
   if (triOpt) triOpt.disabled = !is3D;
   if (anisoOpt) anisoOpt.disabled = !is3D || !(state.caps && state.caps.anisoExt);
   if (!is3D && (state.filterMode === 'trilinear' || state.filterMode === 'aniso')) {
      state.filterMode = 'bilinear';
      selFilter.value = 'bilinear';
   }

   // Exposure & Tone Map: HDR only (matching basisu_image); Linear->sRGB: ALWAYS visible (LDR & HDR)
   $('exposure-ctl').hidden = !isHDR;
   $('tonemap-ctl').hidden = !isHDR;

   // Background picker active when RGBA channel mode is selected
   const showBg = (state.channel === 0);
   $('bg-controls').hidden = !showBg;
   $('inp-bg-color').hidden = !(showBg && state.bgMode === 'color');

   $('stage-hud').hidden = !is3D;
   if (is3D) updateStageHud3D();
}

function updateStageHud3D() {
   if (state.viewMode !== '3d') return;
   const h = state.handle;
   const c = state.cam;
   const totalLvls = h ? h.getNumLevels(state.layerIndex, 0) : 0;
   const normYaw = ((((c.yaw % 360) + 540) % 360) - 180);
   const gpuDeb = !!(state.deblockState && state.deblockState.gpuActive && !state.texCpuDeblocked);
   const visTag = (gpuDeb && state.deblockVis !== 0)
      ? (state.deblockVis === 3 ? ' | Split' : state.deblockVis === 2 ? ' | Delta ×8' : ' | Edges')
      : '';
   const mip0Tag = (state.forceMip0 && state.uploadedLevels > 1) ? ' [MAX_LOD=0]' : '';
   const lines = [
      '3D ' + state.mesh3D.toUpperCase() + (h && h.isCubemap ? ' (CUBEMAP)' : '') +
      ' | Mips: ' + state.uploadedLevels + (h ? '/' + totalLvls : '') + mip0Tag +
      ' | Filter: ' + state.filterMode.toUpperCase() + visTag,
      'Drag: Rotate · Wheel/Pinch: Zoom · Shift+Drag/2-Finger: Pan · WASD/Arrows · Space: Reset',
      'X:' + c.x.toFixed(2) + ' Y:' + c.y.toFixed(2) + ' Z:' + c.z.toFixed(2) +
      '  Yaw:' + normYaw.toFixed(0) + '° Pitch:' + c.pitch.toFixed(0) + '°',
   ];
   $('stage-hud').textContent = lines.join('\n');
}

// ===========================================================================
// 11. Rendering, 2D Zoom/Fit & 3D Animation Loop
// ===========================================================================
function applyCanvas2DSize() {
   if (state.viewMode !== '2d') return;
   const canvas = $('canvas');
   const dispW = Math.max(1, Math.round(state.origW * state.zoom));
   const dispH = Math.max(1, Math.round(state.origH * state.zoom));

   // Keep 2D GL backing store at native texel dimensions (clamped to GPU maxRenderbufferSize),
   // scaling visually with CSS like ktx2_studio & basisu_image: zero framebuffer reallocations on
   // pinch/zoom (prevents mobile OOM), crisp checkerboard, and exact 1:1 texel-center 2D deblocking.
   const maxBuf = (state.caps && state.caps.maxRenderbufferSize) ? Math.min(state.caps.maxRenderbufferSize, 4096) : 4096;
   let bw = Math.max(1, state.origW);
   let bh = Math.max(1, state.origH);
   if (bw > maxBuf || bh > maxBuf) {
      const s = maxBuf / Math.max(bw, bh);
      bw = Math.max(1, Math.round(bw * s));
      bh = Math.max(1, Math.round(bh * s));
   }
   if (canvas.width !== bw || canvas.height !== bh) {
      canvas.width = bw;
      canvas.height = bh;
   }
   canvas.style.width = dispW + 'px';
   canvas.style.height = dispH + 'px';
   canvas.classList.toggle('pixelated', state.filterMode === 'point');

   const pct = Math.round(state.zoom * 100);
   $('zoom-value').textContent = (state.zoom >= 1 ? Number(state.zoom.toFixed(2)) + 'x' : pct + '%');
   $('btn-fit').classList.toggle('active', state.fitMode);
   $('btn-1to1').classList.toggle('active', !state.fitMode && Math.abs(state.zoom - 1.0) < 0.01);
}

function applyFitZoom() {
   const v = $('viewer');
   const vw = Math.max(32, v.clientWidth - 16);
   const vh = Math.max(32, v.clientHeight - 16);
   const scale = Math.min(vw / Math.max(1, state.origW), vh / Math.max(1, state.origH));
   // For tiny textures/mips allow scaling up cleanly up to 4x; for huge 4K textures shrink to fit cleanly.
   state.zoom = Math.max(0.05, Math.min(4.0, scale));
   state.fitMode = true;
   syncZoomSlider();
   applyCanvas2DSize();
   v.scrollLeft = 0;
   v.scrollTop = 0;
   renderCurrent();
}

function syncZoomSlider() {
   let bestIdx = 0, bestDiff = Infinity;
   for (let i = 0; i < ZOOM_STEPS.length; i++) {
      const d = Math.abs(ZOOM_STEPS[i] - state.zoom);
      if (d < bestDiff) { bestDiff = d; bestIdx = i; }
   }
   $('rng-zoom').value = String(bestIdx);
}

function setZoom2D(newZoom, anchorClientX, anchorClientY) {
   const v = $('viewer');
   const rect = v.getBoundingClientRect();
   const oldZoom = state.zoom;
   const clamped = Math.max(0.05, Math.min(16.0, newZoom));
   state.zoom = clamped;
   state.fitMode = false;
   syncZoomSlider();

   // Preserve the exact texel under the cursor/pinch midpoint (accounting for flexbox centering)
   if (typeof anchorClientX === 'number' && typeof anchorClientY === 'number') {
      const cRect = $('canvas').getBoundingClientRect();
      const lx = anchorClientX - rect.left;
      const ly = anchorClientY - rect.top;
      const texX = (anchorClientX - cRect.left) / Math.max(oldZoom, 1e-4);
      const texY = (anchorClientY - cRect.top) / Math.max(oldZoom, 1e-4);
      applyCanvas2DSize();
      v.scrollLeft = Math.max(0, texX * clamped - lx);
      v.scrollTop  = Math.max(0, texY * clamped - ly);
   } else {
      applyCanvas2DSize();
   }
   renderCurrent();
}

function resizeCanvas3D() {
   const v = $('viewer');
   const canvas = $('canvas');
   const dpr = Math.min(window.devicePixelRatio || 1, 2);
   const maxBuf = (state.caps && state.caps.maxRenderbufferSize) ? state.caps.maxRenderbufferSize : 4096;
   let w = Math.max(1, Math.floor(v.clientWidth * dpr));
   let h = Math.max(1, Math.floor(v.clientHeight * dpr));
   if (w > maxBuf || h > maxBuf) {
      const s = maxBuf / Math.max(w, h);
      w = Math.max(1, Math.floor(w * s));
      h = Math.max(1, Math.floor(h * s));
   }
   canvas.style.width = '100%';
   canvas.style.height = '100%';
   canvas.classList.remove('pixelated');
   if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
   }
}

function renderCurrent() {
   const r = state.renderer;
   const h = state.handle;
   const t = state.activeTarget;
   if (!r || !r.isValid() || !state.glTex || !h || !t) return;

   // Belt-and-suspenders mutual-exclusion guard: NEVER run GPU deblocking on a CPU-deblocked texture.
   const gpuDeblock = !!(state.deblockState && state.deblockState.gpuActive && !state.texCpuDeblocked);
   const splitLine = $('split-line');
   if (splitLine) {
      const showLine = gpuDeblock && state.deblockVis === 3;
      splitLine.hidden = !showLine;
      if (showLine) splitLine.style.left = (state.splitPos * 100) + '%';
   }
   const exposure = h.isHDR ? (Math.pow(2, state.exposureEV) * h.ldrHdrScale) : 1.0;
   const common = {
      tex: state.glTex,
      origW: state.origW,
      origH: state.origH,
      uploadW: state.uploadW,
      uploadH: state.uploadH,
      srcBlockW: (state.deblockState && state.deblockState.blockW) || h.blockW || 4,
      srcBlockH: (state.deblockState && state.deblockState.blockH) || h.blockH || 4,
      gpuDeblock,
      deblockVis: gpuDeblock ? state.deblockVis : 0,
      splitPos: state.splitPos,
      anisoDeblockLod: state.anisoDeblockLod,
      filterMode: state.filterMode,
      exposure,
      toneMap: h.isHDR ? state.toneMap : 0,
      lin2srgb: state.lin2srgb,
      swapRB: !!t.swapRB,
      channel: state.channel,
      bgMode: state.bgMode,
      bgRgb: state.bgRgb,
   };

   if (state.viewMode === '2d') {
      if (state.glIsCubemap) return; // Never bind a cubemap to TEXTURE_2D if a mode switch upload failed
      r.draw2D(common);
   } else {
      resizeCanvas3D();
      r.draw3D(Object.assign(common, {
         cam: state.cam,
         mesh: state.mesh3D,
         isCubemap: state.glIsCubemap,
         uploadedLevels: state.uploadedLevels,
         forceMip0: state.forceMip0 && state.uploadedLevels > 1,
      }));
      updateStageHud3D();
   }
   // Check gl.getError() on every draw (rate-limited to 10 logs per distinct error string so the log never floods).
   const glErr = r.checkGlError(state.viewMode === '3d' ? 'draw3D' : 'draw2D');
   if (glErr) reportGlError(glErr);
}

function clampCam3D() {
   // Floor spans z in [-14.4 .. +1.6] at y = -0.45: allow flying all the way in/down close to texels.
   const maxZ = (state.mesh3D === 'floor') ? 14.0 : 0.85;
   const minZ = (state.mesh3D === 'floor') ? -50.0 : -50.0;
   state.cam.z = Math.max(minZ, Math.min(maxZ, state.cam.z));
   state.cam.y = Math.max(-15.0, Math.min(15.0, state.cam.y));
   state.cam.x = Math.max(-15.0, Math.min(15.0, state.cam.x));
}

function hasHeldMoveKey3D() {
   const k = state.heldKeys;
   return !!(k['KeyW'] || k['KeyS'] || k['KeyA'] || k['KeyD'] || k['KeyQ'] || k['KeyE'] ||
      k['ArrowLeft'] || k['ArrowRight'] || k['ArrowUp'] || k['ArrowDown']);
}

function ensureLoop3D() {
   if (state.rafId) return;
   if (state.viewMode !== '3d' || document.hidden || !state.renderer || !state.renderer.isValid()) return;
   if (!state.autoSpin && !hasHeldMoveKey3D()) return;

   state.lastFrameTs = performance.now();
   const tick = (ts) => {
      if (state.viewMode !== '3d' || document.hidden || !state.renderer || !state.renderer.isValid()) {
         state.rafId = 0;
         return;
      }
      const dt = Math.min(0.1, (ts - state.lastFrameTs) / 1000.0);
      state.lastFrameTs = ts;

      let dirty = false;
      const fine = (state.heldKeys['ShiftLeft'] || state.heldKeys['ShiftRight']) ? (1 / 3) : 1;
      const zSpd = 1.8 * fine, xySpd = 0.9 * fine, rotSpd = 95.0 * fine;
      if (state.heldKeys['KeyW'])       { state.cam.z += zSpd * dt; dirty = true; }
      if (state.heldKeys['KeyS'])       { state.cam.z -= zSpd * dt; dirty = true; }
      if (state.heldKeys['ArrowLeft'])  { state.cam.x += xySpd * dt; dirty = true; }
      if (state.heldKeys['ArrowRight']) { state.cam.x -= xySpd * dt; dirty = true; }
      if (state.heldKeys['ArrowUp'])    { state.cam.y -= xySpd * dt; dirty = true; }
      if (state.heldKeys['ArrowDown'])  { state.cam.y += xySpd * dt; dirty = true; }
      if (state.heldKeys['KeyA'])       { state.cam.yaw += rotSpd * dt; dirty = true; }
      if (state.heldKeys['KeyD'])       { state.cam.yaw -= rotSpd * dt; dirty = true; }
      if (state.heldKeys['KeyQ'])       { state.cam.pitch += rotSpd * dt; dirty = true; }
      if (state.heldKeys['KeyE'])       { state.cam.pitch -= rotSpd * dt; dirty = true; }
      if (state.autoSpin && !state.dragging3D) { state.cam.yaw += 22.0 * dt; dirty = true; }

      if (dirty) {
         clampCam3D();
         renderCurrent();
      }
      if (state.autoSpin || hasHeldMoveKey3D()) {
         state.rafId = requestAnimationFrame(tick);
      } else {
         state.rafId = 0;
      }
   };
   state.rafId = requestAnimationFrame(tick);
}

function stopLoop3D() {
   if (state.rafId) {
      cancelAnimationFrame(state.rafId);
      state.rafId = 0;
   }
}

function setMesh3D(mesh) {
   const prevMesh = state.mesh3D;
   state.mesh3D = mesh;
   $('sel-mesh').value = mesh;
   if (mesh === 'floor') {
      state.cam = { x: 0, y: 0.12, z: -1.4, yaw: 0, pitch: 12 };
   } else if (prevMesh === 'floor' || state.cam.z > 0.45) {
      state.cam = { x: 0, y: 0, z: -2.0, yaw: 28, pitch: 18 };
   }
   clampCam3D();
   renderCurrent();
}

function resetViewOrCamera() {
   if (state.viewMode === '2d') {
      const v = $('viewer');
      const fits1to1 = (state.origW <= v.clientWidth - 16 && state.origH <= v.clientHeight - 16);
      if (fits1to1) {
         state.zoom = 1.0;
         state.fitMode = false;
         syncZoomSlider();
         applyCanvas2DSize();
         v.scrollLeft = 0;
         v.scrollTop = 0;
         renderCurrent();
      } else {
         applyFitZoom();
      }
   } else {
      state.cam = (state.mesh3D === 'floor')
         ? { x: 0, y: 0.12, z: -1.4, yaw: 0, pitch: 12 }
         : { x: 0, y: 0, z: -2.0, yaw: 28, pitch: 18 };
      renderCurrent();
   }
}

function activateLoadedHandle(nextHandle, displayName, uri, sampleMatchVal) {
   // Cleanly release prior WASM handle and active GPU texture/telemetry before activating the new file,
   // so if transcodeAndUpload() fails on the new file, no stale image/metrics from the prior texture remain.
   if (state.handle) {
      state.handle.close();
      state.handle = null;
   }
   releaseActiveGlTexture();
   state.activeTarget = null;
   state.deblockState = null;
   state.glIsCubemap = false;
   state.uploadedLevels = 1;
   state.gpuBytes = 0;
   state.lastTranscodeMs = 0;
   state.lastBenchSummary = '';
   state.mipDisabledWarning = '';
   state.glErrCounts.clear();
   if (state.renderer && state.renderer.isValid()) state.renderer.clear();
   if ($('split-line')) $('split-line').hidden = true;
   $('results').textContent = '';
   $('target-note').textContent = '';
   $('deblock-status').textContent = '';
   if ($('bench-result')) $('bench-result').textContent = '';

   // Keep #sel-sample in sync (or clear selection for local/custom files) so re-picking the prior sample always fires change.
   const selSample = $('sel-sample');
   if (selSample) {
      const matchVal = sampleMatchVal || uri || '';
      const hasMatch = matchVal && Array.from(selSample.options).some((o) => o.value === matchVal);
      if (hasMatch) selSample.value = matchVal;
      else selSample.selectedIndex = -1;
   }

   state.handle = nextHandle;
   state.fileName = displayName;
   state.fileBytes = nextHandle.fileBytes;
   state.loadedUri = uri || displayName;
   state.mipLevel = 0;
   state.faceIndex = 0;
   state.layerIndex = 0;
   state.origW = nextHandle.width;
   state.origH = nextHandle.height;
   state.uploadW = nextHandle.width;
   state.uploadH = nextHandle.height;

   // Auto-set Linear->sRGB matching KTX2 Studio: ON for HDR only (UNORM LDR textures are already sRGB-encoded).
   state.lin2srgb = nextHandle.isHDR;
   $('chk-lin2srgb').checked = state.lin2srgb;

   // Reset exposure on new file load
   state.exposureEV = 0;
   $('rng-exposure').value = '0';
   $('exposure-value').textContent = formatExposureLabel(0);

   // Default to Fit when texture exceeds viewer, else 1:1
   const v = $('viewer');
   state.fitMode = (nextHandle.width > v.clientWidth - 16 || nextHandle.height > v.clientHeight - 16);
   if (!state.fitMode) {
      state.zoom = 1.0;
      syncZoomSlider();
   }

   $('loaded-uri').textContent = state.loadedUri;
   $('loaded-uri').title = state.loadedUri;
   $('btn-copy-uri').disabled = !uri;

   const bpp = nextHandle.totalTexels > 0 ? ((nextHandle.fileBytes * 8.0) / nextHandle.totalTexels) : 0;
   appendLog('info', 'Opened ' + nextHandle.containerLabel + ' "' + displayName + '": ' +
      nextHandle.codecName + ' ' + nextHandle.width + '×' + nextHandle.height +
      ', ' + nextHandle.levels + ' mips, ' + nextHandle.layers + ' layers, ' + nextHandle.faces + ' faces, ' +
      formatBytes(nextHandle.fileBytes) + ' (' + bpp.toFixed(3) + ' bpp), ' +
      (nextHandle.isHDR ? 'HDR' : (nextHandle.isSRGB ? 'sRGB' : 'Linear')) +
      (nextHandle.deblockId ? (', DeblockID=' + nextHandle.deblockId) : ''));

   updateInspector();
   updateSubresourceUI();
   updateToolbarModeUI();
   transcodeAndUpload(1);
}

function loadSyntheticTexture(pattern, width, height, blockW, blockH) {
   const reqUri = 'synthetic:' + pattern + ':' + width + 'x' + height + ':' + blockW + 'x' + blockH;
   if (!state.Module) {
      state.pendingLoad = { kind: 'url', url: reqUri };
      setStageOverlay('Waiting for WASM transcoder…');
      return;
   }
   state.loadGen++;
   setErrorLine('');
   const nextHandle = openSyntheticHandle(state.Module, { pattern, width, height, blockW, blockH });
   const cw = nextHandle.width, ch = nextHandle.height, cbw = nextHandle.blockW, cbh = nextHandle.blockH;
   const uri = 'synthetic:' + nextHandle.synthOpts.pattern + ':' + cw + 'x' + ch + ':' + cbw + 'x' + cbh;
   // Sync synthetic builder controls with the generated preset (clamped values)
   if ($('sel-synth-pattern')) $('sel-synth-pattern').value = nextHandle.synthOpts.pattern;
   if ($('sel-synth-size')) {
      const szKey = cw + 'x' + ch;
      if (Array.from($('sel-synth-size').options).some((o) => o.value === szKey)) $('sel-synth-size').value = szKey;
   }
   if ($('sel-synth-block')) {
      const bkKey = cbw + 'x' + cbh;
      if (Array.from($('sel-synth-block').options).some((o) => o.value === bkKey)) $('sel-synth-block').value = bkKey;
   }
   activateLoadedHandle(nextHandle, nextHandle.codecName + ' (' + cw + '×' + ch + ')', uri, uri);
}

function parseSyntheticSpec(url) {
   // Format: synthetic:<pattern>:<W>x<H>:<BW>x<BH>
   const m = /^synthetic:(mip_checker|rb_checker|mip_solid|quant_ramp):(\d+)x(\d+):(\d+)x(\d+)$/i.exec(url.trim());
   if (!m) return null;
   return {
      pattern: m[1].toLowerCase(),
      width: parseInt(m[2], 10),
      height: parseInt(m[3], 10),
      blockW: parseInt(m[4], 10),
      blockH: parseInt(m[5], 10),
   };
}

function loadTextureBytes(arrayBuffer, displayName, uri, sampleMatchVal) {
   if (!state.Module) {
      state.pendingLoad = { kind: 'bytes', buffer: arrayBuffer, name: displayName, uri };
      setStageOverlay('Waiting for WASM transcoder…');
      appendLog('info', 'Queued "' + displayName + '" until WASM finishes loading.');
      return;
   }
   setStageOverlay('');
   const u8 = new Uint8Array(arrayBuffer);
   let nextHandle;
   try {
      nextHandle = openTextureBuffer(u8, displayName);
   } catch (e) {
      const msg = e.message || String(e);
      setErrorLine(msg);
      appendLog('err', msg);
      return;
   }
   activateLoadedHandle(nextHandle, displayName, uri, sampleMatchVal);
}

async function loadFromUrl(url, isAutoDefault) {
   if (!isAutoDefault) state.userInitiatedLoad = true;
   if (!state.Module) {
      state.pendingLoad = { kind: 'url', url };
      setStageOverlay('Waiting for WASM transcoder…');
      return;
   }
   const synth = parseSyntheticSpec(url);
   if (synth) {
      loadSyntheticTexture(synth.pattern, synth.width, synth.height, synth.blockW, synth.blockH);
      return;
   }
   const myGen = ++state.loadGen;
   setErrorLine('');
   appendLog('info', 'Fetching ' + url);
   try {
      const resp = await fetch(url);
      if (!resp.ok) throw new Error('HTTP ' + resp.status + ' fetching ' + url);
      const buf = await resp.arrayBuffer();
      if (myGen !== state.loadGen) return; // Stale request superseded by newer load
      const name = url.split('/').pop().split('?')[0] || url;
      loadTextureBytes(buf, name, new URL(url, window.location.href).href, url);
   } catch (e) {
      if (myGen !== state.loadGen) return;
      setStageOverlay('');
      const msg = e.message || String(e);
      setErrorLine(msg);
      appendLog('err', msg);
   }
}

function loadLocalFile(file) {
   if (!file) return;
   state.userInitiatedLoad = true;
   if (!state.Module) {
      state.pendingLoad = { kind: 'file', file };
      setStageOverlay('Waiting for WASM transcoder…');
      return;
   }
   const myGen = ++state.loadGen;
   setErrorLine('');
   file.arrayBuffer().then((buf) => {
      if (myGen !== state.loadGen) return;
      loadTextureBytes(buf, file.name, '', '');
   }).catch((e) => {
      if (myGen !== state.loadGen) return;
      setStageOverlay('');
      const msg = 'Failed reading local file "' + file.name + '": ' + (e.message || e);
      setErrorLine(msg);
      appendLog('err', msg);
   });
}

// ===========================================================================
// 13. Sample Catalog & Custom Asset Auto-Discovery
// ===========================================================================
function populateSampleSelect() {
   const sel = $('sel-sample');
   sel.textContent = '';

   for (const grp of BUILTIN_SAMPLES) {
      const og = document.createElement('optgroup');
      og.label = grp.group;
      for (const item of grp.items) {
         const opt = document.createElement('option');
         opt.value = item.url;
         opt.textContent = item.label;
         og.appendChild(opt);
      }
      sel.appendChild(og);
   }
}

function updateCustomAssetsOptgroup(extraCustom) {
   const sel = $('sel-sample');
   const existing = sel.querySelector('optgroup[data-custom="1"]');
   if (existing) existing.remove();
   if (!extraCustom || !extraCustom.length) return;
   const og = document.createElement('optgroup');
   og.label = 'Discovered in assets/';
   og.dataset.custom = '1';
   for (const name of extraCustom) {
      const opt = document.createElement('option');
      opt.value = 'assets/' + encodeURIComponent(name);
      opt.textContent = name;
      og.appendChild(opt);
   }
   sel.appendChild(og);
}

async function discoverCustomAssets() {
   try {
      const resp = await fetch('assets/');
      if (!resp.ok) return;
      const html = await resp.text();
      const known = new Set();
      for (const g of BUILTIN_SAMPLES) for (const it of g.items) known.add(it.url);
      const found = [];
      const re = /href="([^"?#]+\.(?:ktx2|basis|dds))"/gi;
      let m;
      while ((m = re.exec(html)) !== null) {
         // Skip nested subdirectories or parent-relative links
         const raw = m[1].replace(/^\.\//, '');
         if (raw.includes('/')) continue;
         let fname;
         try { fname = decodeURIComponent(raw); } catch (_) { continue; }
         if (!known.has('assets/' + fname) && !found.includes(fname)) found.push(fname);
      }
      if (found.length) {
         found.sort();
         updateCustomAssetsOptgroup(found);
         appendLog('info', 'Discovered ' + found.length + ' extra asset(s) in assets/');
      }
   } catch (_) {
      // Static hosts without directory listing simply skip discovery silently.
   }
}

// ===========================================================================
// 14. Pointer, Touch, Wheel, Drag-Drop & Keyboard Controls
// ===========================================================================
function setupViewerGestures() {
   const viewer = $('viewer');
   const pointers = new Map();
   let pinchDist = 0;
   let pinchMid = null;
   let lastTapTs = 0;
   let lastTapX = 0;
   let lastTapY = 0;

   viewer.addEventListener('contextmenu', (e) => {
      if (state.viewMode === '3d') e.preventDefault();
   });

   // Prevent Safari/iPadOS proprietary page-zoom gestures inside the viewer canvas
   for (const evName of ['gesturestart', 'gesturechange', 'gestureend']) {
      viewer.addEventListener(evName, (e) => e.preventDefault(), { passive: false });
   }

   viewer.addEventListener('pointerdown', (e) => {
      if (state.viewMode === '2d') {
         if (e.button !== 0) return;
         // Do not hijack clicks on native 2D scrollbars
         const vr = viewer.getBoundingClientRect();
         if (e.clientX >= vr.left + viewer.clientWidth || e.clientY >= vr.top + viewer.clientHeight) return;
      } else if (e.button !== 0 && e.button !== 2) {
         return;
      }
      // Blur focused <input>/<select> so keyboard shortcuts work immediately after clicking the viewer
      if (document.activeElement && document.activeElement !== document.body && typeof document.activeElement.blur === 'function') {
         document.activeElement.blur();
      }
      pointers.set(e.pointerId, { x: e.clientX, y: e.clientY, startX: e.clientX, startY: e.clientY, button: e.button, type: e.pointerType });
      if (state.viewMode === '3d') state.dragging3D = true;
      pinchDist = 0;
      pinchMid = null;
      if (pointers.size > 1) lastTapTs = 0;
      viewer.classList.add('dragging');
      try { viewer.setPointerCapture(e.pointerId); } catch (_) {}

      // Double-tap in 2D mode toggles Fit <-> 1:1 (only if within 24px and not dragging)
      if (state.viewMode === '2d' && pointers.size === 1) {
         const now = performance.now();
         if (now - lastTapTs < 300 && Math.hypot(e.clientX - lastTapX, e.clientY - lastTapY) < 24) {
            if (state.fitMode) setZoom2D(1.0, e.clientX, e.clientY);
            else applyFitZoom();
            lastTapTs = 0;
         } else {
            lastTapTs = now;
            lastTapX = e.clientX;
            lastTapY = e.clientY;
         }
      }
      e.preventDefault();
   });

   viewer.addEventListener('pointermove', (e) => {
      const p = pointers.get(e.pointerId);
      if (!p) return;
      if (p.type === 'mouse' && e.buttons === 0) {
         endPointer(e);
         return;
      }
      const dx = e.clientX - p.x;
      const dy = e.clientY - p.y;
      p.x = e.clientX;
      p.y = e.clientY;
      if (Math.hypot(p.x - p.startX, p.y - p.startY) > 8) lastTapTs = 0;

      if (state.viewMode === '2d') {
         if (pointers.size === 1) {
            viewer.scrollLeft -= dx;
            viewer.scrollTop  -= dy;
         } else if (pointers.size >= 2) {
            const pts = Array.from(pointers.values());
            const dist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
            const midX = (pts[0].x + pts[1].x) * 0.5;
            const midY = (pts[0].y + pts[1].y) * 0.5;
            if (pinchDist > 8 && dist > 8) {
               const factor = dist / pinchDist;
               // Anchor zoom on prior pinchMid, then apply (mid - pinchMid) pan delta once (no double-panning).
               if (pinchMid) {
                  setZoom2D(state.zoom * factor, pinchMid.x, pinchMid.y);
                  viewer.scrollLeft -= (midX - pinchMid.x);
                  viewer.scrollTop  -= (midY - pinchMid.y);
               } else {
                  setZoom2D(state.zoom * factor, midX, midY);
               }
            }
            pinchDist = dist;
            pinchMid = { x: midX, y: midY };
         }
      } else {
         // 3D Preview Mode
         if (pointers.size === 1) {
            if (p.button === 2 || e.shiftKey) {
               state.cam.x += dx * 0.004;
               state.cam.y -= dy * 0.004;
               clampCam3D();
            } else {
               const sens = (p.type === 'touch') ? 0.32 : 0.48;
               state.cam.yaw += dx * sens;
               state.cam.pitch += dy * sens;
            }
            renderCurrent();
         } else if (pointers.size >= 2) {
            const pts = Array.from(pointers.values());
            const dist = Math.hypot(pts[0].x - pts[1].x, pts[0].y - pts[1].y);
            const midX = (pts[0].x + pts[1].x) * 0.5;
            const midY = (pts[0].y + pts[1].y) * 0.5;
            if (pinchDist > 0) {
               state.cam.z += (dist - pinchDist) * 0.01;
               if (pinchMid) {
                  state.cam.x += (midX - pinchMid.x) * 0.004;
                  state.cam.y -= (midY - pinchMid.y) * 0.004;
               }
               clampCam3D();
               renderCurrent();
            }
            pinchDist = dist;
            pinchMid = { x: midX, y: midY };
         }
      }
      e.preventDefault();
   });

   const endPointer = (e) => {
      try { viewer.releasePointerCapture(e.pointerId); } catch (_) {}
      pointers.delete(e.pointerId);
      pinchDist = 0;
      pinchMid = null;
      if (pointers.size === 0) {
         viewer.classList.remove('dragging');
         state.dragging3D = false;
      }
   };
   const clearAllPointers = () => {
      pointers.clear();
      pinchDist = 0;
      pinchMid = null;
      viewer.classList.remove('dragging');
      state.dragging3D = false;
   };
   viewer.addEventListener('pointerup', endPointer);
   viewer.addEventListener('pointercancel', endPointer);
   viewer.addEventListener('lostpointercapture', endPointer);
   window.addEventListener('blur', clearAllPointers);

   viewer.addEventListener('wheel', (e) => {
      e.preventDefault();
      // Normalize pixel/line/page wheel deltas so Mac trackpads and Windows notched wheels both feel smooth.
      let dy = e.deltaY;
      if (e.deltaMode === 1) dy *= 16;
      else if (e.deltaMode === 2) dy *= 240;
      dy = Math.max(-160, Math.min(160, dy));
      if (state.viewMode === '2d') {
         const factor = Math.pow(1.0018, -dy);
         setZoom2D(state.zoom * factor, e.clientX, e.clientY);
      } else {
         state.cam.z -= dy * 0.0028;
         clampCam3D();
         renderCurrent();
      }
   }, { passive: false });
}

function setupDragAndDrop() {
   const overlay = $('drop-overlay');
   let depth = 0;
   const resetDrop = () => { depth = 0; overlay.hidden = true; };
   window.addEventListener('dragenter', (e) => {
      if (!e.dataTransfer || !Array.from(e.dataTransfer.types).includes('Files')) return;
      depth++;
      overlay.hidden = false;
   });
   window.addEventListener('dragover', (e) => {
      if (e.dataTransfer && Array.from(e.dataTransfer.types).includes('Files')) {
         e.preventDefault();
         e.dataTransfer.dropEffect = 'copy';
      }
   });
   window.addEventListener('dragleave', () => {
      depth = Math.max(0, depth - 1);
      if (depth === 0) overlay.hidden = true;
   });
   window.addEventListener('dragend', resetDrop);
   window.addEventListener('blur', resetDrop);
   window.addEventListener('drop', (e) => {
      e.preventDefault();
      resetDrop();
      const file = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
      if (file) loadLocalFile(file);
   });
}

function clearHeldKeys() {
   state.heldKeys = Object.create(null);
}

function setupKeyboardShortcuts() {
   // Keep 3D auto-spin alive on window blur while tab remains visible (visibilitychange stops it when hidden).
   window.addEventListener('blur', () => { clearHeldKeys(); if (!state.autoSpin) stopLoop3D(); });
   window.addEventListener('focus', () => { ensureLoop3D(); });
   document.addEventListener('visibilitychange', () => {
      if (document.hidden) {
         clearHeldKeys();
         stopLoop3D();
      } else {
         ensureLoop3D();
      }
   });

   window.addEventListener('keydown', (e) => {
      if (e.ctrlKey || e.metaKey || e.altKey) return;
      const tag = (e.target && e.target.tagName) ? e.target.tagName.toLowerCase() : '';
      if (tag === 'input' || tag === 'select' || tag === 'textarea') return;
      const helpDlgEl = $('help-dialog');
      const licDlgEl = $('licenses-dialog');
      if ((helpDlgEl && (helpDlgEl.open || helpDlgEl.hasAttribute('open'))) ||
          (licDlgEl && (licDlgEl.open || licDlgEl.hasAttribute('open')))) return;

      state.heldKeys[e.code] = true;

      if (state.viewMode === '3d') {
         if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Space'].includes(e.code)) e.preventDefault();
         if (hasHeldMoveKey3D()) ensureLoop3D();
         if (e.repeat) return;
         if (e.code === 'Space') { resetViewOrCamera(); return; }
         if (e.code === 'KeyC') {
            const order = (state.handle && state.handle.isCubemap)
               ? ['cube', 'sphere', 'torus', 'teapot']
               : ['cube', 'sphere', 'torus', 'teapot', 'floor', 'quad'];
            setMesh3D(order[(order.indexOf(state.mesh3D) + 1) % order.length]);
            return;
         }
         if (e.code === 'KeyP') { setFilterMode('point'); return; }
         if (e.code === 'KeyB') { setFilterMode('bilinear'); return; }
         if (e.code === 'KeyT') {
            const hasAniso = !!(state.caps && state.caps.anisoExt);
            setFilterMode((state.filterMode === 'trilinear' && hasAniso) ? 'aniso' : 'trilinear');
            return;
         }
         if (e.code === 'Comma') { stepLayer(-1); return; }
         if (e.code === 'Period') { stepLayer(+1); return; }
         if (e.code === 'Digit1') { cycleDeblockQuick(); return; }
         if (e.code === 'Digit2') { cycleDeblockVis(); return; }
         return;
      }

      // 2D Mode shortcuts
      if (e.code === 'Space') { e.preventDefault(); resetViewOrCamera(); return; }
      if (e.repeat) return;
      switch (e.code) {
         case 'KeyF': applyFitZoom(); break;
         case 'Digit1': setZoom2D(1.0); break;
         case 'Digit2': cycleDeblockVis(); break;
         case 'Equal': case 'NumpadAdd': setZoom2D(state.zoom * 1.25); break;
         case 'Minus': case 'NumpadSubtract': setZoom2D(state.zoom / 1.25); break;
         case 'BracketLeft': stepMip(-1); break;
         case 'BracketRight': stepMip(+1); break;
         case 'Comma': stepLayer(-1); break;
         case 'Period': stepLayer(+1); break;
         case 'KeyC': setChannel(0); break;
         case 'KeyR': setChannel(2); break;
         case 'KeyG': setChannel(3); break;
         case 'KeyB': setChannel(4); break;
         case 'KeyA': setChannel(5); break;
      }
   });
   window.addEventListener('keyup', (e) => { state.heldKeys[e.code] = false; });
}

function setFilterMode(mode) {
   if (state.viewMode === '2d' && (mode === 'trilinear' || mode === 'aniso')) mode = 'bilinear';
   if (mode === 'aniso' && !(state.caps && state.caps.anisoExt)) mode = 'trilinear';
   state.filterMode = mode;
   if (state.viewMode === '3d') state.lastFilter3D = mode;
   $('sel-filter').value = mode;
   applyCanvas2DSize();
   renderCurrent();
}

function cycleDeblockVis() {
   if (!state.handle || !state.deblockState || !state.deblockState.gpuActive) return;
   const cycle = [0, 3, 2, 1];
   state.deblockVis = cycle[(cycle.indexOf(state.deblockVis) + 1) % cycle.length];
   $('sel-deblock-vis').value = String(state.deblockVis);
   updateDeblockingUI(state.deblockState);
   updateTelemetryTiles(state.targetChoice === 'auto');
   renderCurrent();
}

function setChannel(ch) {
   state.channel = ch;
   $('sel-channel').value = String(ch);
   updateToolbarModeUI();
   renderCurrent();
}

function stepMip(delta) {
   if (!state.handle || state.viewMode !== '2d') return;
   const maxLvl = state.handle.getNumLevels(state.layerIndex, state.faceIndex) - 1;
   const next = Math.max(0, Math.min(maxLvl, state.mipLevel + delta));
   if (next !== state.mipLevel) {
      state.mipLevel = next;
      transcodeAndUpload(1);
   }
}

function stepLayer(delta) {
   if (!state.handle || state.handle.layers <= 1) return;
   const next = Math.max(0, Math.min(state.handle.layers - 1, state.layerIndex + delta));
   if (next !== state.layerIndex) {
      state.layerIndex = next;
      transcodeAndUpload(1);
   }
}

function applyDeblockChangeFastOrRetranscode() {
   const h = state.handle;
   if (!h) return;
   // Fast zero-transcode path when switching GPU deblocking On/Off without changing CPU decode flags.
   if (state.glTex && state.activeTarget && !state.texCpuDeblocked && state.deblockState) {
      const nextDeb = resolveDeblockingState(h, state.activeTarget);
      if (!nextDeb.cpuActive && nextDeb.decodeFlags === state.deblockState.decodeFlags) {
         state.deblockState = nextDeb;
         const warnMsg = (state.mipDisabledWarning && nextDeb.tone === 'warn')
            ? (state.mipDisabledWarning + ' | ' + nextDeb.detail)
            : (state.mipDisabledWarning || (nextDeb.tone === 'warn' ? nextDeb.detail : ''));
         setWarnLine(warnMsg);
         updateDeblockingUI(nextDeb);
         updateTelemetryTiles(state.targetChoice === 'auto');
               renderCurrent();
         return;
      }
   }
   transcodeAndUpload(1);
}

function cycleDeblockQuick() {
   const h = state.handle;
   if (!h) return;
   const effW = (state.deblockState && state.deblockState.blockW) || h.blockW || 4;
   const effH = (state.deblockState && state.deblockState.blockH) || h.blockH || 4;
   const hasKey = !!(state.deblockState && state.deblockState.hasDeblockKey);
   const isSmallBlock = (effW * effH) < 80;
   const isLargeOnlyMode = (state.deblockMode === 'gpu_large' || state.deblockMode === 'cpu_large');
   const effectivelyOffByMode = (state.deblockMode === 'auto' && !hasKey) || (isLargeOnlyMode && isSmallBlock);
   const promoteMode = (state.viewMode === '3d' && h.isCubemap) ? 'cpu_all' : 'gpu_all';

   if (state.deblockEnabled && effectivelyOffByMode) {
      state.deblockMode = promoteMode;
      $('sel-deblock').value = promoteMode;
   } else {
      state.deblockEnabled = !state.deblockEnabled;
      $('chk-deblock').checked = state.deblockEnabled;
      if (state.deblockEnabled && effectivelyOffByMode) {
         state.deblockMode = promoteMode;
         $('sel-deblock').value = promoteMode;
      }
   }
   applyDeblockChangeFastOrRetranscode();
}

// ===========================================================================
// 15. Log Pane Drag-Resize, Help Dialog & UI Wiring
// ===========================================================================
function setupLogResizer() {
   const resizer = $('log-resizer');
   const panel = $('log-panel');
   let startY = 0, startH = 0;

   resizer.addEventListener('pointerdown', (e) => {
      startY = e.clientY;
      startH = panel.getBoundingClientRect().height;
      try { resizer.setPointerCapture(e.pointerId); } catch (_) {}
      e.preventDefault();
   });
   resizer.addEventListener('pointermove', (e) => {
      if (!startH) return;
      const nh = Math.max(48, Math.min(window.innerHeight * 0.65, startH + (startY - e.clientY)));
      panel.style.height = nh + 'px';
      if (state.viewMode === '3d') renderCurrent();
   });
   const done = (e) => {
      startH = 0;
      if (e && typeof e.pointerId === 'number') {
         try { resizer.releasePointerCapture(e.pointerId); } catch (_) {}
      }
   };
   resizer.addEventListener('pointerup', done);
   resizer.addEventListener('pointercancel', done);
   resizer.addEventListener('lostpointercapture', done);
   window.addEventListener('blur', () => { startH = 0; });
}

async function openHelpDialog() {
   clearHeldKeys();
   const dlg = $('help-dialog');
   const myGen = ++state.helpGen;
   if (typeof dlg.showModal === 'function') {
      if (!dlg.open) dlg.showModal();
   } else {
      dlg.setAttribute('open', '');
   }
   if (typeof fillUrlOptionsHelp === 'function' && state.wasmFeatures) {
      const target = $('help-url-options');
      const tmp = document.createElement('div');
      await fillUrlOptionsHelp(tmp, {
         options: ['nothreads', 'nosimd', 'nowasm64', 'nowebgl', 'debugmodule'],
         combos: [['nowasm64', 'nosimd'], ['nothreads', 'nosimd']],
         pick: async (names) => {
            const set = new Set(names);
            const cands = chooseWasmCandidates(state.wasmFeatures, {
               nothreads: set.has('nothreads'),
               nosimd: set.has('nosimd'),
               nowasm64: set.has('nowasm64'),
            });
            return (set.has('debugmodule') ? 'build_debug/' : 'build/') + cands[0].file;
         },
         loaded: state.moduleFile ? ((state.moduleIsDebug ? 'build_debug/' : 'build/') + state.moduleFile) : '',
         why: state.moduleWhy,
      });
      if (myGen === state.helpGen && dlg.open) {
         target.textContent = '';
         while (tmp.firstChild) target.appendChild(tmp.firstChild);
      }
   }
}

function wireUI() {
   // Mobile sidebar bottom-sheet toggle
   const sidebar = $('sidebar');
   const sheetToggle = $('sheet-toggle');
   const mqNarrow = window.matchMedia('(max-width: 1000px)');
   const updateSheetButton = () => {
      const open = !sidebar.classList.contains('collapsed');
      sheetToggle.setAttribute('aria-expanded', open ? 'true' : 'false');
      sheetToggle.textContent = open ? 'Hide Options & Inspector ▾' : 'Options & Inspector ▸';
   };
   const syncMobileSheet = (narrow) => {
      sidebar.classList.toggle('collapsed', narrow);
      updateSheetButton();
      if (state.handle && state.viewMode === '2d') {
         const v = $('viewer');
         if (narrow && (state.origW > v.clientWidth - 16 || state.origH > v.clientHeight - 16)) {
            applyFitZoom();
         }
      }
   };
   syncMobileSheet(mqNarrow.matches);
   if (typeof mqNarrow.addEventListener === 'function') {
      mqNarrow.addEventListener('change', (e) => syncMobileSheet(e.matches));
   }
   sheetToggle.addEventListener('click', () => {
      const opening = sidebar.classList.contains('collapsed');
      sidebar.classList.toggle('collapsed');
      updateSheetButton();
      if (opening && mqNarrow.matches && typeof sheetToggle.scrollIntoView === 'function') {
         sheetToggle.scrollIntoView({ behavior: 'smooth', block: 'start' });
      }
      if (state.viewMode === '2d' && state.fitMode) applyFitZoom();
      else if (state.viewMode === '3d') renderCurrent();
   });

   $('btn-help').addEventListener('click', openHelpDialog);
   const helpDlg = $('help-dialog');
   const closeHelpDialog = () => {
      if (typeof helpDlg.close === 'function') helpDlg.close();
      else helpDlg.removeAttribute('open');
   };
   helpDlg.addEventListener('click', (e) => { if (e.target === helpDlg) closeHelpDialog(); });
   $('btn-help-close').addEventListener('click', closeHelpDialog);

   const btnLicenses = $('btn-licenses');
   const licensesDlg = $('licenses-dialog');
   const licensesBody = $('licenses-dialog-body');
   const btnLicensesClose = $('btn-licenses-close');
   const btnLicensesCloseX = $('btn-licenses-close-x');
   if (btnLicenses && licensesDlg) {
      const closeLicensesDialog = () => {
         if (typeof licensesDlg.close === 'function') {
            if (licensesDlg.open) licensesDlg.close();
         } else {
            licensesDlg.removeAttribute('open');
            btnLicenses.focus();
         }
      };
      btnLicenses.addEventListener('click', () => {
         clearHeldKeys();
         if (typeof licensesDlg.showModal === 'function') {
            if (!licensesDlg.open) licensesDlg.showModal();
         } else {
            licensesDlg.setAttribute('open', '');
         }
         if (licensesBody) licensesBody.scrollTop = 0;
      });
      licensesDlg.addEventListener('click', (e) => {
         if (e.target === licensesDlg) closeLicensesDialog();
      });
      if (btnLicensesClose) btnLicensesClose.addEventListener('click', closeLicensesDialog);
      if (btnLicensesCloseX) btnLicensesCloseX.addEventListener('click', closeLicensesDialog);
      // Fallback Escape handling only for browsers without native showModal()
      document.addEventListener('keydown', (e) => {
         if (e.key === 'Escape' && licensesDlg.hasAttribute('open') && typeof licensesDlg.showModal !== 'function') {
            closeLicensesDialog();
         }
      });
   }

   // Source controls (reset input.value BEFORE click so iOS/Safari re-selecting the same file always fires change)
   $('btn-open').addEventListener('click', () => {
      const fi = $('file-input');
      fi.value = '';
      fi.click();
   });
   $('file-input').addEventListener('change', (e) => {
      if (e.target.files && e.target.files[0]) loadLocalFile(e.target.files[0]);
      e.target.value = '';
   });
   $('sel-sample').addEventListener('change', (e) => {
      if (e.target.value) loadFromUrl(e.target.value);
   });
   $('btn-load-url').addEventListener('click', () => {
      const u = $('inp-url').value.trim();
      if (u) loadFromUrl(u);
   });
   $('inp-url').addEventListener('keydown', (e) => {
      if (e.key === 'Enter') $('btn-load-url').click();
   });
   $('btn-copy-uri').addEventListener('click', (e) => {
      copyTextToClipboard(state.loadedUri, e.currentTarget, 'URI');
   });

   // Synthetic 32bpp RGBA8 diagnostic texture generator
   const generateFromSynthUI = () => {
      const pattern = $('sel-synth-pattern').value;
      const [w, h] = $('sel-synth-size').value.split('x').map((n) => parseInt(n, 10));
      const [bw, bh] = $('sel-synth-block').value.split('x').map((n) => parseInt(n, 10));
      state.userInitiatedLoad = true;
      loadSyntheticTexture(pattern, w, h, bw, bh);
   };
   $('btn-gen-synth').addEventListener('click', generateFromSynthUI);
   for (const id of ['sel-synth-pattern', 'sel-synth-size', 'sel-synth-block']) {
      $(id).addEventListener('change', () => {
         if (state.handle && state.handle.isSynthetic) generateFromSynthUI();
      });
   }

   // Target & Deblocking
   $('sel-target').addEventListener('change', (e) => {
      state.targetChoice = e.target.value || 'auto';
      transcodeAndUpload(1);
   });
   $('chk-deblock').addEventListener('change', (e) => {
      state.deblockEnabled = e.target.checked;
      $('sel-deblock').disabled = !state.deblockEnabled;
      $('lbl-deblock-mode').classList.toggle('ctl-off', !state.deblockEnabled);
      applyDeblockChangeFastOrRetranscode();
   });
   $('sel-deblock').addEventListener('change', (e) => {
      state.deblockMode = e.target.value;
      applyDeblockChangeFastOrRetranscode();
   });
   $('sel-deblock-vis').addEventListener('change', (e) => {
      state.deblockVis = parseInt(e.target.value, 10) || 0;
      if (state.deblockState) updateDeblockingUI(state.deblockState);
      if (state.handle) updateTelemetryTiles(state.targetChoice === 'auto');
         renderCurrent();
   });
   $('rng-split').addEventListener('input', (e) => {
      const pct = Math.max(5, Math.min(95, parseInt(e.target.value, 10) || 50));
      state.splitPos = pct / 100.0;
      $('split-value').textContent = pct + '%';
      renderCurrent();
   });
   $('chk-aniso-lod').addEventListener('change', (e) => {
      state.anisoDeblockLod = e.target.checked;
         renderCurrent();
   });

   // Threads & Decode Flags
   $('chk-threads').addEventListener('change', (e) => {
      state.useThreads = e.target.checked;
      $('rng-threads').disabled = !state.useThreads;
      $('lbl-thread-count').classList.toggle('ctl-off', !state.useThreads);
      ensureJobPoolActive();
      updateThreadBadge();
      if (state.handle) transcodeAndUpload(1);
   });
   $('rng-threads').addEventListener('input', (e) => {
      state.workerCount = parseInt(e.target.value, 10);
      $('threads-value').textContent = state.workerCount + 'w (' + (state.workerCount + 1) + ' total)';
      updateThreadBadge();
   });
   $('rng-threads').addEventListener('change', () => {
      ensureJobPoolActive();
      updateThreadBadge();
      if (state.handle) transcodeAndUpload(1);
   });
   for (const id of ['chk-hq', 'chk-etc1s-hq', 'chk-no-fast-xuastc', 'chk-bc7-exact', 'chk-alpha2opaque']) {
      $(id).addEventListener('change', () => { if (state.handle) transcodeAndUpload(1); });
   }
   $('sel-ch0').addEventListener('change', (e) => {
      state.channel0 = parseInt(e.target.value, 10);
      if (state.handle) transcodeAndUpload(1);
   });
   $('sel-ch1').addEventListener('change', (e) => {
      state.channel1 = parseInt(e.target.value, 10);
      if (state.handle) transcodeAndUpload(1);
   });
   $('btn-ch-reset').addEventListener('click', () => {
      state.channel0 = -1;
      state.channel1 = -1;
      $('sel-ch0').value = '-1';
      $('sel-ch1').value = '-1';
      if (state.handle) transcodeAndUpload(1);
   });
   $('btn-retranscode').addEventListener('click', () => { if (state.handle) transcodeAndUpload(1); });
   $('btn-bench').addEventListener('click', () => { if (state.handle) transcodeAndUpload(5); });

   // View Mode Switcher (2D Texture <-> 3D Preview)
   const switchMode = (mode) => {
      if (state.viewMode === mode) return;
      clearHeldKeys();
      state.viewMode = mode;
      if (mode === '3d') {
         const restore = (state.filterMode === 'point') ? 'point' : state.lastFilter3D;
         state.filterMode = (restore === 'aniso' && !(state.caps && state.caps.anisoExt)) ? 'trilinear' : restore;
         $('sel-filter').value = state.filterMode;
         updateToolbarModeUI();
         ensureLoop3D();
      } else {
         stopLoop3D();
         state.dragging3D = false;
         if (state.filterMode === 'trilinear' || state.filterMode === 'aniso') {
            state.filterMode = 'bilinear';
            $('sel-filter').value = 'bilinear';
         }
         updateToolbarModeUI();
      }
      if (state.handle) transcodeAndUpload(1);
   };
   $('btn-mode-2d').addEventListener('click', () => switchMode('2d'));
   $('btn-mode-3d').addEventListener('click', () => switchMode('3d'));

   // 2D Zoom controls
   $('btn-fit').addEventListener('click', () => applyFitZoom());
   $('btn-1to1').addEventListener('click', () => setZoom2D(1.0));
   $('rng-zoom').addEventListener('input', (e) => {
      const idx = parseInt(e.target.value, 10);
      setZoom2D(ZOOM_STEPS[idx] || 1.0);
   });

   // 3D Mesh & Auto-spin
   $('sel-mesh').addEventListener('change', (e) => setMesh3D(e.target.value));
   $('chk-spin').addEventListener('change', (e) => {
      state.autoSpin = e.target.checked;
      if (state.autoSpin) ensureLoop3D();
      else if (!hasHeldMoveKey3D()) stopLoop3D();
   });
   $('chk-force-mip0').addEventListener('change', (e) => {
      state.forceMip0 = e.target.checked;
      if (state.handle) {
         updateSubresourceUI();
         updateTelemetryTiles(state.targetChoice === 'auto');
      }
         renderCurrent();
   });

   // Filter, Channel, BG, Linear->sRGB, Exposure, Tone Map
   $('sel-filter').addEventListener('change', (e) => setFilterMode(e.target.value));
   $('sel-channel').addEventListener('change', (e) => setChannel(parseInt(e.target.value, 10)));
   $('sel-bg').addEventListener('change', (e) => {
      state.bgMode = e.target.value;
      updateToolbarModeUI();
      renderCurrent();
   });
   $('inp-bg-color').addEventListener('input', (e) => {
      state.bgRgb = hexToRgb01(e.target.value);
      renderCurrent();
   });
   $('chk-lin2srgb').addEventListener('change', (e) => {
      state.lin2srgb = e.target.checked;
      renderCurrent();
   });
   $('rng-exposure').addEventListener('input', (e) => {
      state.exposureEV = parseFloat(e.target.value);
      $('exposure-value').textContent = formatExposureLabel(state.exposureEV);
      renderCurrent();
   });
   $('sel-tonemap').addEventListener('change', (e) => {
      state.toneMap = parseInt(e.target.value, 10);
      renderCurrent();
   });
   $('btn-reset-view').addEventListener('click', resetViewOrCamera);

   // Subresource controls (Mip, Cubemap Face, Array Layer / Image)
   $('sel-mip').addEventListener('change', (e) => {
      state.mipLevel = parseInt(e.target.value, 10) || 0;
      transcodeAndUpload(1);
   });
   $('face-btns').addEventListener('click', (e) => {
      const btn = e.target.closest('button[data-face]');
      if (!btn) return;
      state.faceIndex = parseInt(btn.dataset.face, 10) || 0;
      transcodeAndUpload(1);
   });
   const setLayer = (v) => {
      if (!state.handle) return;
      if (!Number.isFinite(v)) {
         $('inp-layer-num').value = String(state.layerIndex);
         return;
      }
      const clamped = Math.max(0, Math.min(state.handle.layers - 1, v | 0));
      if (clamped !== state.layerIndex) {
         state.layerIndex = clamped;
         transcodeAndUpload(1);
      } else {
         $('rng-layer').value = String(clamped);
         $('inp-layer-num').value = String(clamped);
      }
   };
   $('rng-layer').addEventListener('input', (e) => setLayer(parseInt(e.target.value, 10)));
   $('inp-layer-num').addEventListener('change', (e) => setLayer(parseInt(e.target.value, 10)));
   $('btn-layer-prev').addEventListener('click', () => stepLayer(-1));
   $('btn-layer-next').addEventListener('click', () => stepLayer(+1));

   // Log pane controls
   $('btn-toggle-log').addEventListener('click', () => setLogOpen(!state.logOpen));
   $('btn-log-hide').addEventListener('click', () => setLogOpen(false));
   $('btn-log-clear').addEventListener('click', () => {
      state.logs = [];
      $('log-panel').textContent = '';
      $('log-count').textContent = '(0)';
   });
   $('btn-log-copy').addEventListener('click', (e) => {
      const txt = state.logs.map((ev) => '[' + ev.ts + '] [' + ev.level.toUpperCase() + '] ' + ev.msg).join('\n');
      copyTextToClipboard(txt, e.currentTarget, 'log');
   });

   let resizeRaf = 0;
   const onViewerResize = () => {
      if (resizeRaf) return;
      resizeRaf = requestAnimationFrame(() => {
         resizeRaf = 0;
         if (state.viewMode === '2d' && state.fitMode && state.handle) applyFitZoom();
         else if (state.viewMode === '3d') renderCurrent();
      });
   };
   window.addEventListener('resize', onViewerResize);
   if (typeof ResizeObserver === 'function') {
      new ResizeObserver(onViewerResize).observe($('viewer'));
   }
}

// ===========================================================================
// 16. Bootstrap
// ===========================================================================
function syncDomFromState() {
   // Explicitly synchronize EVERY stateful control on boot so Safari/Firefox soft-reload
   // form caching can never desync checkboxes/selects/ranges from JS state.
   $('chk-hq').checked = false;
   $('chk-etc1s-hq').checked = true;
   $('chk-no-fast-xuastc').checked = false;
   $('chk-bc7-exact').checked = false;
   $('chk-alpha2opaque').checked = false;
   $('sel-ch0').value = String(state.channel0);
   $('sel-ch1').value = String(state.channel1);
   $('chk-deblock').checked = state.deblockEnabled;
   $('sel-deblock').value = state.deblockMode;
   $('sel-deblock').disabled = !state.deblockEnabled;
   $('lbl-deblock-mode').classList.toggle('ctl-off', !state.deblockEnabled);
   $('sel-deblock-vis').value = String(state.deblockVis);
   $('sel-deblock-vis').disabled = true;
   $('lbl-deblock-vis').classList.add('ctl-off');
   $('rng-split').value = String(Math.round(state.splitPos * 100));
   $('split-value').textContent = Math.round(state.splitPos * 100) + '%';
   $('lbl-split-pos').hidden = (state.deblockVis !== 3);
   $('chk-aniso-lod').checked = state.anisoDeblockLod;
   $('chk-aniso-lod').disabled = true;
   $('lbl-aniso-lod').classList.add('ctl-off');
   $('sel-synth-pattern').value = 'mip_checker';
   $('sel-synth-size').value = '512x512';
   $('sel-synth-block').value = '12x12';
   $('sel-mesh').value = state.mesh3D;
   $('chk-spin').checked = state.autoSpin;
   $('chk-force-mip0').checked = state.forceMip0;
   $('sel-filter').value = state.filterMode;
   $('sel-channel').value = String(state.channel);
   $('sel-bg').value = state.bgMode;
   $('inp-bg-color').value = '#ff00ff';
   state.bgRgb = hexToRgb01('#ff00ff');
   $('chk-lin2srgb').checked = state.lin2srgb;
   $('rng-exposure').value = String(state.exposureEV);
   $('exposure-value').textContent = formatExposureLabel(state.exposureEV);
   $('sel-tonemap').value = String(state.toneMap);
}

function initWebGL() {
   const canvas = $('canvas');
   const r = new TextureRenderer(canvas, OPT_NO_WEBGL);
   state.renderer = r;
   if (!r.isValid()) {
      const msg = r.initError || 'WebGL2 initialization failed.';
      setBanner(msg, true);
      $('badge-gpu').textContent = 'WebGL2 unavailable';
      $('badge-gpu').className = 'badge warn';
      $('webgl-info-text').textContent = msg;
      appendLog('err', msg);
      return false;
   }
   state.caps = r.caps;
   const c = r.caps;
   const exts = [];
   if (c.astcLdr) exts.push(c.astcHdr ? 'ASTC(L+H)' : 'ASTC');
   if (c.bc7) exts.push('BC7/BC6H');
   if (c.s3tc) exts.push('BC1/3');
   if (c.rgtc) exts.push('BC4/5');
   if (c.etc2) exts.push('ETC2/EAC');
   else if (c.etc1) exts.push('ETC1');
   if (c.pvrtc) exts.push('PVRTC');

   $('badge-gpu').textContent = 'WebGL2: ' + (exts.length ? exts.join(', ') : 'Uncompressed only');
   $('badge-gpu').title = c.renderer;
   $('webgl-info-text').textContent = [
      'Renderer: ' + c.renderer,
      'Vendor: ' + c.vendor,
      'Version: ' + c.version,
      'GLSL: ' + c.shadingLang,
      'Max Texture: ' + c.maxTextureSize + '  Max Cubemap: ' + c.maxCubeMapSize + '  Max Aniso: ' + c.maxAnisotropy,
      'ASTC: LDR=' + c.astcLdr + ' HDR=' + c.astcHdr + ' profiles=[' + c.astcProfiles.join(', ') + ']',
      'BPTC (BC7/BC6H): ' + c.bc7 + '  S3TC (BC1/BC3): ' + c.s3tc + '  RGTC (BC4/BC5): ' + c.rgtc,
      'ETC2/EAC: ' + c.etc2 + '  ETC1: ' + c.etc1 + '  PVRTC1: ' + c.pvrtc,
      'WebGL2 Core HDR: RGBA16F/RGB16F/RGB9_E5=true',
   ].join('\n');

   appendLog('ok', 'WebGL2 ready: ' + c.renderer + ' [' + (exts.join(', ') || 'uncompressed') + ']');

   // Context loss & recovery
   canvas.addEventListener('webglcontextlost', (e) => {
      e.preventDefault();
      stopLoop3D();
      state.glTex = null;
      state.activeTarget = null;
      state.deblockState = null;
      state.texCpuDeblocked = false;
      if ($('split-line')) $('split-line').hidden = true;
      setBanner('WebGL2 context lost — waiting for browser to restore…', true);
      appendLog('warn', 'WebGL2 context lost.');
   });
   canvas.addEventListener('webglcontextrestored', () => {
      state.glErrCounts.clear();
      appendLog('info', 'WebGL2 context restored — rebuilding shaders and re-uploading texture.');
      if (r.initResources()) {
         state.caps = r.caps;
         if (state.Module) buildTargetCatalog();
         updateToolbarModeUI();
         setBanner('');
         if (state.handle) transcodeAndUpload(1);
         if (state.viewMode === '3d') ensureLoop3D();
      } else {
         const msg = r.initError || 'WebGL2 context restored, but shader/buffer re-initialization failed.';
         setBanner(msg, true);
         appendLog('err', msg);
      }
   });
   return true;
}

async function boot() {
   window.addEventListener('error', (e) => {
      appendLog('err', 'Uncaught error: ' + (e.message || e.error || 'unknown'));
   });
   window.addEventListener('unhandledrejection', (e) => {
      const r = e.reason;
      appendLog('err', 'Unhandled rejection: ' + (r && r.message ? r.message : String(r)));
   });

   populateSampleSelect();
   wireUI();
   setupViewerGestures();
   setupDragAndDrop();
   setupKeyboardShortcuts();
   setupLogResizer();

   // Honor URL initial options & explicitly sync every control so browser soft-reload form caching never desyncs state
   if (OPT_INIT_DEBLOCK === 'off') {
      state.deblockEnabled = false;
   } else if (OPT_INIT_DEBLOCK && ['auto', 'gpu_large', 'gpu_all', 'cpu_large', 'cpu_all'].includes(OPT_INIT_DEBLOCK)) {
      state.deblockEnabled = true;
      state.deblockMode = OPT_INIT_DEBLOCK;
   } else if (OPT_INIT_DEBLOCK === 'gpu') {
      state.deblockEnabled = true;
      state.deblockMode = 'gpu_all';
   } else if (OPT_INIT_DEBLOCK === 'cpu') {
      state.deblockEnabled = true;
      state.deblockMode = 'cpu_all';
   }
   if (OPT_INIT_TARGET) state.targetChoice = OPT_INIT_TARGET;
   if (OPT_INIT_MODE === '3d') {
      state.viewMode = '3d';
      state.filterMode = 'trilinear';
   }
   syncDomFromState();
   updateToolbarModeUI();

   const glOk = initWebGL();
   try {
      await initWasmTranscoder();
   } catch (e) {
      const msg = 'Failed to initialize WASM transcoder: ' + (e.message || e);
      setBanner(msg, true);
      appendLog('err', msg);
      return;
   }

   discoverCustomAssets();
   setStageOverlay('');

   if (!glOk) return;
   updateToolbarModeUI();
   if (state.viewMode === '3d') ensureLoop3D();

   // If the user opened/dropped/selected a file while WASM was initializing, honor their request instead of the default sample.
   if (state.pendingLoad) {
      const p = state.pendingLoad;
      state.pendingLoad = null;
      if (p.kind === 'bytes') loadTextureBytes(p.buffer, p.name, p.uri);
      else if (p.kind === 'file') loadLocalFile(p.file);
      else if (p.kind === 'url') await loadFromUrl(p.url, false);
      return;
   }
   if (state.userInitiatedLoad) return;

   const startUrl = OPT_FILE || DEFAULT_SAMPLE_URL;
   const sel = $('sel-sample');
   if (Array.from(sel.options).some((o) => o.value === startUrl)) {
      sel.value = startUrl;
   }
   await loadFromUrl(startUrl, true);
}

boot();

})();
