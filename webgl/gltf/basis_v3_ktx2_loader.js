/**
 * BasisV3KTX2Loader — Reusable Basis Universal v3.0 KTX2 & .basis Loader for Three.js (WebGL2)
 * Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0
 *
 * Drop-in compatible with THREE.GLTFLoader.setKTX2Loader(loader) AND standalone loader.load(url):
 *   import { BasisV3KTX2Loader } from './basis_v3_ktx2_loader.js';
 *   const ktx2 = new BasisV3KTX2Loader()
 *      .setTranscoderPath('../transcoder/build/')
 *      .detectSupport(renderer);
 *   gltfLoader.setKTX2Loader(ktx2);
 *
 * Features:
 *   - Transcoder-only WASM footprint (zero encoder code).
 *   - Defaults to WASM32 + threads + SIMD (opt-in wasm64: true) + Safari pagehide/pageshow cleanup.
 *   - Full Basis Universal v3.0 LDR & HDR support (2D, Cubemap, and 2D Texture Array):
 *       * LDR: XUASTC LDR (4x4..12x12), XUBC7, ASTC LDR (4x4..12x12), UASTC LDR, ETC1S (HQ chroma), BC1-BC7
 *       * HDR: UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6i, BC6H -> BC6H / ASTC HDR / RGBA16F HalfFloat
 *   - Supports .KTX2 (KHR_texture_basisu) and legacy .basis via magic-byte detection.
 *   - Intelligent non-div-4 handling: rejects BC1-BC7 so ASTC/ETC2 win before RGBA32/RGBA16F.
 *   - Configurable workerLimit, anisotropy, extraDecodeFlags, channel0/channel1 (1-/2-channel),
 *     baseLevel/maxLevels, selectTarget hook, Emscripten moduleConfig/moduleFactory, and createPMREM().
 */
import * as THREE from 'three';

function isPow2(v) {
   return v > 0 && (v & (v - 1)) === 0;
}

function detectMagic(u8) {
   if (u8.byteLength >= 12 &&
       u8[0] === 0xAB && u8[1] === 0x4B && u8[2] === 0x54 && u8[3] === 0x58 &&
       u8[4] === 0x20 && u8[5] === 0x32 && u8[6] === 0x30 && u8[7] === 0xBB &&
       u8[8] === 0x0D && u8[9] === 0x0A && u8[10] === 0x1A && u8[11] === 0x0A) {
      return 'ktx2';
   }
   if (u8.byteLength >= 4 && u8[0] === 0x44 && u8[1] === 0x44 && u8[2] === 0x53 && u8[3] === 0x20) {
      return 'dds';
   }
   if (u8.byteLength >= 2 && u8[0] === 0x73 && u8[1] === 0x42) {
      return 'basis';
   }
   return null;
}

const DEPRECATED_BTF_ALIASES = new Set(['cUASTC4x4', 'cUASTC_HDR_6x6_INTERMEDIATE', 'cASTC_HDR_6x6_INTERMEDIATE']);
const BOOT_ONLY_OPTIONS = [
   'noThreads', 'noSimd', 'wasm64', 'noWasm64', 'debugModule', 'debugTranscoderPath',
   'moduleConfig', 'moduleFactory', 'wasmCandidates', 'transcoderFile', 'scriptNonce',
   'autoPageHideCleanup', 'startupTimeoutMs',
];

function reverseEnumName(enumObj, val) {
   if (!enumObj) return String(val);
   let fallback = null;
   for (const k of Object.keys(enumObj)) {
      if (enumObj[k] && enumObj[k].value === val) {
         const clean = k.startsWith('c') ? k.slice(1) : k;
         if (!DEPRECATED_BTF_ALIASES.has(k)) return clean;
         fallback = clean;
      }
   }
   return fallback !== null ? fallback : String(val);
}

// Serializes script loading across concurrent loader instances sharing globalThis.BASIS
let _scriptLoadChain = Promise.resolve();
const _loadedFactories = new Map();

function loadBasisFactory(url, scriptOpts = {}) {
   const canonicalUrl = (typeof URL === 'function' && globalThis.location)
      ? new URL(url, globalThis.location.href).href
      : url;
   if (_loadedFactories.has(canonicalUrl)) return Promise.resolve(_loadedFactories.get(canonicalUrl));
   const p = _scriptLoadChain.then(() => {
      if (_loadedFactories.has(canonicalUrl)) return _loadedFactories.get(canonicalUrl);
      if (typeof document === 'undefined') {
         return Promise.reject(new Error('BasisV3KTX2Loader requires a DOM environment to load non-ESM scripts (or pass options.moduleFactory).'));
      }
      return new Promise((resolve, reject) => {
         globalThis.BASIS = undefined;
         const s = document.createElement('script');
         s.src = canonicalUrl;
         s.async = true;
         if (scriptOpts.crossOrigin) s.crossOrigin = scriptOpts.crossOrigin;
         if (scriptOpts.nonce) s.nonce = scriptOpts.nonce;
         s.onload = () => {
            if (typeof globalThis.BASIS !== 'function') {
               s.remove();
               reject(new Error('BASIS factory missing in ' + canonicalUrl));
               return;
            }
            const factory = globalThis.BASIS;
            _loadedFactories.set(canonicalUrl, factory);
            resolve(factory);
         };
         s.onerror = () => {
            s.remove();
            reject(new Error('Failed to load ' + canonicalUrl));
         };
         document.head.appendChild(s);
      });
   });
   _scriptLoadChain = p.catch(() => {});
   return p;
}

async function detectWasmFeaturesSafe() {
   const coi = !!globalThis.crossOriginIsolated;
   let threads = false;
   let simd = false;
   let memory64 = false;
   try {
      if (typeof SharedArrayBuffer === 'function' && coi) {
         const mem = new WebAssembly.Memory({ initial: 1, maximum: 1, shared: true });
         threads = (mem.buffer instanceof SharedArrayBuffer);
      }
   } catch (_) {}
   try {
      // Normative W3C WebAssembly 2.0 binary encoding (§5.4.5):
      // (module (func (v128.const i8x16 0..0) (i8x16.all_true) (drop)))
      //   0xFD 0x0C = v128.const + 16 zero immediate bytes; 0xFD 0x63 = i8x16.all_true; 0x1A = drop; 0x0B = end.
      simd = WebAssembly.validate(new Uint8Array([
         0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, // magic + v1
         0x01, 0x04, 0x01, 0x60, 0x00, 0x00,             // type section: 1 func () -> ()
         0x03, 0x02, 0x01, 0x00,                         // func section: func 0 uses type 0
         0x0A, 0x19, 0x01, 0x17, 0x00,                   // code section: 1 body (23 bytes, 0 locals)
         0xFD, 0x0C, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // v128.const 0
         0xFD, 0x63,                                     // i8x16.all_true
         0x1A, 0x0B,                                     // drop, end
      ]));
   } catch (_) {}
   try {
      // Normative W3C Memory64 Proposal binary encoding (§5.3.7 limits flag 0x04 = i64 min-only):
      // (module (memory i64 1))
      memory64 = WebAssembly.validate(new Uint8Array([
         0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, // magic + v1
         0x05, 0x03, 0x01, 0x04, 0x01,                   // memory section: 1 memory, flag=0x04 (i64), min=1
      ]));
   } catch (_) {}
   return { threads, simd, memory64, coi };
}

function parseWorkerLimit(val) {
   if (typeof val === 'number') {
      return (Number.isFinite(val) && val >= 0) ? Math.floor(val) : null;
   }
   if (typeof val === 'string') {
      const s = val.trim();
      if (!s) return null;
      const n = Number(s);
      return (Number.isFinite(n) && n >= 0) ? Math.floor(n) : null;
   }
   return null;
}

function normalizeWorkerLimit(val, fallback = 7) {
   const n = parseWorkerLimit(val);
   return n === null ? fallback : n;
}

export function chooseWasmCandidates(feats, opts = {}) {
   if (Array.isArray(opts.wasmCandidates) && opts.wasmCandidates.length > 0) {
      return opts.wasmCandidates.slice();
   }
   if (typeof opts.transcoderFile === 'string' && opts.transcoderFile) {
      const f = opts.transcoderFile;
      return [{ file: f, threaded: f.includes('threads'), wasm64: f.includes('wasm64'), simd: f.includes('simd') }];
   }
   const wl = normalizeWorkerLimit(opts.workerLimit, 7);
   const allowThreads = !opts.noThreads && wl > 0 && feats.threads && feats.coi;
   const allowSimd    = !opts.noSimd && feats.simd;
   // Default to WASM32 + threads + SIMD (smaller download & avoids 128 MB upfront WASM64 SharedArrayBuffer).
   // Opt in to WASM64 via { wasm64: true }.
   const allowWasm64  = !!opts.wasm64 && !opts.noWasm64 && feats.memory64;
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

export class BasisV3KTX2Loader extends THREE.Loader {
   constructor(manager) {
      super(manager);
      this.transcoderPath = '../transcoder/build/';
      this.options = {
         // Boot-time WASM options
         noThreads: false,
         noSimd: false,
         wasm64: false,           // Opt-in WASM64 (default false -> WASM32 + threads + SIMD)
         noWasm64: false,         // Legacy alias; forces wasm64 off even if wasm64: true
         debugModule: false,
         debugTranscoderPath: '', // Optional explicit debug build directory
         workerLimit: 7,          // Max background WASM pthread workers (0 = single-threaded)
         moduleConfig: null,      // Optional Emscripten Module config object or (cand, url) => config
         moduleFactory: null,     // Optional pre-loaded BASIS factory function (skips <script> injection)
         wasmCandidates: null,    // Optional custom candidate list [{ file, threaded, wasm64, simd }]
         transcoderFile: '',      // Optional single explicit transcoder filename
         scriptNonce: '',         // Optional CSP nonce for injected <script> tag
         autoPageHideCleanup: true,
         startupTimeoutMs: 20000, // Post-fetch timeout (ms) for threaded WASM startup before falling back

         // Transcode / decode options
         highQuality: false,
         etc1sHQChroma: true,
         cpuDeblock: 'auto',      // 'auto' | 'force' | 'off'
         extraDecodeFlags: 0,     // Optional bitmask OR'd into basisu_decode_flags
         channel0: -1,            // Source channel override (0..3, -1 = auto) for 1- and 2-channel targets
         channel1: -1,            // Source channel override (0..3, -1 = auto) for 2-channel targets
         baseLevel: 0,            // First mip level to decode (0 = full resolution)
         maxLevels: 0,            // Max mip levels to decode (0 = all remaining levels)
         forceLdrTarget: 'auto',  // 'auto' | 'bc7' | 'astc' | 'astc4x4' | 'etc2' | 'bc1_3' | 'bc1' | 'bc2' | 'bc3' | 'bc4' | 'bc5' | 'pvrtc' | 'rgba4444' | 'rgba32'
         forceHdrTarget: 'auto',  // 'auto' | 'bc6h' | 'astc_hdr' | 'astc_hdr_4x4' | 'astc_hdr_6x6' | 'rgba16f'
         selectTarget: null,      // Optional custom hook (info, defaultTarget, ctx) => target

         // Three.js texture defaults (GLTFLoader still overrides sampler filters/wrap per material)
         anisotropy: 4,           // Clamped to [1, caps.maxAnisotropy]
         minFilter: null,         // Optional THREE.MinificationTextureFilter override
         magFilter: null,         // Optional THREE.MagnificationTextureFilter override
         wrapS: null,             // Optional THREE.Wrapping override
         wrapT: null,             // Optional THREE.Wrapping override
         colorSpace: 'auto',      // 'auto' | THREE.ColorSpace override
      };
      this.caps = null;
      this.Module = null;
      this.runtimeInfo = null;
      this._initPromise = null;
      this._disposed = false;
      this._warnedNoCaps = false;
      this._onPageHide = null;
      this._onPageShow = null;
      this.onTranscode = null; // Optional callback(telemetryInfo)
      this.onLog = null;       // Optional callback(level, msg)
   }

   _log(level, msg) {
      if (typeof this.onLog === 'function') {
         this.onLog(level, msg);
      } else if (level === 'err') {
         console.error('[BasisV3KTX2Loader]', msg);
      } else if (level === 'warn') {
         console.warn('[BasisV3KTX2Loader]', msg);
      }
   }

   setTranscoderPath(path) {
      if (!path) {
         this.transcoderPath = '';
         return this;
      }
      this.transcoderPath = path.endsWith('/') ? path : (path + '/');
      return this;
   }

   setWorkerLimit(limit) {
      const n = parseWorkerLimit(limit);
      if (n === null) {
         this._log('warn', 'setWorkerLimit() ignored invalid value: ' + String(limit));
         return this;
      }
      this.options.workerLimit = n;
      if (this.Module && this.runtimeInfo) {
         if (this.runtimeInfo.poolMax > 0 && typeof this.Module.setGlobalJobPoolThreads === 'function') {
            const hc = (typeof navigator !== 'undefined' && navigator.hardwareConcurrency) || 4;
            const requested = (n > 0) ? Math.min(this.runtimeInfo.poolMax, Math.max(1, hc - 1), n) : 0;
            const ok = this.Module.setGlobalJobPoolThreads(requested);
            const actual = (typeof this.Module.getGlobalJobPoolThreads === 'function')
               ? this.Module.getGlobalJobPoolThreads()
               : (ok ? requested : this.runtimeInfo.workers);
            if (ok === false) {
               this._log('warn', 'setGlobalJobPoolThreads(' + requested + ') was refused (pool busy); active workers=' + actual);
            }
            this.runtimeInfo.workers = actual;
            this.runtimeInfo.threaded = actual > 0;
         } else if (n > 0) {
            this._log('warn', 'setWorkerLimit(' + n + ') has no effect because the transcoder was initialized single-threaded.');
         }
      }
      return this;
   }

   setOptions(opts) {
      if (!opts) return this;
      if (this.Module || this._initPromise) {
         for (const k of BOOT_ONLY_OPTIONS) {
            if (opts[k] !== undefined && opts[k] !== this.options[k]) {
               this._log('warn', 'Option "' + k + '" is a boot-time setting and has no effect after init() has started.');
            }
         }
      }
      const { workerLimit, ...rest } = opts;
      Object.assign(this.options, rest);
      if (workerLimit !== undefined) this.setWorkerLimit(workerLimit);
      return this;
   }

   detectSupport(rendererOrContext) {
      const gl = (rendererOrContext && typeof rendererOrContext.getContext === 'function')
         ? rendererOrContext.getContext()
         : rendererOrContext;
      if (!gl || typeof gl.getExtension !== 'function') {
         throw new Error('BasisV3KTX2Loader.detectSupport() expects a THREE.WebGLRenderer or WebGL2RenderingContext.');
      }
      const astcExt = gl.getExtension('WEBGL_compressed_texture_astc');
      let astcHdr = false;
      if (astcExt && typeof astcExt.getSupportedProfiles === 'function') {
         try { astcHdr = (astcExt.getSupportedProfiles() || []).includes('hdr'); } catch (_) {}
      }
      const bptcExt = gl.getExtension('EXT_texture_compression_bptc');
      const rgtcExt = gl.getExtension('EXT_texture_compression_rgtc');
      const s3tcExt = gl.getExtension('WEBGL_compressed_texture_s3tc');
      const s3tcSrgbExt = gl.getExtension('WEBGL_compressed_texture_s3tc_srgb');
      const etc2Ext = gl.getExtension('WEBGL_compressed_texture_etc');
      const pvrtcExt = gl.getExtension('WEBGL_compressed_texture_pvrtc') ||
                       gl.getExtension('WEBKIT_WEBGL_compressed_texture_pvrtc');
      const anisoExt = gl.getExtension('EXT_texture_filter_anisotropic') ||
                       gl.getExtension('WEBKIT_EXT_texture_filter_anisotropic');
      const maxTextureSize = gl.getParameter(gl.MAX_TEXTURE_SIZE) || 4096;

      this.caps = {
         astcLdr: !!astcExt,
         astcHdr,
         bc7: !!bptcExt,
         bc6h: !!bptcExt,
         rgtc: !!rgtcExt,
         s3tc: !!s3tcExt,
         s3tcSrgb: !!s3tcSrgbExt,
         etc2: !!etc2Ext,
         pvrtc: !!pvrtcExt,
         maxAnisotropy: anisoExt ? (gl.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) || 1) : 1,
         maxTextureSize,
      };
      this._warnedNoCaps = false;
      return this;
   }

   init() {
      if (this._disposed) return Promise.reject(new Error('BasisV3KTX2Loader has been disposed.'));
      if (this.Module) return Promise.resolve(this.Module);
      if (this._initPromise) return this._initPromise;
      this._initPromise = this._bootWasm().catch((err) => {
         this._initPromise = null;
         throw err;
      });
      return this._initPromise;
   }

   async _bootWasm() {
      const bootOpts = Object.assign({}, this.options);
      const feats = await detectWasmFeaturesSafe();
      if (this._disposed) throw new Error('BasisV3KTX2Loader was disposed during initialization.');

      const baseCandidates = bootOpts.moduleFactory
         ? [{
            file: bootOpts.transcoderFile || 'custom_module_factory',
            threaded: !bootOpts.noThreads && normalizeWorkerLimit(bootOpts.workerLimit, 7) > 0 && feats.threads && feats.coi,
            wasm64: !!bootOpts.wasm64 && !bootOpts.noWasm64,
            simd: !bootOpts.noSimd,
         }]
         : chooseWasmCandidates(feats, bootOpts);

      let dbgDir = null;
      const attempts = [];
      if (bootOpts.debugModule && typeof bootOpts.moduleFactory !== 'function') {
         if (bootOpts.debugTranscoderPath) {
            dbgDir = bootOpts.debugTranscoderPath.endsWith('/') ? bootOpts.debugTranscoderPath : (bootOpts.debugTranscoderPath + '/');
         } else if (/(^|\/)build\/?$/.test(this.transcoderPath)) {
            dbgDir = this.transcoderPath.replace(/(^|\/)build\/?$/, '$1build_debug/');
         } else {
            this._log('warn', 'debugModule is set, but transcoderPath "' + this.transcoderPath + '" does not end in "build/"; set debugTranscoderPath explicitly.');
         }
         if (dbgDir) {
            for (const c of baseCandidates) attempts.push({ dir: dbgDir, cand: c, isDebug: true });
         }
      }
      for (const c of baseCandidates) {
         attempts.push({ dir: this.transcoderPath, cand: c, isDebug: !!(bootOpts.debugModule && typeof bootOpts.moduleFactory === 'function') });
      }

      const scriptOpts = {
         crossOrigin: (this.crossOrigin && this.crossOrigin !== 'anonymous' && this.crossOrigin !== 'use-credentials') ? 'anonymous' : this.crossOrigin,
         nonce: bootOpts.scriptNonce || '',
      };

      const startupTimeoutMs = (typeof bootOpts.startupTimeoutMs === 'number' && Number.isFinite(bootOpts.startupTimeoutMs) && bootOpts.startupTimeoutMs >= 0)
         ? bootOpts.startupTimeoutMs
         : 20000;

      let lastErr = null;
      let debugFallbackLogged = false;
      let skipThreadedInDir = null;
      for (let i = 0; i < attempts.length; i++) {
         if (this._disposed) throw new Error('BasisV3KTX2Loader was disposed during initialization.');
         const { dir, cand, isDebug } = attempts[i];
         if (skipThreadedInDir === dir && cand.threaded) continue;
         if (dbgDir && !isDebug && !debugFallbackLogged) {
            debugFallbackLogged = true;
            this._log('warn', 'Debug WASM modules in "' + dbgDir + '" were unavailable; falling back to release modules in ' + dir);
         }
         const url = dir + cand.file;
         try {
            this._log('info', 'Loading WASM transcoder: ' + url);
            const factory = typeof bootOpts.moduleFactory === 'function'
               ? bootOpts.moduleFactory
               : await loadBasisFactory(url, scriptOpts);
            if (this._disposed) throw new Error('BasisV3KTX2Loader was disposed during initialization.');

            const userCfg = (typeof bootOpts.moduleConfig === 'function')
               ? (bootOpts.moduleConfig(cand, url) || {})
               : (bootOpts.moduleConfig ? Object.assign({}, bootOpts.moduleConfig) : {});
            const userOnAbort = userCfg.onAbort;
            const userPrintErr = userCfg.printErr;
            const userOnRuntimeInit = userCfg.onRuntimeInitialized;

            // Emscripten's loadWasmModuleToWorker() never rejects factory() if a pthread worker script
            // fails to download (it only logs "worker sent an error!" via err() and hangs forever).
            // Use a mutually exclusive `winner` state so a late printErr/timer can never tear down a winning module.
            let winner = null; // null | 'factory' | 'guard'
            let workerStartupFailed = false;
            let startupTimer = null;
            let rejectStartup = null;
            const startupGuard = new Promise((_, reject) => {
               rejectStartup = reject;
            });
            let modCfg = null;
            const terminateSpawnedWorkers = (m) => {
               const tgt = m || modCfg;
               try { if (tgt && typeof tgt.setGlobalJobPoolThreads === 'function') tgt.setGlobalJobPoolThreads(0); } catch (_) {}
               try { if (tgt && tgt.PThread && typeof tgt.PThread.terminateAllThreads === 'function') tgt.PThread.terminateAllThreads(); } catch (_) {}
            };
            const armStartupTimer = (ms, label) => {
               if (startupTimer !== null) {
                  clearTimeout(startupTimer);
                  startupTimer = null;
               }
               if (winner !== null || ms <= 0) return;
               startupTimer = setTimeout(() => {
                  failStartup(new Error('WASM ' + label + ' timed out after ' + ms + ' ms (' + cand.file + ')'), true);
               }, ms);
            };
            const failStartup = (err, isWorkerFailure = false) => {
               if (winner !== null) return;
               winner = 'guard';
               if (isWorkerFailure) workerStartupFailed = true;
               if (startupTimer !== null) {
                  clearTimeout(startupTimer);
                  startupTimer = null;
               }
               terminateSpawnedWorkers();
               rejectStartup(err);
            };
            // Two-stage startup timer for threaded builds: generous outer fetch+startup cap (min 60s
            // unless caller explicitly passed a small startupTimeoutMs, in which case 2x it),
            // tightened inside preRun (after .wasm download finishes) to startupTimeoutMs (default 20s).
            if (cand.threaded && startupTimeoutMs > 0) {
               const outerMs = (startupTimeoutMs < 5000) ? (startupTimeoutMs * 2) : Math.max(startupTimeoutMs * 2, 60000);
               armStartupTimer(outerMs, 'threaded download/startup');
            }

            const rawUserPreRuns = Array.isArray(userCfg.preRun)
               ? userCfg.preRun
               : (typeof userCfg.preRun === 'function' ? [userCfg.preRun] : []);
            const userPreRuns = rawUserPreRuns.map((fn) => (
               typeof fn === 'function'
                  ? function (...fnArgs) { if (winner === 'guard') return; return fn.apply(this, fnArgs); }
                  : fn
            ));
            if (cand.threaded && startupTimeoutMs > 0) {
               const postFetchMs = startupTimeoutMs;
               userPreRuns.push(() => {
                  if (winner === null) armStartupTimer(postFetchMs, 'pthread worker startup');
               });
            }

            modCfg = Object.assign({}, userCfg, {
               preRun: userPreRuns,
               ...(typeof userOnRuntimeInit === 'function' ? {
                  onRuntimeInitialized: function (...fnArgs) {
                     if (winner === 'guard') return;
                     return userOnRuntimeInit.apply(this, fnArgs);
                  },
               } : {}),
               printErr: (text) => {
                  if (typeof userPrintErr === 'function') userPrintErr(text);
                  else if (text !== undefined) console.error(text);
                  if (winner === null && cand.threaded && typeof text === 'string' && text.indexOf('worker sent an error!') !== -1) {
                     failStartup(new Error('WASM pthread worker failed during startup: ' + text), true);
                  }
               },
               onAbort: (why) => {
                  if (winner === 'guard') return;
                  this._log('err', 'WASM aborted: ' + why);
                  if (winner === null) {
                     failStartup(new Error('WASM aborted during startup: ' + why), false);
                  }
                  if (typeof userOnAbort === 'function') userOnAbort(why);
               },
            });

            const factoryPromise = Promise.resolve().then(() => factory(modCfg)).then((resolvedMod) => {
               if (winner === null) {
                  winner = 'factory';
                  if (startupTimer !== null) {
                     clearTimeout(startupTimer);
                     startupTimer = null;
                  }
                  return resolvedMod;
               }
               // Guard already won — shut down late-resolving abandoned module's worker pool cleanly.
               terminateSpawnedWorkers(resolvedMod);
               return null;
            }, (err) => {
               if (winner === null) winner = 'guard';
               // Plug idle workers spawned synchronously in PThread.init() if createWasm() rejected (e.g. .wasm 404).
               terminateSpawnedWorkers();
               throw err;
            });
            // Prevent unhandled rejection if factoryPromise rejects after startupGuard already rejected.
            factoryPromise.catch(() => {});

            let mod;
            try {
               mod = await Promise.race([factoryPromise, startupGuard]);
            } catch (raceErr) {
               if (workerStartupFailed) skipThreadedInDir = dir;
               throw raceErr;
            } finally {
               if (startupTimer !== null) {
                  clearTimeout(startupTimer);
                  startupTimer = null;
               }
            }

            if (this._disposed) {
               try { if (typeof mod.setGlobalJobPoolThreads === 'function') mod.setGlobalJobPoolThreads(0); } catch (_) {}
               try { if (mod.PThread && typeof mod.PThread.terminateAllThreads === 'function') mod.PThread.terminateAllThreads(); } catch (_) {}
               throw new Error('BasisV3KTX2Loader was disposed during initialization.');
            }

            const threaded = cand.threaded && typeof mod.initializeBasisMT === 'function';
            const poolMax = (typeof mod.BASISU_WASM_PTHREAD_POOL_SIZE === 'number') ? mod.BASISU_WASM_PTHREAD_POOL_SIZE : 0;
            const hc = (typeof navigator !== 'undefined' && navigator.hardwareConcurrency) || 4;
            const limit = normalizeWorkerLimit(this.options.workerLimit, 7);
            let workers = 0;
            if (threaded && poolMax > 0 && limit > 0) {
               const reqWorkers = Math.min(poolMax, Math.max(1, hc - 1), limit);
               mod.initializeBasisMT(reqWorkers);
               workers = (typeof mod.getGlobalJobPoolThreads === 'function')
                  ? mod.getGlobalJobPoolThreads()
                  : reqWorkers;
            } else {
               mod.initializeBasis();
            }

            this.Module = mod;
            const flagParts = [];
            if (bootOpts.noThreads || limit === 0) flagParts.push('noThreads');
            if (bootOpts.noSimd) flagParts.push('noSimd');
            if (bootOpts.wasm64 && !bootOpts.noWasm64) flagParts.push('wasm64');
            if (isDebug) flagParts.push('debugModule');
            const firstLabel = (attempts[0].isDebug ? 'build_debug/' : '') + attempts[0].cand.file;
            const why = i > 0
               ? 'fallback after ' + firstLabel
               : (flagParts.length ? ('configured (' + flagParts.join(', ') + ')') : 'auto-selected (WASM32)');

            this.runtimeInfo = {
               file: cand.file,
               debugModule: isDebug,
               wasm64: !!cand.wasm64,
               simd: !!cand.simd,
               simdKind: (typeof mod.transcoderSIMDKind === 'function') ? mod.transcoderSIMDKind() : (cand.simd ? 'SIMD' : 'scalar'),
               threaded: threaded && workers > 0,
               workers,
               poolMax,
               features: feats,
               why,
               buildInfo: (typeof mod.getBuildInfo === 'function') ? mod.getBuildInfo() : 'basis_universal transcoder',
            };
            if (bootOpts.autoPageHideCleanup !== false) this._bindSafariCleanup();
            this._log('ok', 'Initialized ' + cand.file + ' (' + (workers ? (workers + 1) + ' threads' : '1 thread') + ') — ' + this.runtimeInfo.buildInfo);
            return mod;
         } catch (e) {
            if (this._disposed) throw e;
            lastErr = e;
            this._log('warn', 'Candidate ' + cand.file + ' failed (' + (e.message || e) + '), trying fallback...');
         }
      }
      throw lastErr || new Error('Failed to load any Basis Universal WASM transcoder module.');
   }

   _bindSafariCleanup() {
      if (this._onPageHide || typeof globalThis.addEventListener !== 'function') return;
      // WebKit bug 328618: shut down WASM pthread workers cleanly on pagehide, lazily restore on pageshow.
      this._onPageHide = () => {
         if (this.Module && this.runtimeInfo && this.runtimeInfo.threaded && typeof this.Module.setGlobalJobPoolThreads === 'function') {
            try { this.Module.setGlobalJobPoolThreads(0); } catch (_) {}
         }
      };
      this._onPageShow = (e) => {
         if (e.persisted && !this._disposed) this._ensureJobPool();
      };
      globalThis.addEventListener('pagehide', this._onPageHide);
      globalThis.addEventListener('pageshow', this._onPageShow);
   }

   _ensureJobPool() {
      if (this._disposed) return;
      const m = this.Module;
      const ri = this.runtimeInfo;
      if (!m || !ri || !ri.threaded || typeof m.setGlobalJobPoolThreads !== 'function') return;
      const cur = (typeof m.getGlobalJobPoolThreads === 'function') ? m.getGlobalJobPoolThreads() : ri.workers;
      if (cur !== ri.workers) m.setGlobalJobPoolThreads(ri.workers);
   }

   load(url, onLoad, onProgress, onError, overrideManager = null) {
      const mgr = overrideManager || this.manager;
      const loader = new THREE.FileLoader(mgr);
      loader.setResponseType('arraybuffer');
      loader.setWithCredentials(this.withCredentials);
      loader.setRequestHeader(this.requestHeader);
      // Avoid prepending this.path onto absolute or scheme-qualified URLs (blob:, data:, http:, file:, /...).
      if (this.path && !/^(?:[a-z][a-z0-9+.-]*:|\/)/i.test(url)) {
         loader.setPath(this.path);
      }
      loader.load(url, (buffer) => {
         mgr.itemStart(url);
         this.parse(
            buffer,
            (tex) => {
               mgr.itemEnd(url);
               if (onLoad) onLoad(tex);
            },
            (err) => {
               mgr.itemError(url);
               mgr.itemEnd(url);
               if (onError) onError(err);
            },
            url
         );
      }, onProgress, onError);
   }

   parseAsync(buffer, sourceName = '', overrideOpts = null) {
      return new Promise((resolve, reject) => {
         this.parse(buffer, resolve, reject, sourceName, overrideOpts);
      });
   }

   parse(buffer, onLoad, onError, sourceName = '', overrideOpts = null) {
      const opts = overrideOpts ? Object.assign({}, this.options, overrideOpts) : Object.assign({}, this.options);
      let u8;
      try {
         u8 = ArrayBuffer.isView(buffer)
            ? new Uint8Array(buffer.buffer, buffer.byteOffset, buffer.byteLength)
            : new Uint8Array(buffer);
      } catch (e) {
         this._log('err', 'Invalid buffer (' + sourceName + '): ' + (e.message || e));
         if (onError) onError(e);
         else console.error('[BasisV3KTX2Loader]', e);
         return;
      }

      this.init().then(() => {
         let tex;
         try {
            tex = this._transcodeBuffer(u8, sourceName, opts);
         } catch (e) {
            this._log('err', 'Transcode failed (' + sourceName + '): ' + (e.message || e));
            if (onError) onError(e);
            else console.error('[BasisV3KTX2Loader]', e);
            return;
         }
         // Invoke telemetry & onLoad outside transcode error catch (prevents onLoad/onTranscode throws from firing onError or duplicate itemEnd)
         if (typeof this.onTranscode === 'function' && tex && tex.userData && tex.userData.basisInfo) {
            try { this.onTranscode(tex.userData.basisInfo); } catch (e) { this._log('err', 'onTranscode callback threw: ' + (e.message || e)); }
         }
         if (onLoad) onLoad(tex);
      }, (e) => {
         if (onError) onError(e);
         else console.error('[BasisV3KTX2Loader]', e);
      });
   }

   _buildDecodeFlags(isAstcOrXuastc, opts) {
      const M = this.Module;
      const DF = M.basisu_decode_flags;
      let flags = 0;
      const activeW = (typeof M.getGlobalJobPoolThreads === 'function') ? M.getGlobalJobPoolThreads() : 0;
      const canUsePool = !!(this.runtimeInfo && this.runtimeInfo.threaded && activeW > 0);
      if (canUsePool && DF.cDecodeFlagsAllowJobPool) {
         flags |= DF.cDecodeFlagsAllowJobPool.value;
      }
      if (opts.highQuality && DF.cDecodeFlagsHighQuality) flags |= DF.cDecodeFlagsHighQuality.value;
      if (opts.etc1sHQChroma && DF.cDecodeFlagsETC1SHighQualityChromaFiltering) flags |= DF.cDecodeFlagsETC1SHighQualityChromaFiltering.value;

      // In 'auto' mode on ASTC/XUASTC, leave both deblock flags 0 so Basis Universal honors
      // DeblockFilterID > 0 while preserving lossless native ASTC 4x4 passthrough on ASTC GPUs.
      const mode = opts.cpuDeblock;
      if (mode === 'off' || !isAstcOrXuastc) {
         if (DF.cDecodeFlagsNoDeblockFiltering) flags |= DF.cDecodeFlagsNoDeblockFiltering.value;
      } else if (mode === 'force') {
         if (DF.cDecodeFlagsForceDeblockFiltering) flags |= DF.cDecodeFlagsForceDeblockFiltering.value;
      }
      if (opts.extraDecodeFlags) {
         flags |= (opts.extraDecodeFlags >>> 0);
      }
      // Strip cDecodeFlagsAllowJobPool if no global job pool is active (e.g. caller passed it in extraDecodeFlags on ST build).
      if (!canUsePool && DF.cDecodeFlagsAllowJobPool) {
         flags &= ~DF.cDecodeFlagsAllowJobPool.value;
      }
      return flags >>> 0;
   }

   _selectTarget(h, opts, baseW = h.width, baseH = h.height, levelCount = h.levels) {
      const M = this.Module;
      const TF = M.transcoder_texture_format;
      const BTF = M.basis_tex_format || {};
      const c = this.caps || {};
      const val = (k) => (TF && TF[k] !== undefined) ? TF[k].value : -1;
      const btfVal = (k) => (BTF[k] !== undefined) ? BTF[k].value : -1;
      const isDiv4 = (baseW % 4 === 0) && (baseH % 4 === 0);

      const make = (label, tf, threeFmt, compressed, family, blockW, blockH, hdr = false, type = THREE.UnsignedByteType) => ({
         label, tf, threeFmt, compressed, family, blockW, blockH, hdr, type,
      });

      const canUse = (t) => {
         if (!t || t.tf < 0 || !t.threeFmt) return false;
         // WebGL2/D3D/ANGLE requires mip 0 dimensions to be multiples of 4 for BC1-BC7 (S3TC/RGTC/BPTC).
         // Rejecting BC here lets ASTC and ETC2 (which have NO div-4 restriction!) win automatically
         // before falling back to uncompressed RGBA32/RGBA16F.
         if (t.family === 'bc' && !isDiv4) return false;
         if (t.family === 'pvrtc' && !(baseW === baseH && isPow2(baseW) && baseW >= 8)) return false;
         return h.isFormatSupported(t.tf);
      };

      const finish = (chosen) => {
         if (typeof opts.selectTarget === 'function') {
            const custom = opts.selectTarget(
               { codec: h.codec, width: baseW, height: baseH, levels: levelCount, isHDR: h.isHDR, isSRGB: h.isSRGB, hasAlpha: h.hasAlpha, blockW: h.blockW, blockH: h.blockH },
               chosen,
               { caps: c, Module: M, canUse, make, isDiv4 }
            );
            if (custom && custom.tf >= 0 && custom.threeFmt) return custom;
         }
         return chosen;
      };

      if (h.isHDR) {
         const force = opts.forceHdrTarget || 'auto';
         const bc6h = c.bc6h ? make('BC6H', val('cTFBC6H'), THREE.RGB_BPTC_UNSIGNED_Format, true, 'bc', 4, 4, true, THREE.HalfFloatType) : null;
         const astcHdr = (bw, bh) => c.astcHdr
            ? make('ASTC HDR ' + bw + '×' + bh, val('cTFASTC_HDR_' + bw + 'x' + bh + '_RGBA'), THREE['RGBA_ASTC_' + bw + 'x' + bh + '_Format'], true, 'astc', bw, bh, true, THREE.HalfFloatType)
            : null;
         const rgba16f = make('RGBA16F', val('cTFRGBA_HALF'), THREE.RGBAFormat, false, 'uncompressed', 1, 1, true, THREE.HalfFloatType);

         if (force === 'bc6h') {
            if (canUse(bc6h)) return finish(bc6h);
            this._log('warn', (bc6h && !isDiv4)
               ? 'Forced HDR target BC6H requires mip 0 divisible by 4 (got ' + baseW + '×' + baseH + '); selecting best non-BC HDR target.'
               : 'Forced HDR target BC6H is not supported on this GPU/texture; falling back to Auto.');
         } else if (force === 'astc_hdr_4x4') {
            const t = astcHdr(4, 4);
            if (canUse(t)) return finish(t);
            this._log('warn', 'Forced HDR target ASTC HDR 4×4 is not supported on this GPU/texture; falling back to Auto.');
         } else if (force === 'astc_hdr_6x6') {
            const t = astcHdr(6, 6);
            if (canUse(t)) return finish(t);
            this._log('warn', 'Forced HDR target ASTC HDR 6×6 is not supported on this GPU/texture; falling back to Auto.');
         } else if (force === 'astc_hdr') {
            const nat = astcHdr(h.blockW, h.blockH);
            if (canUse(nat)) return finish(nat);
            for (const [bw, bh] of [[6, 6], [4, 4]]) {
               const t = astcHdr(bw, bh);
               if (canUse(t)) return finish(t);
            }
            this._log('warn', 'Forced HDR target ASTC HDR is not supported on this GPU/texture; falling back to Auto.');
         } else if (force === 'rgba16f' && canUse(rgba16f)) {
            return finish(rgba16f);
         }

         const natAstc = astcHdr(h.blockW, h.blockH);
         if (h.btf === btfVal('cBC6H') && canUse(bc6h)) return finish(bc6h);
         if (canUse(natAstc)) return finish(natAstc);
         if (canUse(bc6h)) return finish(bc6h);
         for (const t of [astcHdr(6, 6), astcHdr(4, 4), rgba16f]) {
            if (canUse(t)) return finish(t);
         }
         return finish(rgba16f);
      }

      // LDR targets
      const astcLdr = (bw, bh) => {
         if (!c.astcLdr) return null;
         const enumName = (bw === 4 && bh === 4) ? 'cTFASTC_4x4_RGBA' : ('cTFASTC_LDR_' + bw + 'x' + bh + '_RGBA');
         const threeFmt = THREE['RGBA_ASTC_' + bw + 'x' + bh + '_Format'];
         return make('ASTC ' + bw + '×' + bh, val(enumName), threeFmt, true, 'astc', bw, bh);
      };
      // Gate S3TC on BOTH s3tc and s3tcSrgb because GLTFLoader forces SRGBColorSpace on albedo/emissive slots.
      const allowS3tc = c.s3tc && c.s3tcSrgb;
      // Note: Three.js r174-r179 WebGLUtils.js has an upstream typo comparing RED_RGTC1_Format against RGBA_BPTC_Format
      // (fixed upstream in r180), causing RED_RGTC1_Format (BC4) to return null -> GL_INVALID_ENUM. Disable BC4 on affected revisions.
      const threeRev = parseInt(THREE.REVISION, 10) || 0;
      const bc4SafeInThree = threeRev >= 180;
      const bc7  = c.bc7 ? make('BC7', val('cTFBC7_RGBA'), THREE.RGBA_BPTC_Format, true, 'bc', 4, 4) : null;
      const bc5  = (c.rgtc && THREE.RED_GREEN_RGTC2_Format) ? make('BC5', val('cTFBC5_RG'), THREE.RED_GREEN_RGTC2_Format, true, 'bc', 4, 4) : null;
      const bc4  = (c.rgtc && bc4SafeInThree && THREE.RED_RGTC1_Format) ? make('BC4', val('cTFBC4_R'), THREE.RED_RGTC1_Format, true, 'bc', 4, 4) : null;
      const bc3  = allowS3tc ? make('BC3', val('cTFBC3_RGBA'), THREE.RGBA_S3TC_DXT5_Format, true, 'bc', 4, 4) : null;
      const bc2  = (allowS3tc && THREE.RGBA_S3TC_DXT3_Format) ? make('BC2', val('cTFBC2_RGBA'), THREE.RGBA_S3TC_DXT3_Format, true, 'bc', 4, 4) : null;
      const bc1  = allowS3tc ? make('BC1', val('cTFBC1_RGB'), THREE.RGB_S3TC_DXT1_Format, true, 'bc', 4, 4) : null;
      const etc2Rgba = c.etc2 ? make('ETC2 RGBA', val('cTFETC2_RGBA'), THREE.RGBA_ETC2_EAC_Format, true, 'etc', 4, 4) : null;
      const etc2Rgb  = c.etc2 ? make('ETC2 RGB', val('cTFETC2_RGB'), THREE.RGB_ETC2_Format, true, 'etc', 4, 4) : null;
      const etc1 = c.etc2 ? make('ETC1', val('cTFETC1_RGB'), THREE.RGB_ETC2_Format, true, 'etc', 4, 4) : null;
      const pvrtcRgba = c.pvrtc ? make('PVRTC1 RGBA', val('cTFPVRTC1_4_RGBA'), THREE.RGBA_PVRTC_4BPPV1_Format, true, 'pvrtc', 4, 4) : null;
      const pvrtcRgb  = c.pvrtc ? make('PVRTC1 RGB', val('cTFPVRTC1_4_RGB'), THREE.RGB_PVRTC_4BPPV1_Format, true, 'pvrtc', 4, 4) : null;
      const rgba4444 = make('RGBA4444', val('cTFRGBA4444'), THREE.RGBAFormat, false, 'uncompressed', 1, 1, false, THREE.UnsignedShort4444Type);
      const rgba32 = make('RGBA32', val('cTFRGBA32'), THREE.RGBAFormat, false, 'uncompressed', 1, 1);

      const force = opts.forceLdrTarget || 'auto';
      if (force === 'bc7') {
         if (canUse(bc7)) return finish(bc7);
         this._log('warn', (bc7 && !isDiv4)
            ? 'Forced LDR target BC7 requires mip 0 divisible by 4 (got ' + baseW + '×' + baseH + '); selecting best non-BC target (ASTC/ETC2/RGBA32).'
            : 'Forced LDR target BC7 is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'bc4') {
         if (canUse(bc4)) return finish(bc4);
         this._log('warn', (!bc4SafeInThree && c.rgtc)
            ? 'Forced LDR target BC4 (RED_RGTC1_Format) is disabled on Three.js r' + threeRev + ' due to upstream WebGLUtils.js RGTC1 bug; falling back to Auto.'
            : ((bc4 && !isDiv4)
               ? 'Forced LDR target BC4 requires mip 0 divisible by 4 (got ' + baseW + '×' + baseH + '); falling back to Auto.'
               : 'Forced LDR target BC4 (RGTC1) is not supported on this GPU/texture; falling back to Auto.'));
      } else if (force === 'bc5') {
         if (canUse(bc5)) return finish(bc5);
         this._log('warn', (bc5 && !isDiv4)
            ? 'Forced LDR target BC5 requires mip 0 divisible by 4 (got ' + baseW + '×' + baseH + '); falling back to Auto.'
            : 'Forced LDR target BC5 (RGTC2) is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'astc') {
         const nat = astcLdr(h.blockW, h.blockH);
         if (canUse(nat)) return finish(nat);
         const a4 = astcLdr(4, 4);
         if (canUse(a4)) return finish(a4);
         this._log('warn', 'Forced LDR target ASTC is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'astc4x4') {
         const t = astcLdr(4, 4);
         if (canUse(t)) return finish(t);
         this._log('warn', 'Forced LDR target ASTC 4×4 is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'etc2') {
         const t = h.hasAlpha ? etc2Rgba : etc2Rgb;
         if (canUse(t)) return finish(t);
         this._log('warn', 'Forced LDR target ETC2 is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'bc1' || force === 'bc2' || force === 'bc3' || force === 'bc1_3') {
         const t = (force === 'bc1') ? bc1 : ((force === 'bc2') ? bc2 : ((force === 'bc3') ? bc3 : (h.hasAlpha ? bc3 : bc1)));
         if (canUse(t)) return finish(t);
         this._log('warn', (t && !isDiv4)
            ? 'Forced LDR target ' + force.toUpperCase() + ' requires mip 0 divisible by 4 (got ' + baseW + '×' + baseH + '); selecting best non-BC target (ASTC/ETC2/RGBA32).'
            : 'Forced LDR target ' + force.toUpperCase() + ' is not supported on this GPU/texture; falling back to Auto.');
      } else if (force === 'pvrtc') {
         const t = h.hasAlpha ? pvrtcRgba : pvrtcRgb;
         if (canUse(t)) return finish(t);
         this._log('warn', 'Forced LDR target PVRTC1 is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'rgba4444' && canUse(rgba4444)) {
         return finish(rgba4444);
      } else if (force === 'rgba32' && canUse(rgba32)) {
         return finish(rgba32);
      }

      // Auto LDR priority: native passthrough first (XUASTC/ASTC exact WxH, XUBC7/BC7 -> BC7, BC1/BC2/BC3/BC4/BC5).
      // When Force CPU deblocking is explicitly requested on non-4x4 XUASTC/ASTC, skip native WxH ASTC passthrough
      // so ASTC-only devices automatically step down to ASTC 4x4 (which supports CPU deblocking).
      if ((h.isASTCLDR || h.isXUASTC) && !(opts.cpuDeblock === 'force' && (h.blockW !== 4 || h.blockH !== 4))) {
         const nat = astcLdr(h.blockW, h.blockH);
         if (canUse(nat)) return finish(nat);
      }
      if ((h.isXUBC7 || h.btf === btfVal('cBC7')) && canUse(bc7)) return finish(bc7);
      if (h.btf === btfVal('cBC4') && canUse(bc4)) return finish(bc4);
      if (h.btf === btfVal('cBC5') && canUse(bc5)) return finish(bc5);
      if (h.btf === btfVal('cBC1') && canUse(bc1)) return finish(bc1);
      if (h.btf === btfVal('cBC2') && canUse(bc2)) return finish(bc2);
      if (h.btf === btfVal('cBC3') && canUse(bc3)) return finish(bc3);

      const ladder = h.hasAlpha
         ? [astcLdr(4, 4), bc7, bc3, etc2Rgba, pvrtcRgba, rgba32]
         : [astcLdr(4, 4), bc7, bc1, etc2Rgb, etc1, pvrtcRgb, rgba32];
      for (const t of ladder) {
         if (canUse(t)) return finish(t);
      }
      return finish(rgba32);
   }

   _openHandle(u8, sourceName) {
      const M = this.Module;
      const kind = detectMagic(u8);
      if (kind === 'dds') {
         throw new Error('.DDS files are not supported by BasisV3KTX2Loader (expected .KTX2 or .basis): ' + sourceName);
      }
      if (kind === 'ktx2') {
         const f = new M.KTX2File(u8);
         if (!f.isValid() || !f.startTranscoding()) {
            try { f.close(); f.delete(); } catch (_) {}
            throw new Error('Invalid KTX2 file: ' + sourceName);
         }
         const btf = f.getBasisTexFormat();
         const faces = typeof f.getFaces === 'function' ? Math.max(1, f.getFaces()) : 1;
         const rawLayers = typeof f.getLayers === 'function' ? Math.max(1, f.getLayers()) : 1;
         const isVideo = typeof f.isVideo === 'function' ? !!f.isVideo() : false;
         if (faces === 6 && rawLayers > 1) {
            this._log('warn', (sourceName || 'KTX2') + ' is a cubemap array (' + rawLayers + ' layers); decoding cubemap layer 0.');
         } else if (isVideo && rawLayers > 1) {
            this._log('warn', (sourceName || 'KTX2') + ' is a video texture (' + rawLayers + ' frames); decoding frame 0.');
         }
         let yUp = false;
         if (typeof f.getKeyValueSize === 'function' && typeof f.getKeyValue === 'function') {
            try {
               const sz = f.getKeyValueSize('KTXorientation');
               if (sz >= 2 && sz <= 16) {
                  const buf = new Uint8Array(sz);
                  if (f.getKeyValue('KTXorientation', buf)) {
                     const orient = String.fromCharCode(...buf).replace(/\0+$/, '');
                     if (orient.length >= 2 && orient[1] === 'u') yUp = true;
                  }
               }
            } catch (_) {}
         }
         const levels = Math.max(1, f.getLevels());
         const getLevelDims = (lvl) => {
            const i = f.getImageLevelInfo(lvl, 0, 0);
            return (i && i.origWidth > 0 && i.origHeight > 0)
               ? { w: i.origWidth, h: i.origHeight }
               : { w: Math.max(1, f.getWidth() >> lvl), h: Math.max(1, f.getHeight() >> lvl) };
         };
         let fileTotalTexels = 0;
         for (let lvl = 0; lvl < levels; lvl++) {
            const d = getLevelDims(lvl);
            fileTotalTexels += d.w * d.h * rawLayers * faces;
         }
         return {
            container: '.KTX2',
            btf,
            codec: reverseEnumName(M.basis_tex_format, btf),
            width: f.getWidth(),
            height: f.getHeight(),
            levels,
            totalLevels: levels,
            faces,
            layers: (isVideo || faces === 6) ? 1 : rawLayers,
            totalLayers: rawLayers,
            fileTotalTexels,
            isVideo,
            blockW: Math.max(1, f.getBlockWidth() || 4),
            blockH: Math.max(1, f.getBlockHeight() || 4),
            isHDR: !!f.isHDR(),
            isSRGB: !f.isHDR() && !!f.isSRGB(),
            hasAlpha: !!f.getHasAlpha(),
            yUp,
            isXUASTC: typeof f.isXUASTC_LDR === 'function' ? !!f.isXUASTC_LDR() : false,
            isASTCLDR: typeof f.isASTC_LDR === 'function' ? !!f.isASTC_LDR() : false,
            isXUBC7: typeof f.isXUBC7 === 'function' ? !!f.isXUBC7() : false,
            deblockId: typeof f.getDeblockingFilterIndex === 'function' ? f.getDeblockingFilterIndex() : 0,
            nitMult: typeof f.getLDRHDRUpconversionNitMultiplier === 'function' ? f.getLDRHDRUpconversionNitMultiplier() : 0,
            getLevelDims,
            isFormatSupported: (tf) => typeof f.isTranscodeFormatSupported === 'function' ? !!f.isTranscodeFormatSupported(tf) : !!M.isFormatSupported(tf, btf),
            willDeblock: (tf, flags) => typeof f.willDeblock === 'function' ? !!f.willDeblock(tf, flags) : false,
            getSize: (lvl, tf, layer = 0, face = 0) => f.getImageTranscodedSizeInBytes(lvl, layer, face, tf),
            transcode: (dst, lvl, tf, flags, layer = 0, face = 0, ch0 = -1, ch1 = -1) =>
               !!f.transcodeImageWithFlags(dst, lvl, layer, face, tf, flags, ch0, ch1),
            close: () => { try { f.close(); f.delete(); } catch (_) {} },
         };
      }
      if (kind === 'basis') {
         const f = new M.BasisFile(u8);
         if ((typeof f.isValid === 'function' && !f.isValid()) || !f.startTranscoding()) {
            try { f.close(); f.delete(); } catch (_) {}
            throw new Error('Invalid .basis file: ' + sourceName);
         }
         const btf = f.getBasisTexFormat();
         const numImages = typeof f.getNumImages === 'function' ? Math.max(1, f.getNumImages()) : 1;
         // Query metadata strictly through the BasisFile Embind wrapper (no raw .basis header byte parsing).
         let yUp = false;
         let texType = -1;
         let usPerFrame = 0;
         if (typeof f.getTextureType === 'function') {
            try {
               const tt = f.getTextureType();
               texType = (typeof tt === 'object' && tt !== null) ? tt.value : tt;
            } catch (_) {}
         }
         if (typeof f.getFileDesc === 'function') {
            try {
               const desc = f.getFileDesc();
               yUp = !!desc.yFlipped;
               usPerFrame = desc.usPerFrame || 0;
               if (texType < 0 && desc.texType !== undefined) {
                  texType = (typeof desc.texType === 'object' && desc.texType !== null) ? desc.texType.value : desc.texType;
               }
            } catch (_) {}
         }
         const isCubemap = (texType === 2 && numImages >= 6);
         const is2DArray = (texType === 1 && numImages > 1);
         const isVideo = (typeof f.isVideo === 'function') ? !!f.isVideo() : ((texType === 3) || (texType < 0 && usPerFrame > 0));
         if (isCubemap && (numImages % 6) !== 0) {
            this._log('warn', (sourceName || '.basis') + ' cubemap has ' + numImages + ' images (not a multiple of 6); decoding faces 0..5.');
         } else if (isCubemap && numImages > 6) {
            this._log('warn', (sourceName || '.basis') + ' is a cubemap array (' + numImages + ' faces); decoding cubemap 0 (faces 0..5).');
         } else if (isVideo && numImages > 1) {
            this._log('warn', (sourceName || '.basis') + ' is a video texture (' + numImages + ' frames); decoding frame 0.');
         } else if (!isCubemap && !is2DArray && numImages > 1) {
            this._log('warn', (sourceName || '.basis') + ' has ' + numImages + ' images; decoding image 0 only.');
         }
         const isSRGB = !f.isHDR() && (typeof f.isSRGB === 'function' ? !!f.isSRGB() : false);
         const levels = Math.max(1, f.getNumLevels(0));
         let img0Texels = 0;
         for (let lvl = 0; lvl < levels; lvl++) {
            img0Texels += f.getImageWidth(0, lvl) * f.getImageHeight(0, lvl);
         }
         let fileTotalTexels = img0Texels;
         if (numImages > 1) {
            // Video frames share identical dimensions/mips with frame 0; multiply in O(1) to avoid O(S^2) slice scans on long videos.
            if (isVideo) {
               fileTotalTexels = img0Texels * numImages;
            } else {
               fileTotalTexels = img0Texels;
               for (let img = 1; img < numImages; img++) {
                  const nl = Math.max(1, f.getNumLevels(img));
                  for (let lvl = 0; lvl < nl; lvl++) {
                     fileTotalTexels += f.getImageWidth(img, lvl) * f.getImageHeight(img, lvl);
                  }
               }
            }
         }
         const totalLayers = isCubemap ? Math.max(1, Math.floor(numImages / 6)) : numImages;
         return {
            container: '.basis',
            btf,
            codec: reverseEnumName(M.basis_tex_format, btf),
            width: f.getImageWidth(0, 0),
            height: f.getImageHeight(0, 0),
            levels,
            totalLevels: levels,
            faces: isCubemap ? 6 : 1,
            layers: is2DArray ? numImages : 1,
            totalLayers,
            fileTotalTexels,
            isVideo,
            blockW: Math.max(1, f.getBlockWidth() || 4),
            blockH: Math.max(1, f.getBlockHeight() || 4),
            isHDR: !!f.isHDR(),
            isSRGB,
            hasAlpha: !!f.getHasAlpha(),
            yUp,
            isXUASTC: !!f.isXUASTC_LDR(),
            isASTCLDR: !!f.isASTC_LDR(),
            isXUBC7: !!f.isXUBC7(),
            deblockId: typeof f.getDeblockingFilterIndex === 'function' ? f.getDeblockingFilterIndex() : 0,
            nitMult: typeof f.getLDRHDRUpconversionNitMultiplier === 'function' ? f.getLDRHDRUpconversionNitMultiplier() : 0,
            getLevelDims: (lvl, layer = 0, face = 0) => {
               const img = isCubemap ? face : layer;
               return { w: f.getImageWidth(img, lvl), h: f.getImageHeight(img, lvl) };
            },
            isFormatSupported: (tf) => (typeof f.isTranscodeFormatSupported === 'function') ? !!f.isTranscodeFormatSupported(tf) : !!M.isFormatSupported(tf, btf),
            willDeblock: (tf, flags) => typeof f.willDeblock === 'function' ? !!f.willDeblock(tf, flags) : false,
            getSize: (lvl, tf, layer = 0, face = 0) => f.getImageTranscodedSizeInBytes(isCubemap ? face : layer, lvl, tf),
            transcode: (dst, lvl, tf, flags, layer = 0, face = 0, ch0 = -1, ch1 = -1) =>
               (ch0 >= 0 || ch1 >= 0)
                  ? !!f.transcodeImageWithFlags(dst, isCubemap ? face : layer, lvl, tf, flags, ch0, ch1)
                  : !!f.transcodeImageWithFlags(dst, isCubemap ? face : layer, lvl, tf, flags),
            close: () => { try { f.close(); f.delete(); } catch (_) {} },
         };
      }
      throw new Error('Unsupported texture magic bytes in ' + sourceName + ' (expected .KTX2 or .basis).');
   }

   _transcodeBuffer(u8, sourceName, opts = this.options) {
      if (this._disposed || !this.Module) {
         throw new Error('BasisV3KTX2Loader has been disposed.');
      }
      this._ensureJobPool();
      if (!this.caps && !this._warnedNoCaps) {
         this._warnedNoCaps = true;
         this._log('warn', 'BasisV3KTX2Loader.detectSupport(renderer) was not called; falling back to uncompressed RGBA32/RGBA16F.');
      }
      const h = this._openHandle(u8, sourceName);
      try {
         const t0 = performance.now();
         const startLvl = Math.min(h.levels - 1, Math.max(0, Math.floor(Number(opts.baseLevel) || 0)));
         const maxLvls = Math.max(0, Math.floor(Number(opts.maxLevels) || 0));
         const levelCount = maxLvls > 0 ? Math.min(h.levels - startLvl, maxLvls) : (h.levels - startLvl);
         const baseDims = h.getLevelDims(startLvl);
         if (!baseDims || baseDims.w <= 0 || baseDims.h <= 0) {
            throw new Error('Invalid texture dimensions at mip ' + startLvl + ' in ' + (sourceName || h.codec));
         }

         const target = this._selectTarget(h, opts, baseDims.w, baseDims.h, levelCount);
         const isDiv4 = (baseDims.w % 4 === 0) && (baseDims.h % 4 === 0);
         const bcCapable = this.caps && (h.isHDR ? !!this.caps.bc6h : !!(this.caps.bc7 || (this.caps.s3tc && this.caps.s3tcSrgb)));
         const nativeAstcWins = h.isHDR
            ? !!(this.caps && this.caps.astcHdr)
            : !!(this.caps && this.caps.astcLdr && (h.isASTCLDR || h.isXUASTC));
         const bcWouldApply = (h.isHDR ? (opts.forceHdrTarget || 'auto') === 'auto' : (opts.forceLdrTarget || 'auto') === 'auto') && !nativeAstcWins;
         if (!isDiv4 && bcCapable && bcWouldApply && target.family !== 'bc') {
            this._log('info', (sourceName || h.codec) + ' (' + baseDims.w + '×' + baseDims.h +
               ') is not divisible by 4 for BC1–BC7; selected ' + target.label + (levelCount > 1 ? ' to preserve full mipmaps.' : '.'));
         }

         const decodeFlags = this._buildDecodeFlags(h.isASTCLDR || h.isXUASTC, opts);
         const cpuDeblocked = h.willDeblock(target.tf, decodeFlags);
         const astcPassthroughSkippedDeblock =
            (h.isASTCLDR || h.isXUASTC) && target.family === 'astc' && !cpuDeblocked &&
            (opts.cpuDeblock === 'force' || (opts.cpuDeblock === 'auto' && h.deblockId > 0));
         if (astcPassthroughSkippedDeblock) {
            this._log('info', (sourceName || h.codec) + ' → ' + target.label +
               ': native ASTC passthrough (CPU deblocking skipped; pick BC7/ASTC 4×4/RGBA32 to CPU-deblock).');
         }

         const ch0 = (opts.channel0 === undefined || opts.channel0 === null) ? -1 : opts.channel0;
         const ch1 = (opts.channel1 === undefined || opts.channel1 === null) ? -1 : opts.channel1;
         if (!Number.isInteger(ch0) || ch0 < -1 || ch0 > 3 || !Number.isInteger(ch1) || ch1 < -1 || ch1 > 3) {
            throw new Error('Invalid channel0/channel1 override (' + ch0 + ', ' + ch1 + '); expected integer in [-1, 3].');
         }

         if (!target.compressed && target.threeFmt !== THREE.RGBAFormat) {
            throw new Error('Uncompressed custom selectTarget formats must use THREE.RGBAFormat (got ' + target.label + ').');
         }
         const wrapView = (u8Buf) => {
            if (target.compressed) return u8Buf;
            if (target.type === THREE.HalfFloatType || target.type === THREE.UnsignedShort4444Type) {
               return new Uint16Array(u8Buf.buffer, u8Buf.byteOffset, u8Buf.byteLength >> 1);
            }
            return u8Buf;
         };

         let gpuBytes = 0;
         let transcodedTexels = 0;
         let tex;

         if (h.faces === 6) {
            if (typeof THREE.CompressedCubeTexture !== 'function') {
               throw new Error('Cubemap KTX2/.basis requires Three.js r155+ (THREE.CompressedCubeTexture).');
            }
            const images = [];
            for (let face = 0; face < 6; face++) {
               const faceMips = [];
               for (let i = 0; i < levelCount; i++) {
                  const lvl = startLvl + i;
                  const d = h.getLevelDims(lvl, 0, face);
                  const sz = h.getSize(lvl, target.tf, 0, face);
                  if (!sz) throw new Error('getImageTranscodedSizeInBytes returned 0 at face ' + face + ' mip ' + lvl);
                  const dst = new Uint8Array(sz);
                  if (!h.transcode(dst, lvl, target.tf, decodeFlags, 0, face, ch0, ch1)) {
                     throw new Error('Transcode failed at face ' + face + ' mip ' + lvl + ' for ' + target.label);
                  }
                  gpuBytes += sz;
                  transcodedTexels += d.w * d.h;
                  faceMips.push({ data: wrapView(dst), width: d.w, height: d.h });
               }
               const f0 = faceMips[0] || baseDims;
               images.push({ width: f0.width || baseDims.w, height: f0.height || baseDims.h, mipmaps: faceMips });
            }
            tex = new THREE.CompressedCubeTexture(images, target.threeFmt, target.type);
         } else if (h.layers > 1) {
            const mipmaps = [];
            for (let i = 0; i < levelCount; i++) {
               const lvl = startLvl + i;
               const d = h.getLevelDims(lvl, 0, 0);
               const sliceSz = h.getSize(lvl, target.tf, 0, 0);
               if (!sliceSz) throw new Error('getImageTranscodedSizeInBytes returned 0 at mip ' + lvl);
               const packed = new Uint8Array(sliceSz * h.layers);
               for (let layer = 0; layer < h.layers; layer++) {
                  const sliceView = packed.subarray(layer * sliceSz, (layer + 1) * sliceSz);
                  if (!h.transcode(sliceView, lvl, target.tf, decodeFlags, layer, 0, ch0, ch1)) {
                     throw new Error('Transcode failed at layer ' + layer + ' mip ' + lvl + ' for ' + target.label);
                  }
                  const ld = h.getLevelDims(lvl, layer, 0);
                  transcodedTexels += ld.w * ld.h;
               }
               gpuBytes += packed.byteLength;
               mipmaps.push({ data: wrapView(packed), width: d.w, height: d.h });
            }
            tex = new THREE.CompressedArrayTexture(mipmaps, baseDims.w, baseDims.h, h.layers, target.threeFmt, target.type);
         } else {
            const mipmaps = [];
            for (let i = 0; i < levelCount; i++) {
               const lvl = startLvl + i;
               const d = h.getLevelDims(lvl);
               const sz = h.getSize(lvl, target.tf, 0, 0);
               if (!sz) throw new Error('getImageTranscodedSizeInBytes returned 0 at mip ' + lvl);
               const dst = new Uint8Array(sz);
               if (!h.transcode(dst, lvl, target.tf, decodeFlags, 0, 0, ch0, ch1)) {
                  throw new Error('Transcode failed at mip ' + lvl + ' for ' + target.label);
               }
               gpuBytes += sz;
               transcodedTexels += d.w * d.h;
               mipmaps.push({ data: wrapView(dst), width: d.w, height: d.h });
            }
            // Match Three.js KTX2Loader: use CompressedTexture even for uncompressed RGBAFormat mipmaps.
            // Three.js WebGLTextures uploads isCompressedTexture+RGBAFormat via texSubImage2D with exact
            // texStorage2D(mipmaps.length) levels, preventing GLTFLoader from flipping generateMipmaps=true
            // and preventing partial-mip or SRGB8_ALPHA8 generateMipmap failures.
            tex = new THREE.CompressedTexture(mipmaps, baseDims.w, baseDims.h, target.threeFmt, target.type);
         }

         const transcodeMs = performance.now() - t0;
         tex.flipY = false;
         tex.generateMipmaps = false;
         if (!target.compressed) tex.unpackAlignment = 1;
         tex.minFilter = opts.minFilter || ((levelCount > 1) ? THREE.LinearMipmapLinearFilter : THREE.LinearFilter);
         tex.magFilter = opts.magFilter || THREE.LinearFilter;
         if (opts.wrapS !== null && opts.wrapS !== undefined) tex.wrapS = opts.wrapS;
         if (opts.wrapT !== null && opts.wrapT !== undefined) tex.wrapT = opts.wrapT;
         const reqAniso = Math.max(1, Math.floor(Number(opts.anisotropy ?? 4) || 1));
         tex.anisotropy = Math.min(reqAniso, (this.caps && this.caps.maxAnisotropy) || 1);
         // Note: THREE.NoColorSpace === '' (falsy), so check typeof === 'string' && !== 'auto'
         tex.colorSpace = (typeof opts.colorSpace === 'string' && opts.colorSpace !== 'auto')
            ? opts.colorSpace
            : (h.isHDR ? THREE.LinearSRGBColorSpace : (h.isSRGB ? THREE.SRGBColorSpace : THREE.NoColorSpace));
         if (tex.colorSpace === THREE.SRGBColorSpace &&
             (target.type === THREE.UnsignedShort4444Type || target.threeFmt === THREE.RED_GREEN_RGTC2_Format)) {
            this._log('warn', (sourceName || h.codec) + ' → ' + target.label +
               ': WebGL2 has no hardware sRGB format for ' + target.label + '; gamma decode will not occur on GPU.');
         }
         tex.needsUpdate = true;

         const info = {
            sourceName,
            container: h.container,
            codec: h.codec,
            width: baseDims.w,
            height: baseDims.h,
            levels: levelCount,
            totalLevels: h.totalLevels,
            faces: h.faces,
            layers: h.layers,
            totalLayers: h.totalLayers,
            isVideo: !!h.isVideo,
            totalTexels: h.fileTotalTexels,
            transcodedTexels,
            bitsPerPixel: h.fileTotalTexels > 0 ? (u8.byteLength * 8) / h.fileTotalTexels : 0,
            gpuBitsPerPixel: transcodedTexels > 0 ? (gpuBytes * 8) / transcodedTexels : 0,
            blockW: h.blockW,
            blockH: h.blockH,
            isHDR: h.isHDR,
            isSRGB: h.isSRGB,
            hasAlpha: h.hasAlpha,
            yUp: !!h.yUp,
            targetLabel: target.label,
            targetFormat: target.tf,
            threeFormat: target.threeFmt,
            compressed: target.compressed,
            fileBytes: u8.byteLength,
            gpuBytes,
            transcodeMs,
            threadsUsed: (() => {
               const poolBit = (this.Module && this.Module.basisu_decode_flags && this.Module.basisu_decode_flags.cDecodeFlagsAllowJobPool)
                  ? this.Module.basisu_decode_flags.cDecodeFlagsAllowJobPool.value : 0;
               if (!poolBit || !(decodeFlags & poolBit)) return 1;
               const activeW = (this.Module && typeof this.Module.getGlobalJobPoolThreads === 'function')
                  ? this.Module.getGlobalJobPoolThreads()
                  : ((this.runtimeInfo && this.runtimeInfo.threaded) ? (this.runtimeInfo.workers || 0) : 0);
               return activeW > 0 ? (activeW + 1) : 1;
            })(),
            cpuDeblocked,
            astcPassthroughSkippedDeblock,
            deblockId: h.deblockId,
            ldrHdrScale: (h.isHDR && h.nitMult > 0) ? (1.0 / h.nitMult) : 1.0,
         };
         tex.userData.basisInfo = info;
         return tex;
      } finally {
         h.close();
      }
   }

   /**
    * Builds a Three.js PMREM environment render target from an equirectangular or cubemap KTX2/.basis texture.
    * Standard KTX2 equirectangular files are stored top-down (flipY=false), whereas Three.js equirectangular
    * mapping expects row 0 at -Y (south pole); when top-down, performs a lossless GPU Y-flip pass before PMREM.
    */
   createPMREM(renderer, pmrem, tex, pmremOpts = {}) {
      const hasBasisInfo = !!(tex && tex.userData && tex.userData.basisInfo);
      const info = hasBasisInfo ? tex.userData.basisInfo : {};
      const canRenderHalfFloat =
         renderer.extensions.has('EXT_color_buffer_half_float') ||
         renderer.extensions.has('EXT_color_buffer_float');
      if (info.isHDR && !canRenderHalfFloat) {
         throw new Error('GPU WebGL2 context lacks EXT_color_buffer_half_float / EXT_color_buffer_float required for HDR PMREM.');
      }
      const outRT = pmremOpts.renderTarget;
      const setEnvColorSpace = () => {
         if (typeof pmremOpts.colorSpace === 'string') {
            tex.colorSpace = pmremOpts.colorSpace;
         } else if (hasBasisInfo) {
            tex.colorSpace = info.isHDR ? THREE.LinearSRGBColorSpace : (info.isSRGB ? THREE.SRGBColorSpace : THREE.LinearSRGBColorSpace);
         } else if (tex.colorSpace === THREE.NoColorSpace) {
            tex.colorSpace = THREE.LinearSRGBColorSpace;
         }
      };

      if (tex.isCubeTexture || info.faces === 6) {
         setEnvColorSpace();
         return outRT ? pmrem.fromCubemap(tex, outRT) : pmrem.fromCubemap(tex);
      }
      if (tex.isCompressedArrayTexture || (info.layers && info.layers > 1)) {
         throw new Error('2D array KTX2/.basis textures cannot be used as an environment map in createPMREM.');
      }

      tex.mapping = THREE.EquirectangularReflectionMapping;
      tex.wrapS = THREE.RepeatWrapping;
      tex.wrapT = THREE.ClampToEdgeWrapping;
      setEnvColorSpace();

      const shouldFlip = (pmremOpts.yFlip === true) ? true
         : ((pmremOpts.yFlip === false) ? false : !info.yUp);
      if (!shouldFlip) {
         return outRT ? pmrem.fromEquirectangular(tex, outRT) : pmrem.fromEquirectangular(tex);
      }

      const gpuMax = (renderer.capabilities && renderer.capabilities.maxTextureSize) || 4096;
      const reqMax = Number(pmremOpts.maxResolution);
      const maxDim = (Number.isFinite(reqMax) && reqMax > 0) ? Math.min(gpuMax, Math.max(64, Math.floor(reqMax))) : gpuMax;
      const srcW = Math.max(1, info.width || (tex.image && tex.image.width) || 512);
      const srcH = Math.max(1, info.height || (tex.image && tex.image.height) || 256);
      const scale = Math.min(1, maxDim / Math.max(srcW, srcH));
      const w = Math.max(1, Math.round(srcW * scale));
      const h = Math.max(1, Math.round(srcH * scale));

      const flipRT = new THREE.WebGLRenderTarget(w, h, {
         type: pmremOpts.type || (canRenderHalfFloat ? THREE.HalfFloatType : THREE.UnsignedByteType),
         format: THREE.RGBAFormat,
         wrapS: THREE.RepeatWrapping,
         wrapT: THREE.ClampToEdgeWrapping,
         minFilter: THREE.LinearFilter,
         magFilter: THREE.LinearFilter,
         generateMipmaps: false,
         depthBuffer: false,
         stencilBuffer: false,
      });
      flipRT.texture.mapping = THREE.EquirectangularReflectionMapping;
      flipRT.texture.colorSpace = THREE.LinearSRGBColorSpace;

      const geo = new THREE.PlaneGeometry(2, 2);
      const mat = new THREE.ShaderMaterial({
         uniforms: { uTex: { value: tex } },
         vertexShader: 'varying vec2 vUv; void main() { vUv = uv; gl_Position = vec4(position.xy, 0.0, 1.0); }',
         fragmentShader: 'uniform sampler2D uTex; varying vec2 vUv; void main() { gl_FragColor = vec4(texture2D(uTex, vec2(vUv.x, 1.0 - vUv.y)).rgb, 1.0); }',
         blending: THREE.NoBlending,
         depthTest: false,
         depthWrite: false,
         toneMapped: false,
      });
      const quad = new THREE.Mesh(geo, mat);
      const flipScene = new THREE.Scene();
      flipScene.add(quad);
      const flipCam = new THREE.OrthographicCamera(-1, 1, 1, -1, 0, 1);

      const prevRT = renderer.getRenderTarget();
      const prevCubeFace = typeof renderer.getActiveCubeFace === 'function' ? renderer.getActiveCubeFace() : 0;
      const prevMipLevel = typeof renderer.getActiveMipmapLevel === 'function' ? renderer.getActiveMipmapLevel() : 0;
      const prevToneMapping = renderer.toneMapping;
      const prevAutoClear = renderer.autoClear;
      const prevXrEnabled = renderer.xr ? renderer.xr.enabled : false;
      try {
         if (renderer.xr) renderer.xr.enabled = false;
         renderer.toneMapping = THREE.NoToneMapping;
         renderer.autoClear = false;
         renderer.setRenderTarget(flipRT);
         renderer.render(flipScene, flipCam);
         renderer.setRenderTarget(prevRT, prevCubeFace, prevMipLevel);
         return outRT ? pmrem.fromEquirectangular(flipRT.texture, outRT) : pmrem.fromEquirectangular(flipRT.texture);
      } finally {
         if (renderer.xr) renderer.xr.enabled = prevXrEnabled;
         renderer.toneMapping = prevToneMapping;
         renderer.autoClear = prevAutoClear;
         renderer.setRenderTarget(prevRT, prevCubeFace, prevMipLevel);
         geo.dispose();
         mat.dispose();
         flipRT.dispose();
      }
   }

   dispose() {
      this._disposed = true;
      if (this._onPageHide && typeof globalThis.removeEventListener === 'function') {
         globalThis.removeEventListener('pagehide', this._onPageHide);
         this._onPageHide = null;
      }
      if (this._onPageShow && typeof globalThis.removeEventListener === 'function') {
         globalThis.removeEventListener('pageshow', this._onPageShow);
         this._onPageShow = null;
      }
      if (this.Module && this.runtimeInfo && this.runtimeInfo.threaded && typeof this.Module.setGlobalJobPoolThreads === 'function') {
         try { this.Module.setGlobalJobPoolThreads(0); } catch (_) {}
      }
      this.Module = null;
      this._initPromise = null;
      return this;
   }
}
