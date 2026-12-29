/**
 * BasisV3ImageLoader — Reusable Three.js loader that decodes standard LDR images
 * (JPEG, RGB-JPEG, PNG, WebP, QOI, TGA, BMP, GIF, or raw RGBA32) via Basis Universal
 * v3.0 WASM `Module.ImageFile`, generates a full mipmap chain (with sRGB filtering,
 * normal-map XYZ renormalization, and optional point-sampled div-4 padding), and
 * encodes directly into GPU-compressed textures (ASTC 4×4, BC7, ETC2, BC1–5, etc.).
 *
 * Also supports `Module.HDRImage` (`parseHDR()`) for linear float/half-float HDR
 * pixel buffers → BC6H / ASTC HDR 4×4 / RGBA16F with mipmaps.
 *
 * Copyright (C) 2026 Binomial LLC.
 * Licensed under the Apache License, Version 2.0 (see LICENSE).
 *
 * Quick start (sharing an existing BasisV3KTX2Loader's WASM module & thread pool):
 *   import { BasisV3KTX2Loader } from './basis_v3_ktx2_loader.js';
 *   import { BasisV3ImageLoader } from './basis_v3_image_loader.js';
 *
 *   const ktx2Loader = new BasisV3KTX2Loader()
 *      .setTranscoderPath('../transcoder/build/')
 *      .detectSupport(renderer);
 *   const imageLoader = new BasisV3ImageLoader().shareFrom(ktx2Loader);
 *
 *   // 1. Intercept standard JPEG/PNG/WebP textures inside GLTFLoader:
 *   gltfLoader.register((parser) => imageLoader.createGLTFPlugin(parser));
 *
 *   // 2. Or load standalone images directly to GPU-compressed mipmapped textures:
 *   const albedo = await imageLoader.loadAsync('albedo.jpg', { role: 'srgb' });
 *   const normal = await imageLoader.loadAsync('normal_rgb.jpg', { role: 'normal' });
 */

import * as THREE from 'three';
import { BasisV3KTX2Loader } from './basis_v3_ktx2_loader.js';

const IMAGE_FORMAT_NAMES = {
   0: 'Invalid',
   1: 'JPEG',
   2: 'PNG',
   3: 'WebP',
   4: 'JPEG XL',
   5: 'RGBA32',
   6: 'QOI',
   7: 'TGA',
   8: 'BMP',
   9: 'GIF',
};

const DECODER_NAMES = {
   0: 'Auto',
   1: 'Wuffs',
   2: 'libjpeg',
   3: 'libjxl',
   4: 'Direct',
};

function isPow2(n) {
   return n > 0 && (n & (n - 1)) === 0;
}

function getEnumVal(enumObj, key, fallback) {
   if (enumObj && enumObj[key] !== undefined) {
      const v = enumObj[key];
      return (typeof v === 'object' && v !== null && typeof v.value === 'number') ? v.value : Number(v);
   }
   return fallback;
}

/**
 * Normalize swizzle option to a 4-element integer array in [-1..5] for ImageFile:
 *  -1 = default, 0 = R, 1 = G, 2 = B, 3 = A, 4 = constant 0, 5 = constant 255.
 * Accepts either a 4-element numeric array or a 4-char string such as 'rrrg', 'rgb1', 'bgra', 'r001'.
 */
function normalizeSwizzle(swizzle) {
   if (swizzle === null || swizzle === undefined) return null;
   if (typeof swizzle === 'string') {
      const s = swizzle.trim().toLowerCase();
      if (s.length !== 4) {
         throw new Error('BasisV3ImageLoader: swizzle string must be 4 characters (e.g. "rgba", "rrrg", "rgb1"); got "' + swizzle + '"');
      }
      const map = { r: 0, x: 0, g: 1, y: 1, b: 2, z: 2, a: 3, w: 3, '0': 4, '1': 5, '-': -1 };
      const out = [];
      for (let i = 0; i < 4; i++) {
         const v = map[s[i]];
         if (v === undefined) {
            throw new Error('BasisV3ImageLoader: invalid swizzle character "' + s[i] + '" in "' + swizzle + '"');
         }
         out.push(v);
      }
      return out;
   }
   if (Array.isArray(swizzle) && swizzle.length === 4) {
      const out = [];
      for (let i = 0; i < 4; i++) {
         const v = swizzle[i];
         if (typeof v !== 'number' || !Number.isInteger(v) || v < -1 || v > 5) {
            throw new Error('BasisV3ImageLoader: swizzle entries must be integers in [-1, 5]; got ' + String(v));
         }
         out.push(v);
      }
      return out;
   }
   throw new Error('BasisV3ImageLoader: swizzle must be a 4-element integer array or 4-char string.');
}

/**
 * Expand 8-bit (1ch gray), 16-bit (2ch gray+alpha), 24-bit (3ch RGB), or 32-bit (4ch RGBA)
 * tightly-packed LDR pixel buffers into tightly-packed 32-bit RGBA for ImageFile.fromRGBA32().
 */
function expandLdrPixelsToRGBA32(pixels, width, height, channels) {
   const w = Math.floor(Number(width));
   const h = Math.floor(Number(height));
   if (!Number.isFinite(w) || !Number.isFinite(h) || w < 1 || h < 1 || w > 16384 || h > 16384) {
      throw new Error('BasisV3ImageLoader: invalid pixel dimensions ' + width + '×' + height);
   }
   const u8 = (pixels instanceof Uint8Array)
      ? pixels
      : (ArrayBuffer.isView(pixels)
         ? new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength)
         : new Uint8Array(pixels));
   const numPixels = w * h;
   const ch = channels || Math.round(u8.byteLength / numPixels);
   if ((ch !== 1 && ch !== 2 && ch !== 3 && ch !== 4) || u8.byteLength !== numPixels * ch) {
      const expTxt = channels
         ? ((numPixels * channels) + ' bytes for ' + w + '×' + h + ' (' + channels + 'ch)')
         : ('valid 1/2/3/4-channel byte count (' + numPixels + '..' + (numPixels * 4) + ' bytes) for ' + w + '×' + h + ' (auto)');
      throw new Error('BasisV3ImageLoader: expected ' + expTxt + ', got ' + u8.byteLength);
   }
   if (ch === 4) return { rgba: u8, numComps: 4 };
   const rgba = new Uint8Array(numPixels * 4);
   if (ch === 3) {
      for (let s = 0, d = 0; s < u8.byteLength; s += 3, d += 4) {
         rgba[d]     = u8[s];
         rgba[d + 1] = u8[s + 1];
         rgba[d + 2] = u8[s + 2];
         rgba[d + 3] = 255;
      }
   } else if (ch === 2) {
      for (let s = 0, d = 0; s < u8.byteLength; s += 2, d += 4) {
         const v = u8[s];
         rgba[d] = v; rgba[d + 1] = v; rgba[d + 2] = v; rgba[d + 3] = u8[s + 1];
      }
   } else {
      for (let s = 0, d = 0; s < u8.byteLength; s++, d += 4) {
         const v = u8[s];
         rgba[d] = v; rgba[d + 1] = v; rgba[d + 2] = v; rgba[d + 3] = 255;
      }
   }
   return { rgba, numComps: ch };
}

/**
 * Identify image container format from leading magic bytes (plus extension fallback for TGA)
 * to pass the required `Module.image_format` enum value to `new Module.ImageFile(u8, fmt)`.
 */
function detectImageFormatCode(M, u8, sourceName = '') {
   const F = M.image_format || {};
   if (!u8 || u8.byteLength < 4) return getEnumVal(F, 'cInvalid', 0);
   // JPEG: FF D8 FF
   if (u8[0] === 0xFF && u8[1] === 0xD8 && u8[2] === 0xFF) return getEnumVal(F, 'cJPEG', 1);
   // PNG: 89 50 4E 47 0D 0A 1A 0A
   if (u8.byteLength >= 8 && u8[0] === 0x89 && u8[1] === 0x50 && u8[2] === 0x4E && u8[3] === 0x47 &&
       u8[4] === 0x0D && u8[5] === 0x0A && u8[6] === 0x1A && u8[7] === 0x0A) {
      return getEnumVal(F, 'cPNG', 2);
   }
   // WebP: RIFF....WEBP
   if (u8.byteLength >= 12 && u8[0] === 0x52 && u8[1] === 0x49 && u8[2] === 0x46 && u8[3] === 0x46 &&
       u8[8] === 0x57 && u8[9] === 0x45 && u8[10] === 0x42 && u8[11] === 0x50) {
      return getEnumVal(F, 'cWebP', 3);
   }
   // JPEG XL: naked codestream FF 0A, or ISOBMFF container 00 00 00 0C 4A 58 4C 20 0D 0A 87 0A
   if ((u8[0] === 0xFF && u8[1] === 0x0A) ||
       (u8.byteLength >= 12 && u8[0] === 0x00 && u8[1] === 0x00 && u8[2] === 0x00 && u8[3] === 0x0C &&
        u8[4] === 0x4A && u8[5] === 0x58 && u8[6] === 0x4C && u8[7] === 0x20 &&
        u8[8] === 0x0D && u8[9] === 0x0A && u8[10] === 0x87 && u8[11] === 0x0A)) {
      return getEnumVal(F, 'cJXL', 4);
   }
   // QOI: "qoif"
   if (u8[0] === 0x71 && u8[1] === 0x6F && u8[2] === 0x69 && u8[3] === 0x66) return getEnumVal(F, 'cQOI', 6);
   // BMP: "BM"
   if (u8[0] === 0x42 && u8[1] === 0x4D) return getEnumVal(F, 'cBMP', 8);
   // GIF: "GIF87a" / "GIF89a"
   if (u8.byteLength >= 6 && u8[0] === 0x47 && u8[1] === 0x49 && u8[2] === 0x46 && u8[3] === 0x38 &&
       (u8[4] === 0x37 || u8[4] === 0x39) && u8[5] === 0x61) {
      return getEnumVal(F, 'cGIF', 9);
   }
   // TGA has no fixed leading magic bytes: accept by filename extension or TGA v2 "TRUEVISION-XFILE.\0" footer
   if (typeof sourceName === 'string' && /\.tga([?#].*)?$/i.test(sourceName)) {
      return getEnumVal(F, 'cTGA', 7);
   }
   if (u8.byteLength >= 26) {
      const sig = 'TRUEVISION-XFILE.';
      const base = u8.byteLength - 18;
      let match = (u8[u8.byteLength - 1] === 0);
      for (let i = 0; match && i < sig.length; i++) {
         if (u8[base + i] !== sig.charCodeAt(i)) match = false;
      }
      if (match) return getEnumVal(F, 'cTGA', 7);
   }
   return getEnumVal(F, 'cInvalid', 0);
}

/**
 * Inspect glTF JSON materials to map each image sourceIndex to its PBR semantic role
 * (`normal`, `srgb`, or `linear`) so mipmap filtering, normal renormalization,
 * and GPU target priority are chosen automatically and order-independently even if
 * multiple textures reference the same image source.
 */
function inferGLTFImageSourceRoles(json) {
   const roleBySource = new Map();
   const materials = Array.isArray(json && json.materials) ? json.materials : [];
   const textures = Array.isArray(json && json.textures) ? json.textures : [];

   // Priority order if an image source is ever referenced by multiple slots: normal > srgb > linear
   const setRole = (texInfo, role) => {
      if (!texInfo || typeof texInfo.index !== 'number') return;
      const ti = texInfo.index;
      if (ti < 0 || ti >= textures.length) return;
      const texDef = textures[ti];
      if (!texDef) return;
      const webpExt = texDef.extensions && texDef.extensions.EXT_texture_webp;
      const srcIndices = [];
      if (webpExt && typeof webpExt.source === 'number') srcIndices.push(webpExt.source);
      if (typeof texDef.source === 'number' && !srcIndices.includes(texDef.source)) srcIndices.push(texDef.source);
      for (const si of srcIndices) {
         const cur = roleBySource.get(si);
         if (cur === 'normal') continue;
         if (role === 'normal' || !cur || (cur === 'linear' && role === 'srgb')) {
            roleBySource.set(si, role);
         }
      }
   };

   for (let i = 0; i < materials.length; i++) {
      const m = materials[i];
      if (!m) continue;
      const pbr = m.pbrMetallicRoughness;
      if (pbr) {
         setRole(pbr.baseColorTexture, 'srgb');
         setRole(pbr.metallicRoughnessTexture, 'linear');
      }
      setRole(m.normalTexture, 'normal');
      setRole(m.occlusionTexture, 'linear');
      setRole(m.emissiveTexture, 'srgb');

      const ext = m.extensions;
      if (ext) {
         if (ext.KHR_materials_clearcoat) {
            setRole(ext.KHR_materials_clearcoat.clearcoatTexture, 'linear');
            setRole(ext.KHR_materials_clearcoat.clearcoatRoughnessTexture, 'linear');
            setRole(ext.KHR_materials_clearcoat.clearcoatNormalTexture, 'normal');
         }
         if (ext.KHR_materials_sheen) {
            setRole(ext.KHR_materials_sheen.sheenColorTexture, 'srgb');
            setRole(ext.KHR_materials_sheen.sheenRoughnessTexture, 'linear');
         }
         if (ext.KHR_materials_specular) {
            setRole(ext.KHR_materials_specular.specularTexture, 'linear');
            setRole(ext.KHR_materials_specular.specularColorTexture, 'srgb');
         }
         if (ext.KHR_materials_transmission) {
            setRole(ext.KHR_materials_transmission.transmissionTexture, 'linear');
         }
         if (ext.KHR_materials_volume) {
            setRole(ext.KHR_materials_volume.thicknessTexture, 'linear');
         }
         if (ext.KHR_materials_iridescence) {
            setRole(ext.KHR_materials_iridescence.iridescenceTexture, 'linear');
            setRole(ext.KHR_materials_iridescence.iridescenceThicknessTexture, 'linear');
         }
         if (ext.KHR_materials_anisotropy) {
            setRole(ext.KHR_materials_anisotropy.anisotropyTexture, 'linear');
         }
         if (ext.EXT_materials_bump) {
            setRole(ext.EXT_materials_bump.bumpTexture, 'linear');
         }
         if (ext.KHR_materials_diffuse_transmission) {
            setRole(ext.KHR_materials_diffuse_transmission.diffuseTransmissionTexture, 'linear');
            setRole(ext.KHR_materials_diffuse_transmission.diffuseTransmissionColorTexture, 'srgb');
         }
         if (ext.KHR_materials_pbrSpecularGlossiness) {
            setRole(ext.KHR_materials_pbrSpecularGlossiness.diffuseTexture, 'srgb');
            setRole(ext.KHR_materials_pbrSpecularGlossiness.specularGlossinessTexture, 'srgb');
         }
      }
   }
   return roleBySource;
}

export class BasisV3ImageLoader extends THREE.Loader {
   constructor(manager) {
      super(manager);
      this._sharedKtx2 = null;
      this._ownedKtx2 = null;
      this._disposed = false;
      this._warnedNoCaps = false;
      this._parserRoles = new WeakMap();
      this.onLog = null;
      this.onTranscode = null;

      this.options = {
         forceLdrTarget: 'auto',      // 'auto' | 'bc7' | 'astc' | 'astc_4x4' | 'astc4x4' | 'etc2' | 'etc1' | 'bc5' | 'bc4' | 'bc3' | 'bc2' | 'bc1' | 'bc1_3' | 'rgba32' | 'rgba4444'
         forceHdrTarget: 'auto',      // 'auto' | 'bc6h' | 'astc_hdr' | 'astc_hdr_4x4' | 'rgba16f'
         useThreads: true,            // Opt-in cDecodeFlagsAllowJobPool when the shared/owned WASM job pool is active (default true)
         role: 'auto',                // 'auto' | 'srgb' | 'albedo' | 'emissive' | 'normal' | 'linear' | 'orm'
         isSRGB: 'auto',              // 'auto' | true | false
         isNormalMap: 'auto',         // 'auto' | true | false
         generateMipmaps: true,
         maxLevels: 0,                // 0 = full mip chain down to smallestDimension (0..16)
         smallestDimension: 1,        // 1..16384
         div4Mode: 'auto',            // 'auto' (cPointResample when needed for BC/block targets) | 'none' | 'replicate' | 'point'
         mipFilter: 'box',            // 'box' | 'cr4'
         mipFixup: 'auto',            // 'auto' (cNormalizeXYZ for normal maps) | 'none' | 'normalize_xyz'
         srgbMipMask: 'auto',         // 'auto' | 0..15 bitmask
         yFlip: false,
         swizzle: null,               // optional [r, g, b, a] in [-1..5] or 4-char string e.g. 'rrrg', 'rgb1'
         decoder: 'auto',             // 'auto' | 'wuffs' | 'libjpeg' | 'libjxl' | Module.jpeg_decoder enum value
         decodeFlags: 0,
         extraDecodeFlags: 0,         // alias OR'd with decodeFlags (parity with BasisV3KTX2Loader)
         highQuality: false,
         anisotropy: 4,
         minFilter: null,             // optional Three.js minFilter override
         magFilter: null,             // optional Three.js magFilter override
         wrapS: null,                 // optional Three.js wrapS override
         wrapT: null,                 // optional Three.js wrapT override
         colorSpace: 'auto',          // 'auto' | THREE.SRGBColorSpace | THREE.NoColorSpace | THREE.LinearSRGBColorSpace
         imageFormat: null,           // optional explicit Module.image_format enum value
         channels: 0,                 // optional 1|2|3|4 channel count for parsePixels()
         numComps: 0,                 // alias for channels
         rowPitch: 0,                 // optional pixel row pitch for HDR parsePixels()/parseHDR()
         sourceName: '',
         onTranscode: null,           // optional (info, texture) => void
         selectTarget: null,          // optional (ctx, recommended, helpers) => target
      };
   }

   _log(level, msg) {
      if (typeof this.onLog === 'function') {
         this.onLog(level, msg);
      } else if (this._sharedKtx2 && typeof this._sharedKtx2._log === 'function') {
         this._sharedKtx2._log(level, msg);
      } else if (level === 'err') {
         console.error('[BasisV3ImageLoader]', msg);
      } else if (level === 'warn') {
         console.warn('[BasisV3ImageLoader]', msg);
      }
   }

   /**
    * Share an already-configured BasisV3KTX2Loader's WASM Module, thread pool,
    * and WebGL2 GPU capability table (zero duplicate WASM download or worker pool).
    */
   shareFrom(ktx2Loader) {
      if (!ktx2Loader || typeof ktx2Loader.init !== 'function') {
         throw new Error('BasisV3ImageLoader.shareFrom() expects a BasisV3KTX2Loader instance.');
      }
      if (this._ownedKtx2) {
         this._ownedKtx2.dispose();
         this._ownedKtx2 = null;
      }
      this._sharedKtx2 = ktx2Loader;
      return this;
   }

   _ensureBackend() {
      if (this._sharedKtx2) return this._sharedKtx2;
      if (!this._ownedKtx2) {
         this._ownedKtx2 = new BasisV3KTX2Loader(this.manager);
         this._ownedKtx2.onLog = (lvl, msg) => this._log(lvl, msg);
      }
      return this._ownedKtx2;
   }

   setTranscoderPath(path) {
      this._ensureBackend().setTranscoderPath(path);
      return this;
   }

   setWorkerLimit(limit) {
      this._ensureBackend().setWorkerLimit(limit);
      return this;
   }

   detectSupport(rendererOrGl) {
      this._ensureBackend().detectSupport(rendererOrGl);
      return this;
   }

   setOptions(opts) {
      if (!opts || typeof opts !== 'object') return this;
      if ('workerLimit' in opts) {
         this.setWorkerLimit(opts.workerLimit);
      }
      // Forward WASM boot-time options to standalone backend if owned
      const bootKeys = [
         'noThreads', 'noSimd', 'wasm64', 'noWasm64', 'debugModule', 'debugTranscoderPath',
         'transcoderFile', 'wasmCandidates', 'moduleFactory', 'moduleConfig', 'scriptNonce',
         'autoPageHideCleanup', 'startupTimeoutMs',
      ];
      const bootPatch = {};
      let hasBoot = false;
      for (const k of bootKeys) {
         if (k in opts) {
            bootPatch[k] = opts[k];
            hasBoot = true;
         }
      }
      if (hasBoot) {
         if (!this._sharedKtx2) {
            this._ensureBackend().setOptions(bootPatch);
         } else {
            this._log('warn', 'Boot-time WASM options (' + Object.keys(bootPatch).join(', ') + ') ignored on shared BasisV3ImageLoader; configure them on the shared BasisV3KTX2Loader instead.');
         }
      }
      for (const k of Object.keys(opts)) {
         if (k in this.options) {
            this.options[k] = opts[k];
         }
      }
      return this;
   }

   get Module() {
      const b = this._sharedKtx2 || this._ownedKtx2;
      return b ? b.Module : null;
   }

   get caps() {
      const b = this._sharedKtx2 || this._ownedKtx2;
      return b ? b.caps : null;
   }

   get runtimeInfo() {
      const b = this._sharedKtx2 || this._ownedKtx2;
      return b ? b.runtimeInfo : null;
   }

   async init() {
      if (this._disposed) throw new Error('BasisV3ImageLoader has been disposed.');
      const backend = this._ensureBackend();
      const mod = await backend.init();
      if (this._disposed) throw new Error('BasisV3ImageLoader was disposed during initialization.');
      return mod;
   }

   dispose() {
      this._disposed = true;
      if (this._ownedKtx2) {
         this._ownedKtx2.dispose();
         this._ownedKtx2 = null;
      }
      // Never dispose a shared BasisV3KTX2Loader owned by the caller.
      this._sharedKtx2 = null;
      return this;
   }

   load(url, onLoad, onProgress, onError, overrideOpts = null) {
      if (this._disposed) {
         const err = new Error('BasisV3ImageLoader has been disposed.');
         if (onError) onError(err);
         return;
      }
      // Snapshot options at call time so later setOptions() calls cannot mutate in-flight loads.
      const snapOpts = Object.assign({}, this.options, overrideOpts || null);
      const mgr = snapOpts._manager || this.manager;
      const loader = new THREE.FileLoader(mgr);
      if (this.path && !/^(?:[a-z][a-z0-9+.-]*:|\/)/i.test(url)) {
         loader.setPath(this.path);
      }
      loader.setResponseType('arraybuffer');
      loader.setRequestHeader(this.requestHeader);
      loader.setWithCredentials(this.withCredentials);

      const managerKey = 'basis-v3-image:' + url;
      loader.load(
         url,
         (buffer) => {
            mgr.itemStart(managerKey);
            this.parse(
               buffer,
               (tex) => {
                  mgr.itemEnd(managerKey);
                  if (onLoad) onLoad(tex);
               },
               (err) => {
                  if (!snapOpts._suppressManagerError) mgr.itemError(managerKey);
                  // Invoke onError BEFORE itemEnd so a browser-decode fallback (fbLoader.load)
                  // can call mgr.itemStart(url) before managerKey completes, preventing
                  // LoadingManager.onLoad() from firing prematurely and twice.
                  try {
                     if (onError) onError(err);
                  } finally {
                     mgr.itemEnd(managerKey);
                  }
               },
               url,
               snapOpts
            );
         },
         onProgress,
         typeof snapOpts._onFetchError === 'function' ? snapOpts._onFetchError : onError
      );
   }

   loadAsync(url, overrideOpts = null, onProgress = undefined) {
      // Remain compatible with THREE.Loader.loadAsync(url, onProgress) as well as loadAsync(url, opts, onProgress).
      if (typeof overrideOpts === 'function') {
         onProgress = overrideOpts;
         overrideOpts = null;
      }
      return new Promise((resolve, reject) => {
         this.load(url, resolve, onProgress, reject, overrideOpts);
      });
   }

   parseAsync(buffer, sourceName = '', overrideOpts = null) {
      return new Promise((resolve, reject) => {
         this.parse(buffer, resolve, reject, sourceName, overrideOpts);
      });
   }

   parse(buffer, onLoad, onError, sourceName = '', overrideOpts = null) {
      const opts = Object.assign({}, this.options, overrideOpts || null);
      const dispName = opts._displayName || sourceName || 'buffer';
      this.init()
         .then(() => this._transcodeLdrBuffer(buffer, sourceName, opts))
         .then(
            (tex) => { if (onLoad) onLoad(tex); },
            (err) => {
               this._log(opts._suppressManagerError ? 'warn' : 'err', 'Image transcode failed (' + dispName + '): ' + (err && err.message ? err.message : err));
               if (onError) onError(err);
            }
         );
   }

   /**
    * Unified raw-pixel pass-through API for caller-decoded images:
    *  - LDR 8/16/24/32-bit (`Uint8Array` / `Uint8ClampedArray` / `ArrayBuffer` with `opts.channels` 1|2|3|4;
    *    inferred automatically from byteLength / (width*height) when omitted) -> `ImageFile.fromRGBA32()`
    *    with full swizzle, sRGB/linear, mip filter, normal-map fixup, and div-4 support.
    *  - HDR 32-bit float (`Float32Array`) or 16-bit half-float (`Uint16Array`) with
    *    `opts.channels` 3|4 and optional `opts.rowPitch` -> `HDRImage.fromFloat32()` / `fromHalf()`.
    */
   async parsePixels(pixels, width, height, overrideOpts = null) {
      const opts = Object.assign({}, this.options, overrideOpts || null);
      await this.init();
      const sourceName = opts.sourceName || opts._displayName || 'pixels';
      const tag = Object.prototype.toString.call(pixels);
      if (tag === '[object Float32Array]' || tag === '[object Uint16Array]') {
         const rowPitch = (typeof opts.rowPitch === 'number' && opts.rowPitch > 0) ? Math.floor(opts.rowPitch) : width;
         const explicitComps = opts.channels || opts.numComps || 0;
         let numComps = explicitComps;
         if (!numComps) {
            const inferred = (rowPitch > 0 && height > 0) ? (pixels.length / (rowPitch * height)) : 0;
            if (inferred !== 3 && inferred !== 4) {
               throw new Error('BasisV3ImageLoader.parsePixels(): HDR pixel buffer must have 3 (RGB) or 4 (RGBA) components per pixel (got ' + inferred + ').');
            }
            numComps = inferred;
         }
         return this._transcodeHdrPixels(pixels, width, height, numComps, sourceName, opts);
      }
      const origByteLength = ArrayBuffer.isView(pixels) ? pixels.byteLength : (pixels && pixels.byteLength ? pixels.byteLength : 0);
      const { rgba, numComps } = expandLdrPixelsToRGBA32(pixels, width, height, opts.channels || opts.numComps || 0);
      return this._transcodeLdrRGBA32(rgba, width, height, sourceName, Object.assign({ _origNumComps: numComps, _origByteLength: origByteLength }, opts));
   }

   /**
    * Encode raw RGBA8 pixel data (Uint8Array / Uint8ClampedArray / ArrayBuffer of w*h*4 bytes)
    * directly into a GPU-compressed mipmapped Three.js Texture.
    */
   async parseRGBA32(pixels, width, height, sourceName = 'rgba32', overrideOpts = null) {
      const opts = Object.assign({}, this.options, overrideOpts || null);
      await this.init();
      return this._transcodeLdrRGBA32(pixels, width, height, sourceName, opts);
   }

   /**
    * Encode linear Float32Array or half-float Uint16Array HDR pixels (3 or 4 comps)
    * via Module.HDRImage into BC6H / ASTC HDR 4×4 / RGBA16F with mipmaps.
    */
   async parseHDR(pixels, width, height, numComps = 3, sourceName = 'hdr', overrideOpts = null) {
      const opts = Object.assign({}, this.options, overrideOpts || null);
      await this.init();
      return this._transcodeHdrPixels(pixels, width, height, numComps, sourceName, opts);
   }

   /**
    * Convenience helper to register BOTH standard glTF JPEG/PNG/etc. interception
    * AND an `EXT_texture_webp` override (Three.js's built-in EXT_texture_webp plugin
    * runs before user plugins unless overwritten by name).
    */
   registerWithGLTF(gltfLoader, pluginOpts = null) {
      gltfLoader.register((parser) => this.createGLTFPlugin(parser, pluginOpts));
      gltfLoader.register((parser) => this.createGLTFPlugin(parser, pluginOpts, 'EXT_texture_webp'));
      return this;
   }

   /**
    * Registerable Three.js GLTFLoader plugin:
    *   imageLoader.registerWithGLTF(gltfLoader);
    *   // or: gltfLoader.register((parser) => imageLoader.createGLTFPlugin(parser));
    *
    * Intercepts standard glTF JPEG/PNG/WebP textures (leaving KHR_texture_basisu
    * to BasisV3KTX2Loader), infers PBR slot semantics (normal vs sRGB vs linear)
    * from material bindings, and transcodes each image into a GPU-compressed
    * mipmapped Texture in real time.
    */
   createGLTFPlugin(parser, pluginOpts = null, pluginName = 'BASIS_v3_image_transcoder') {
      const self = this;
      const mimeToFormatKey = {
         'image/jpeg': 'cJPEG',
         'image/jpg': 'cJPEG',
         'image/png': 'cPNG',
         'image/webp': 'cWebP',
         'image/qoi': 'cQOI',
         'image/bmp': 'cBMP',
         'image/gif': 'cGIF',
         'image/x-tga': 'cTGA',
         'image/tga': 'cTGA',
         'image/jxl': 'cJXL',
      };
      const canWasmDecodeMime = (M, mime) => {
         if (!M) return true;
         if (typeof M.transcoderSupportsImageInput === 'function' && !M.transcoderSupportsImageInput()) return false;
         if (mime && typeof M.isImageInputSupported === 'function') {
            const key = mimeToFormatKey[mime];
            const fmtCode = key ? getEnumVal(M.image_format, key, 0) : 0;
            if (fmtCode && !M.isImageInputSupported(fmtCode)) return false;
         }
         return true;
      };
      return {
         name: pluginName,
         loadTexture(textureIndex) {
            const json = parser.json;
            const textureDef = json && json.textures ? json.textures[textureIndex] : null;
            if (!textureDef) return null;
            // Let KHR_texture_basisu handle KTX2 textures.
            if (textureDef.extensions && textureDef.extensions.KHR_texture_basisu) {
               return null;
            }
            const webpExt = textureDef.extensions && textureDef.extensions.EXT_texture_webp;
            if (pluginName === 'EXT_texture_webp' && !(webpExt && typeof webpExt.source === 'number')) {
               return null;
            }
            const hasWebpSource = !!(webpExt && typeof webpExt.source === 'number');
            const hasFallbackSource = typeof textureDef.source === 'number';
            if (!hasWebpSource && !hasFallbackSource) return null;

            const loadResolved = () => {
               // Prefer EXT_texture_webp source over PNG/JPEG fallback per EXT_texture_webp spec,
               // except when WASM lacks WebP support and a fallback textureDef.source exists.
               const useWebpSource = hasWebpSource && (!hasFallbackSource || !self.Module || canWasmDecodeMime(self.Module, 'image/webp'));
               const sourceIndex = useWebpSource ? webpExt.source : textureDef.source;
               if (sourceIndex === undefined) return null;

               const sourceDef = json.images && json.images[sourceIndex];
               const mt = (sourceDef && typeof sourceDef.mimeType === 'string' && sourceDef.mimeType)
                  ? sourceDef.mimeType.trim().toLowerCase()
                  : '';
               if (mt && !Object.prototype.hasOwnProperty.call(mimeToFormatKey, mt)) return null;

               // Synchronous fast-path: if WASM is already loaded and cannot decode this non-WebP MIME
               // (e.g. image/jxl on default Wuffs builds, or BASISU_IMAGE_INPUT=OFF), let GLTFLoader handle it directly.
               // Note: for WebP-only EXT_texture_webp (no textureDef.source), stay inside shimLoader so it falls back cleanly.
               if (!useWebpSource && self.Module && !canWasmDecodeMime(self.Module, mt)) {
                  return null;
               }

               let roles = self._parserRoles.get(parser);
               if (!roles) {
                  roles = inferGLTFImageSourceRoles(json);
                  self._parserRoles.set(parser, roles);
               }
               // Default unrecognized glTF extension slots to 'linear' (matching Three.js GLTFLoader,
               // where only explicit color slots receive SRGBColorSpace and linear slots are never reset).
               const role = (pluginOpts && pluginOpts.role && pluginOpts.role !== 'auto')
                  ? pluginOpts.role
                  : (roles.get(sourceIndex) || 'linear');
               const isNormalMap = (pluginOpts && typeof pluginOpts.isNormalMap === 'boolean')
                  ? pluginOpts.isNormalMap
                  : (role === 'normal');
               const isSRGB = (pluginOpts && pluginOpts.isSRGB !== undefined && pluginOpts.isSRGB !== 'auto')
                  ? pluginOpts.isSRGB
                  : ((role === 'srgb') ? true : ((role === 'linear' || isNormalMap) ? false : 'auto'));

               const labelHint = (sourceDef && (sourceDef.name || sourceDef.uri))
                  || (textureDef.name)
                  || ('gltf_image_' + sourceIndex);
               const mergedOpts = Object.assign(
                  { yFlip: false },
                  pluginOpts || null,
                  { role, isNormalMap, isSRGB }
               );

               // Adapter passed to parser.loadTextureImage() so GLTFLoader handles GLB bufferView extraction,
               // Blob URL revocation, caching & samplers. Browser fallback runs INSIDE shimLoader.load()
               // before onError fires so GLTFLoader's .catch(() => null) never poisons textureCache/sourceCache.
               const shimLoader = {
                  load(url, onLoad, onProgress, onError) {
                     const mgr = (parser.options && parser.options.manager) || self.manager;
                     const reportMgrError = () => {
                        if (mgr && typeof mgr.itemError === 'function') mgr.itemError(url);
                     };
                     const fallbackToBrowser = (reason) => {
                        self._log('warn', 'Falling back to browser image decode for ' + labelHint + ' (' + reason + ')');
                        const fbLoader = (mgr && typeof mgr.getHandler === 'function' && sourceDef && sourceDef.uri
                           ? mgr.getHandler(sourceDef.uri) : null) || parser.textureLoader;
                        if (!fbLoader || typeof fbLoader.load !== 'function') {
                           reportMgrError();
                           if (onError) onError(new Error(reason));
                           return;
                        }
                        try {
                           fbLoader.load(
                              url,
                              (res) => {
                                 if (fbLoader.isImageBitmapLoader) {
                                    const bmpTex = new THREE.Texture(res);
                                    bmpTex.needsUpdate = true;
                                    onLoad(bmpTex);
                                 } else {
                                    onLoad(res);
                                 }
                              },
                              onProgress,
                              onError
                           );
                        } catch (fbErr) {
                           reportMgrError();
                           if (onError) onError(fbErr);
                        }
                     };

                     if (self.Module && !canWasmDecodeMime(self.Module, mt)) {
                        fallbackToBrowser('WASM transcoder does not support ' + (mt || 'image input'));
                        return;
                     }
                     self.load(
                        url,
                        onLoad,
                        onProgress,
                        (err) => {
                           if (self._disposed) {
                              reportMgrError();
                              if (onError) onError(err);
                              return;
                           }
                           fallbackToBrowser(err && err.message ? err.message : String(err));
                        },
                        Object.assign({
                           _displayName: labelHint,
                           _suppressManagerError: true,
                           _manager: mgr,
                           // Do not re-fetch a failed HTTP/network URL in fbLoader (FileLoader already reported mgr.itemError).
                           _onFetchError: (fetchErr) => { if (onError) onError(fetchErr); },
                        }, mergedOpts)
                     );
                  },
               };

               return parser.loadTextureImage(textureIndex, sourceIndex, shimLoader).then((tex) => {
                  // Only override generateMipmaps/minFilter on WASM-transcoded textures (preserve browser-fallback mipmaps).
                  if (!tex || !tex.userData || !tex.userData.basisInfo) return tex;
                  // GLTFLoader sets generateMipmaps = true on DataTexture (uncompressed fallback)
                  // even when we already supplied WASM-generated mipmaps or requested 1 mip.
                  tex.generateMipmaps = false;
                  if (!tex.mipmaps || tex.mipmaps.length <= 1) {
                     if (tex.minFilter === THREE.NearestMipmapNearestFilter || tex.minFilter === THREE.NearestMipmapLinearFilter) {
                        tex.minFilter = THREE.NearestFilter;
                     } else if (tex.minFilter !== THREE.NearestFilter && tex.minFilter !== THREE.LinearFilter) {
                        tex.minFilter = THREE.LinearFilter;
                     }
                  }
                  return tex;
               });
            };

            // On cold-start (!self.Module) with a dual-source EXT_texture_webp + textureDef.source texture,
            // await WASM init before picking sourceIndex so BASISU_SUPPORT_WEBP=OFF can still transcode the JPEG/PNG fallback.
            if (hasWebpSource && hasFallbackSource && !self.Module) {
               const mgr = (parser.options && parser.options.manager) || self.manager;
               const initKey = 'basis-v3-image-init:' + textureIndex;
               if (mgr && typeof mgr.itemStart === 'function') mgr.itemStart(initKey);
               let initEnded = false;
               const endInitItem = () => {
                  if (initEnded) return;
                  initEnded = true;
                  if (mgr && typeof mgr.itemEnd === 'function') mgr.itemEnd(initKey);
               };
               return Promise.resolve().then(() => self.init()).catch(() => null).then(() => {
                  let p;
                  try {
                     const res = loadResolved();
                     p = (res !== null) ? res : parser.loadTextureImage(textureIndex, textureDef.source, parser.textureLoader);
                  } catch (err) {
                     endInitItem();
                     throw err;
                  }
                  return Promise.resolve(p).finally(endInitItem);
               });
            }
            return loadResolved();
         },
      };
   }

   /**
    * Build basisu_decode_flags bitmask for ImageFile/HDRImage transcodes:
    *  - Re-ensures the shared/owned global pthread job pool (e.g. after Safari pageshow).
    *  - Enables cDecodeFlagsAllowJobPool by default (`opts.useThreads !== false`) whenever the
    *    active WASM module has > 0 worker threads in its global job pool.
    *  - Enables cDecodeFlagsHighQuality when `opts.highQuality` is true.
    */
   _buildDecodeFlags(M, opts) {
      const backend = this._sharedKtx2 || this._ownedKtx2;
      if (backend && typeof backend._ensureJobPool === 'function') {
         backend._ensureJobPool();
      }
      const DF = M.basisu_decode_flags || {};
      let flags = 0;
      if (typeof opts.decodeFlags === 'number' && Number.isFinite(opts.decodeFlags)) flags |= (opts.decodeFlags >>> 0);
      if (typeof opts.extraDecodeFlags === 'number' && Number.isFinite(opts.extraDecodeFlags)) flags |= (opts.extraDecodeFlags >>> 0);
      const hqVal = getEnumVal(DF, 'cDecodeFlagsHighQuality', 0);
      if (opts.highQuality && hqVal) {
         flags |= hqVal;
      }
      const allowPoolVal = getEnumVal(DF, 'cDecodeFlagsAllowJobPool', 0);
      const activeWorkers = (typeof M.getGlobalJobPoolThreads === 'function')
         ? M.getGlobalJobPoolThreads()
         : (this.runtimeInfo ? this.runtimeInfo.workers : 0);
      const usePool = (opts.useThreads !== false) && !!(this.runtimeInfo && this.runtimeInfo.threaded) && activeWorkers > 0 && !!allowPoolVal;
      if (usePool) {
         flags |= allowPoolVal;
      } else if (allowPoolVal && (flags & allowPoolVal)) {
         // Strip cDecodeFlagsAllowJobPool when useThreads is false or no job pool exists.
         flags &= ~allowPoolVal;
      }
      return { flags, threadsUsed: usePool ? (activeWorkers + 1) : 1 };
   }

   _resolveDecoderCode(M, opts) {
      const D = M.jpeg_decoder || {};
      const dec = opts.decoder;
      if (typeof dec === 'number' && Number.isInteger(dec) && dec >= 0) return dec;
      const s = (typeof dec === 'string') ? dec.trim().toLowerCase() : 'auto';
      if (s === 'wuffs') return getEnumVal(D, 'cWuffs', 1);
      if (s === 'libjpeg') return getEnumVal(D, 'cLibJPEG', 2);
      if (s === 'libjxl') return getEnumVal(D, 'cLibJXL', 3);
      return getEnumVal(D, 'cAuto', 0);
   }

   _clampMipInt(name, val, minV, maxV, fallback) {
      if (val === undefined || val === null) return fallback;
      const n = Math.floor(Number(val));
      if (!Number.isFinite(n)) return fallback;
      if (n < minV || n > maxV) {
         const clamped = Math.max(minV, Math.min(maxV, n));
         this._log('warn', name + '=' + val + ' out of range [' + minV + ', ' + maxV + ']; clamped to ' + clamped + '.');
         return clamped;
      }
      return n;
   }

   _resolveDiv4Mode(M, target, srcW, srcH, opts) {
      const E = M.image_mip0_div4_mode || {};
      const cNone = getEnumVal(E, 'cNone', 0);
      const cReplicate = getEnumVal(E, 'cReplicate', 1);
      const cPointResample = getEnumVal(E, 'cPointResample', 2);

      const mode = opts.div4Mode || 'auto';
      if (mode === 'none' || mode === cNone) return cNone;
      if (mode === 'replicate' || mode === cReplicate) return cReplicate;
      if (mode === 'point' || mode === 'point_resample' || mode === cPointResample) return cPointResample;

      // 'auto': pad/point-resample non-div4 mip 0 only when targeting BC1-7 (WebGL2/ANGLE div-4 rule).
      const isDiv4 = (srcW % 4 === 0) && (srcH % 4 === 0);
      if (!isDiv4 && target.family === 'bc') {
         return cPointResample;
      }
      return cNone;
   }

   _selectLdrTarget(M, img, srcW, srcH, hasAlpha, isNormalMap, opts) {
      const TF = M.transcoder_texture_format;
      if (!this.caps && !this._warnedNoCaps) {
         this._warnedNoCaps = true;
         this._log('warn', 'detectSupport(renderer) was not called; falling back to uncompressed RGBA32.');
      }
      const c = this.caps || {};
      const val = (k) => (TF && TF[k] !== undefined) ? TF[k].value : -1;
      const isDiv4 = (srcW % 4 === 0) && (srcH % 4 === 0);
      const div4CanFix = (opts.div4Mode !== 'none' && opts.div4Mode !== 0);

      const make = (label, tf, threeFmt, compressed, family, blockW, blockH, type = THREE.UnsignedByteType) => ({
         label, tf, threeFmt, compressed, family, blockW, blockH, hdr: false, type,
      });

      const canUse = (t) => {
         if (!t || t.tf < 0 || !t.threeFmt) return false;
         if (t.family === 'bc' && !isDiv4 && !div4CanFix) return false;
         return typeof img.isTranscodeFormatSupported === 'function' ? !!img.isTranscodeFormatSupported(t.tf) : true;
      };

      const finish = (chosen) => {
         if (typeof opts.selectTarget === 'function') {
            const custom = opts.selectTarget(
               { container: 'image', width: srcW, height: srcH, isHDR: false, hasAlpha, isNormalMap, role: opts.role },
               chosen,
               { caps: c, Module: M, canUse, make, isDiv4 }
            );
            if (custom && custom.tf >= 0 && custom.threeFmt) return custom;
         }
         return chosen;
      };

      const allowS3tc = c.s3tc && c.s3tcSrgb;
      const threeRev = parseInt(THREE.REVISION, 10) || 0;
      // Three.js r174-r179 WebGLUtils.js RGTC1 bug (fixed in r180)
      const bc4SafeInThree = threeRev >= 180;

      const astc4x4  = (c.astcLdr || c.astc) ? make('ASTC 4×4', val('cTFASTC_4x4_RGBA'), THREE.RGBA_ASTC_4x4_Format, true, 'astc', 4, 4) : null;
      const bc7      = c.bc7  ? make('BC7', val('cTFBC7_RGBA'), THREE.RGBA_BPTC_Format, true, 'bc', 4, 4) : null;
      const bc5      = (c.rgtc && THREE.RED_GREEN_RGTC2_Format) ? make('BC5', val('cTFBC5_RG'), THREE.RED_GREEN_RGTC2_Format, true, 'bc', 4, 4) : null;
      const bc4      = (c.rgtc && bc4SafeInThree && THREE.RED_RGTC1_Format) ? make('BC4', val('cTFBC4_R'), THREE.RED_RGTC1_Format, true, 'bc', 4, 4) : null;
      const bc3      = allowS3tc ? make('BC3', val('cTFBC3_RGBA'), THREE.RGBA_S3TC_DXT5_Format, true, 'bc', 4, 4) : null;
      const bc2      = (allowS3tc && THREE.RGBA_S3TC_DXT3_Format) ? make('BC2', val('cTFBC2_RGBA'), THREE.RGBA_S3TC_DXT3_Format, true, 'bc', 4, 4) : null;
      const bc1      = allowS3tc ? make('BC1', val('cTFBC1_RGB'), THREE.RGB_S3TC_DXT1_Format, true, 'bc', 4, 4) : null;
      const etc2Rgba = c.etc2 ? make('ETC2 RGBA', val('cTFETC2_RGBA'), THREE.RGBA_ETC2_EAC_Format, true, 'etc', 4, 4) : null;
      const etc2Rgb  = c.etc2 ? make('ETC2 RGB', val('cTFETC2_RGB'), THREE.RGB_ETC2_Format, true, 'etc', 4, 4) : null;
      const etc1     = c.etc2 ? make('ETC1', val('cTFETC1_RGB'), THREE.RGB_ETC2_Format, true, 'etc', 4, 4) : null;
      const rgba32   = make('RGBA32', val('cTFRGBA32'), THREE.RGBAFormat, false, 'uncompressed', 1, 1);
      const rgba4444 = make('RGBA4444', val('cTFRGBA4444'), THREE.RGBAFormat, false, 'uncompressed', 1, 1, THREE.UnsignedShort4444Type);

      const force = (opts.forceLdrTarget || 'auto').toLowerCase();
      if (force === 'rgba32' && canUse(rgba32)) return finish(rgba32);
      if (force === 'rgba4444' && canUse(rgba4444)) return finish(rgba4444);
      if (force === 'rgb565') {
         this._log('warn', 'forceLdrTarget "rgb565" is unavailable on Three.js r137+ (THREE.RGBFormat removed); falling back to Auto.');
      } else if (force === 'astc' || force === 'astc_4x4' || force === 'astc4x4') {
         if (canUse(astc4x4)) return finish(astc4x4);
         this._log('warn', 'Forced LDR target ASTC 4×4 is not supported on this GPU; falling back to Auto.');
      } else if (force === 'bc7') {
         if (canUse(bc7)) return finish(bc7);
         this._log('warn', 'Forced LDR target BC7 is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'bc5') {
         if (canUse(bc5)) return finish(bc5);
         this._log('warn', 'Forced LDR target BC5 is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'bc4') {
         if (canUse(bc4)) return finish(bc4);
         this._log('warn', (!bc4SafeInThree && c.rgtc)
            ? 'Forced LDR target BC4 (RED_RGTC1_Format) is disabled on Three.js r' + threeRev + ' (upstream WebGLUtils.js RGTC1 bug fixed in r180); falling back to Auto.'
            : 'Forced LDR target BC4 is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'bc2') {
         if (canUse(bc2)) return finish(bc2);
         this._log('warn', 'Forced LDR target BC2 is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'bc1' || force === 'bc3' || force === 'bc1_3') {
         const t = (force === 'bc3' || (force === 'bc1_3' && hasAlpha)) ? bc3 : bc1;
         if (canUse(t)) return finish(t);
         this._log('warn', 'Forced LDR target ' + force.toUpperCase() + ' is not supported on this GPU/dimensions; falling back to Auto.');
      } else if (force === 'etc2') {
         const t = hasAlpha ? etc2Rgba : (etc2Rgb || etc2Rgba);
         if (canUse(t)) return finish(t);
         this._log('warn', 'Forced LDR target ETC2 is not supported on this GPU; falling back to Auto.');
      } else if (force === 'etc1') {
         if (canUse(etc1)) return finish(etc1);
         this._log('warn', 'Forced LDR target ETC1 is not supported on this GPU; falling back to Auto.');
      } else if (force !== 'auto') {
         this._log('warn', 'Unknown forceLdrTarget "' + opts.forceLdrTarget + '"; falling back to Auto.');
      }

      // Auto priority:
      // Normal maps need high-quality 4x4 formats (BC7 or ASTC 4x4) first; avoid BC1/ETC1 unless no HQ target exists.
      if (isNormalMap) {
         for (const t of [astc4x4, bc7, etc2Rgb, etc2Rgba, bc3, rgba32]) {
            if (canUse(t)) return finish(t);
         }
         return finish(rgba32);
      }

      // General LDR (albedo, emissive, ORM, alpha): prefer ASTC 4x4 / BC7 -> ETC2 -> BC3/BC1 -> ETC1 -> RGBA32
      for (const t of [astc4x4, bc7, hasAlpha ? etc2Rgba : etc2Rgb, etc2Rgba, hasAlpha ? bc3 : bc1, bc3, etc1, rgba32]) {
         if (canUse(t)) return finish(t);
      }
      return finish(rgba32);
   }

   _buildLdrTextureFromImageFile(M, img, fileBytes, sourceName, opts) {
      const t0 = performance.now();
      const srcW = img.getWidth();
      const srcH = img.getHeight();
      const numComps = opts._origNumComps || (typeof img.getNumComps === 'function' ? img.getNumComps() : 3);
      const normSwizzle = normalizeSwizzle(opts.swizzle);
      const hasAlpha = normSwizzle && typeof img.getSwizzledHasAlpha === 'function'
         ? !!img.getSwizzledHasAlpha(normSwizzle[0], normSwizzle[1], normSwizzle[2], normSwizzle[3])
         : !!img.getHasAlpha();
      const isAlphaPremultiplied = (typeof img.isAlphaPremultiplied === 'function') ? !!img.isAlphaPremultiplied() : false;
      const fmtCode = typeof img.getFormat === 'function' ? img.getFormat() : 0;
      const decCode = typeof img.getDecoder === 'function' ? img.getDecoder() : 0;
      const fileSRGB = typeof img.isSRGB === 'function' ? !!img.isSRGB() : true;
      const reportedBytes = opts._origByteLength || fileBytes;

      const dispName = opts._displayName || sourceName || 'buffer';
      if (!srcW || !srcH) {
         throw new Error('ImageFile has zero dimensions: ' + dispName);
      }
      if (typeof img.isHDR === 'function' && img.isHDR()) {
         throw new Error('HDR image files are not yet supported via ImageFile; use parseHDR() with linear float/half pixels: ' + dispName);
      }

      const role = (opts.role || 'auto').toLowerCase();
      const isNormalMap = (opts.isNormalMap === true || opts.isNormalMap === false) ? opts.isNormalMap : (role === 'normal');
      let isSRGB;
      if (opts.isSRGB === true || opts.isSRGB === false) {
         isSRGB = opts.isSRGB;
      } else if (isNormalMap || role === 'linear' || role === 'orm') {
         isSRGB = false;
      } else if (role === 'srgb' || role === 'albedo' || role === 'emissive') {
         isSRGB = true;
      } else {
         isSRGB = fileSRGB;
      }

      const target = this._selectLdrTarget(M, img, srcW, srcH, hasAlpha, isNormalMap, opts);
      const div4Mode = this._resolveDiv4Mode(M, target, srcW, srcH, opts);

      // Decode flags (including opt-in multithreaded global job pool + highQuality)
      const { flags: decodeFlags, threadsUsed } = this._buildDecodeFlags(M, opts);

      // Mipmap filter & fixup
      const filterEnum = M.image_mip_filter || {};
      const mipFilterVal = (opts.mipFilter === 'cr4' || opts.mipFilter === 1)
         ? getEnumVal(filterEnum, 'cCR4', 1)
         : getEnumVal(filterEnum, 'cBox', 0);

      const fixupEnum = M.image_mip_fixup || {};
      let mipFixupVal = getEnumVal(fixupEnum, 'cNone', 0);
      if (opts.mipFixup === 'normalize_xyz' || opts.mipFixup === 1 || (opts.mipFixup === 'auto' && isNormalMap)) {
         mipFixupVal = getEnumVal(fixupEnum, 'cNormalizeXYZ', 1);
      }

      let srgbMask;
      if (typeof opts.srgbMipMask === 'number' && Number.isFinite(opts.srgbMipMask)) {
         srgbMask = this._clampMipInt('srgbMipMask', opts.srgbMipMask, 0, 15, 0);
      } else {
         const maskRGB = (typeof M.cImageMipSRGBMaskRGB === 'number') ? M.cImageMipSRGBMaskRGB : 7;
         const maskNone = (typeof M.cImageMipSRGBMaskNone === 'number') ? M.cImageMipSRGBMaskNone : 0;
         srgbMask = (isSRGB && !isNormalMap) ? maskRGB : maskNone;
      }

      const maxMipsCap = (typeof M.cImageMaxMipLevels === 'number' && M.cImageMaxMipLevels > 0) ? M.cImageMaxMipLevels : 16;
      const maxLevels = opts.generateMipmaps === false ? 1 : this._clampMipInt('maxLevels', opts.maxLevels, 0, maxMipsCap, 0);
      const smallestDimension = this._clampMipInt('smallestDimension', opts.smallestDimension, 1, 16384, 1);

      const mipParams = {
         format: target.tf,
         flags: decodeFlags,
         yFlip: !!opts.yFlip,
         div4Mode,
         smallestDimension,
         maxLevels,
         srgbMask,
         fixup: mipFixupVal,
         filter: mipFilterVal,
      };
      if (normSwizzle) {
         mipParams.swizzle = normSwizzle;
      }

      if (typeof img.getMipChainInfo !== 'function' || typeof img.transcodeMipChain !== 'function') {
         throw new Error('WASM transcoder build does not expose ImageFile.getMipChainInfo()/transcodeMipChain().');
      }

      const chain = img.getMipChainInfo(mipParams);
      if (!chain || !chain.numLevels || !Array.isArray(chain.levels) || chain.levels.length === 0) {
         throw new Error('ImageFile.getMipChainInfo() failed for ' + target.label + ' (' + srcW + '×' + srcH + ') on ' + sourceName);
      }

      const dsts = [];
      let totalGpuBytes = 0;
      let transcodedTexels = 0;
      for (let i = 0; i < chain.numLevels; i++) {
         const lvl = chain.levels[i];
         const arr = new Uint8Array(lvl.sizeInBytes);
         dsts.push(arr);
         totalGpuBytes += lvl.sizeInBytes;
         transcodedTexels += lvl.width * lvl.height;
      }

      const ok = img.transcodeMipChain(dsts, mipParams, undefined);
      if (!ok) {
         throw new Error('ImageFile.transcodeMipChain() failed for ' + target.label + ' on ' + sourceName);
      }

      const mip0 = chain.levels[0];
      const mipmaps = [];
      for (let i = 0; i < chain.numLevels; i++) {
         const lvl = chain.levels[i];
         let data = dsts[i];
         if (!target.compressed && (target.type === THREE.UnsignedShort4444Type || target.type === THREE.UnsignedShort565Type)) {
            data = new Uint16Array(data.buffer, data.byteOffset, data.byteLength >> 1);
         }
         mipmaps.push({ data, width: lvl.width, height: lvl.height });
      }

      let texture;
      if (target.compressed) {
         texture = new THREE.CompressedTexture(mipmaps, mip0.width, mip0.height, target.threeFmt, target.type);
         texture.generateMipmaps = false;
      } else {
         texture = new THREE.DataTexture(mipmaps[0].data, mip0.width, mip0.height, target.threeFmt, target.type);
         texture.mipmaps = mipmaps;
         texture.generateMipmaps = false;
         texture.unpackAlignment = 1;
      }

      texture.flipY = false;
      texture.premultiplyAlpha = isAlphaPremultiplied;
      texture.minFilter = opts.minFilter || (mipmaps.length > 1 ? THREE.LinearMipmapLinearFilter : THREE.LinearFilter);
      texture.magFilter = opts.magFilter || THREE.LinearFilter;
      texture.wrapS = opts.wrapS || THREE.RepeatWrapping;
      texture.wrapT = opts.wrapT || THREE.RepeatWrapping;

      // Respect explicit THREE.NoColorSpace === ''
      if (typeof opts.colorSpace === 'string' && opts.colorSpace !== 'auto') {
         texture.colorSpace = opts.colorSpace;
      } else {
         texture.colorSpace = isSRGB ? THREE.SRGBColorSpace : THREE.NoColorSpace;
      }
      if (texture.colorSpace === THREE.SRGBColorSpace && (target.label === 'RGBA4444' || target.label === 'BC5' || target.label === 'BC4')) {
         this._log('warn', 'WebGL2 does not have hardware sRGB decode for ' + target.label + ' on ' + sourceName + '.');
      }

      const maxAniso = (this.caps && this.caps.maxAnisotropy) || 1;
      const reqAniso = (typeof opts.anisotropy === 'number' && Number.isFinite(opts.anisotropy)) ? opts.anisotropy : 4;
      texture.anisotropy = Math.max(1, Math.min(maxAniso, Math.floor(reqAniso)));
      texture.needsUpdate = true;

      const transcodeMs = performance.now() - t0;
      const fmtName = IMAGE_FORMAT_NAMES[fmtCode] || ('Image#' + fmtCode);
      const decName = DECODER_NAMES[decCode] || 'Wuffs';
      const compTag = numComps === 1 ? 'Gray' : (numComps === 4 ? 'RGBA' : (numComps === 3 ? 'RGB' : (numComps + 'ch')));
      const sourceTexels = srcW * srcH;

      const info = {
         container: 'image',
         sourceName: opts._displayName || sourceName || 'image',
         codec: fmtName + ' (' + compTag + ')',
         decoder: decName,
         targetLabel: target.label,
         targetFormat: target.tf,
         compressed: !!target.compressed,
         width: mip0.width,
         height: mip0.height,
         sourceWidth: srcW,
         sourceHeight: srcH,
         levels: mipmaps.length,
         totalLevels: mipmaps.length,
         layers: 1,
         totalLayers: 1,
         faces: 1,
         isVideo: false,
         isHDR: false,
         isSRGB,
         hasAlpha,
         isAlphaPremultiplied,
         isNormalMap,
         role,
         div4Padded: (mip0.width !== srcW || mip0.height !== srcH),
         mipFilter: mipFilterVal === 1 ? 'CR4' : 'Box',
         mipFixup: mipFixupVal === 1 ? 'NormalizeXYZ' : 'None',
         fileBytes: reportedBytes,
         gpuBytes: totalGpuBytes,
         totalTexels: sourceTexels,
         transcodedTexels,
         bitsPerPixel: (reportedBytes > 0 && sourceTexels > 0) ? (reportedBytes * 8) / sourceTexels : 0,
         gpuBitsPerPixel: (totalGpuBytes > 0 && transcodedTexels > 0) ? (totalGpuBytes * 8) / transcodedTexels : 0,
         threadsUsed,
         transcodeMs,
      };
      texture.userData.basisInfo = info;

      const onTx = (typeof opts.onTranscode === 'function') ? opts.onTranscode : this.onTranscode;
      if (typeof onTx === 'function') {
         try { onTx(info, texture); } catch (cbErr) {
            this._log('warn', 'onTranscode callback threw: ' + (cbErr && cbErr.message ? cbErr.message : cbErr));
         }
      }
      return texture;
   }

   _transcodeLdrBuffer(buffer, sourceName, opts) {
      if (this._disposed) throw new Error('BasisV3ImageLoader has been disposed.');
      const M = this.Module;
      if (!M) throw new Error('WASM transcoder module is not initialized.');
      if (typeof M.transcoderSupportsImageInput === 'function' && !M.transcoderSupportsImageInput()) {
         throw new Error('This WASM transcoder build was compiled without BASISU_IMAGE_INPUT.');
      }
      if (typeof M.ImageFile !== 'function') {
         throw new Error('WASM transcoder does not expose Module.ImageFile.');
      }
      const u8 = buffer instanceof Uint8Array
         ? buffer
         : (ArrayBuffer.isView(buffer)
            ? new Uint8Array(buffer.buffer, buffer.byteOffset, buffer.byteLength)
            : new Uint8Array(buffer));

      const fmtCode = (typeof opts.imageFormat === 'number')
         ? opts.imageFormat
         : detectImageFormatCode(M, u8, opts._displayName || sourceName);
      if (!fmtCode) {
         throw new Error('Unsupported or unrecognized image format: ' + (opts._displayName || sourceName || 'buffer'));
      }
      const decCode = this._resolveDecoderCode(M, opts);
      if (typeof M.isImageInputSupported === 'function') {
         const supported = (decCode > 0)
            ? M.isImageInputSupported(fmtCode, decCode)
            : M.isImageInputSupported(fmtCode);
         if (!supported) {
            const fname = IMAGE_FORMAT_NAMES[fmtCode] || ('format#' + fmtCode);
            const dname = DECODER_NAMES[decCode] || ('decoder#' + decCode);
            throw new Error('This WASM transcoder build does not support ' + fname + ' with decoder ' + dname + ' (' + (opts._displayName || sourceName || 'buffer') + ').');
         }
      }
      const dispName = opts._displayName || sourceName || 'buffer';
      const img = (decCode > 0) ? new M.ImageFile(u8, fmtCode, decCode) : new M.ImageFile(u8, fmtCode);
      try {
         if (!img.isValid()) {
            throw new Error('Invalid or unsupported image file: ' + dispName);
         }
         return this._buildLdrTextureFromImageFile(M, img, u8.byteLength, dispName, opts);
      } finally {
         try { img.close(); } catch (_) {}
         try { img.delete(); } catch (_) {}
      }
   }

   _transcodeLdrRGBA32(pixels, width, height, sourceName, opts) {
      if (this._disposed) throw new Error('BasisV3ImageLoader has been disposed.');
      const M = this.Module;
      if (!M || typeof M.ImageFile !== 'function' || typeof M.ImageFile.fromRGBA32 !== 'function') {
         throw new Error('WASM transcoder does not expose Module.ImageFile.fromRGBA32().');
      }
      const u8 = (pixels instanceof Uint8Array)
         ? pixels
         : (ArrayBuffer.isView(pixels)
            ? new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength)
            : new Uint8Array(pixels));
      const role = (opts.role || 'auto').toLowerCase();
      const isNormalMap = (opts.isNormalMap === true || opts.isNormalMap === false) ? opts.isNormalMap : (role === 'normal');
      const srgbArg = (opts.isSRGB === true || opts.isSRGB === false)
         ? opts.isSRGB
         : !(isNormalMap || role === 'linear' || role === 'orm');
      const img = M.ImageFile.fromRGBA32(u8, width, height, srgbArg);
      try {
         if (!img.isValid()) {
            throw new Error('ImageFile.fromRGBA32() rejected pixels (' + width + '×' + height + ')');
         }
         return this._buildLdrTextureFromImageFile(M, img, u8.byteLength, sourceName, opts);
      } finally {
         try { img.close(); } catch (_) {}
         try { img.delete(); } catch (_) {}
      }
   }

   _transcodeHdrPixels(pixels, width, height, numComps, sourceName, opts) {
      if (this._disposed) throw new Error('BasisV3ImageLoader has been disposed.');
      const M = this.Module;
      if (!M || typeof M.HDRImage !== 'function') {
         throw new Error('WASM transcoder does not expose Module.HDRImage.');
      }
      if (typeof M.transcoderSupportsHDRImageInput === 'function' && !M.transcoderSupportsHDRImageInput()) {
         throw new Error('This WASM transcoder build was compiled without BASISU_HDR_IMAGE_INPUT.');
      }
      const tag = Object.prototype.toString.call(pixels);
      const isHalf = (tag === '[object Uint16Array]');
      if (!isHalf && tag !== '[object Float32Array]') {
         throw new Error('parseHDR() expects Float32Array or Uint16Array (half-float) pixel data.');
      }
      const rowPitch = (typeof opts.rowPitch === 'number' && opts.rowPitch > 0) ? Math.floor(opts.rowPitch) : 0;
      const hdr = isHalf
         ? M.HDRImage.fromHalf(pixels, width, height, numComps, rowPitch)
         : M.HDRImage.fromFloat32(pixels, width, height, numComps, rowPitch);
      try {
         if (!hdr.isValid()) {
            throw new Error('HDRImage rejected pixel buffer (' + width + '×' + height + ', ' + numComps + 'ch)');
         }
         const t0 = performance.now();
         const TF = M.transcoder_texture_format;
         if (!this.caps && !this._warnedNoCaps) {
            this._warnedNoCaps = true;
            this._log('warn', 'detectSupport(renderer) was not called; falling back to uncompressed RGBA16F.');
         }
         const c = this.caps || {};
         const val = (k) => (TF && TF[k] !== undefined) ? TF[k].value : -1;
         const make = (label, tf, threeFmt, compressed, family, type = THREE.HalfFloatType) => ({
            label, tf, threeFmt, compressed, family, hdr: true, type,
         });
         const bc6h = c.bc6h ? make('BC6H', val('cTFBC6H'), THREE.RGB_BPTC_UNSIGNED_Format, true, 'bc') : null;
         const astcHdr4 = c.astcHdr ? make('ASTC HDR 4×4', val('cTFASTC_HDR_4x4_RGBA'), THREE.RGBA_ASTC_4x4_Format, true, 'astc') : null;
         const rgba16f = make('RGBA16F', val('cTFRGBA_HALF'), THREE.RGBAFormat, false, 'uncompressed');

         const isDiv4 = (width % 4 === 0) && (height % 4 === 0);
         const div4CanFix = (opts.div4Mode !== 'none' && opts.div4Mode !== 0);
         const canUse = (t) => {
            if (!t || t.tf < 0 || !t.threeFmt) return false;
            if (t.family === 'bc' && !isDiv4 && !div4CanFix) return false;
            return !!hdr.isTranscodeFormatSupported(t.tf);
         };
         const force = (opts.forceHdrTarget || 'auto').toLowerCase();
         let target = null;
         if (force === 'bc6h') {
            if (canUse(bc6h)) target = bc6h;
            else this._log('warn', 'Forced HDR target BC6H is not supported on this GPU/dimensions; falling back to Auto.');
         } else if (force === 'astc_hdr_4x4' || force === 'astc_hdr') {
            if (canUse(astcHdr4)) target = astcHdr4;
            else this._log('warn', 'Forced HDR target ASTC HDR 4×4 is not supported on this GPU; falling back to Auto.');
         } else if (force === 'rgba16f') {
            if (canUse(rgba16f)) target = rgba16f;
         } else if (force !== 'auto') {
            this._log('warn', 'Unknown forceHdrTarget "' + opts.forceHdrTarget + '"; falling back to Auto.');
         }
         if (!target) {
            for (const cand of [astcHdr4, bc6h, rgba16f]) {
               if (canUse(cand)) { target = cand; break; }
            }
         }
         if (!target) target = rgba16f;
         if (typeof opts.selectTarget === 'function') {
            const custom = opts.selectTarget(
               { container: 'hdr_image', width, height, isHDR: true, hasAlpha: false, isNormalMap: false, role: opts.role },
               target,
               { caps: c, Module: M, canUse, make, isDiv4 }
            );
            if (custom && custom.tf >= 0 && custom.threeFmt) target = custom;
         }

         const { flags: decodeFlags, threadsUsed } = this._buildDecodeFlags(M, opts);
         const div4Mode = this._resolveDiv4Mode(M, target, width, height, opts);
         const maxMipsCap = (typeof M.cImageMaxMipLevels === 'number' && M.cImageMaxMipLevels > 0) ? M.cImageMaxMipLevels : 16;
         const mipParams = {
            format: target.tf,
            flags: decodeFlags,
            yFlip: !!opts.yFlip,
            div4Mode,
            smallestDimension: this._clampMipInt('smallestDimension', opts.smallestDimension, 1, 16384, 1),
            maxLevels: opts.generateMipmaps === false ? 1 : this._clampMipInt('maxLevels', opts.maxLevels, 0, maxMipsCap, 0),
         };
         const chain = hdr.getMipChainInfo(mipParams);
         if (!chain || !chain.numLevels) {
            throw new Error('HDRImage.getMipChainInfo() failed for ' + target.label);
         }
         const dsts = [];
         let totalGpuBytes = 0;
         let transcodedTexels = 0;
         for (let i = 0; i < chain.numLevels; i++) {
            dsts.push(new Uint8Array(chain.levels[i].sizeInBytes));
            totalGpuBytes += chain.levels[i].sizeInBytes;
            transcodedTexels += chain.levels[i].width * chain.levels[i].height;
         }
         if (!hdr.transcodeMipChain(dsts, mipParams, undefined)) {
            throw new Error('HDRImage.transcodeMipChain() failed for ' + target.label);
         }
         const mip0 = chain.levels[0];
         const mipmaps = chain.levels.map((lvl, i) => ({
            data: target.compressed ? dsts[i] : new Uint16Array(dsts[i].buffer, dsts[i].byteOffset, dsts[i].byteLength >> 1),
            width: lvl.width,
            height: lvl.height,
         }));
         let texture;
         if (target.compressed) {
            texture = new THREE.CompressedTexture(mipmaps, mip0.width, mip0.height, target.threeFmt, target.type);
         } else {
            texture = new THREE.DataTexture(mipmaps[0].data, mip0.width, mip0.height, target.threeFmt, target.type);
            texture.mipmaps = mipmaps;
            texture.unpackAlignment = 1;
         }
         texture.generateMipmaps = false;
         texture.flipY = false;
         texture.minFilter = opts.minFilter || (mipmaps.length > 1 ? THREE.LinearMipmapLinearFilter : THREE.LinearFilter);
         texture.magFilter = opts.magFilter || THREE.LinearFilter;
         texture.wrapS = opts.wrapS || THREE.RepeatWrapping;
         texture.wrapT = opts.wrapT || THREE.RepeatWrapping;
         if (typeof opts.colorSpace === 'string' && opts.colorSpace !== 'auto') {
            texture.colorSpace = opts.colorSpace;
         } else {
            texture.colorSpace = THREE.LinearSRGBColorSpace;
         }
         const maxAniso = (this.caps && this.caps.maxAnisotropy) || 1;
         const reqAniso = (typeof opts.anisotropy === 'number' && Number.isFinite(opts.anisotropy)) ? opts.anisotropy : 4;
         texture.anisotropy = Math.max(1, Math.min(maxAniso, Math.floor(reqAniso)));
         texture.needsUpdate = true;

         const sourceTexels = width * height;
         const info = {
            container: 'hdr_image',
            sourceName: opts._displayName || sourceName || 'hdr',
            codec: isHalf ? 'HDR Half' : 'HDR Float32',
            decoder: 'Direct',
            targetLabel: target.label,
            targetFormat: target.tf,
            compressed: !!target.compressed,
            width: mip0.width,
            height: mip0.height,
            sourceWidth: width,
            sourceHeight: height,
            levels: mipmaps.length,
            totalLevels: mipmaps.length,
            layers: 1,
            totalLayers: 1,
            faces: 1,
            isVideo: false,
            isHDR: true,
            isSRGB: false,
            hasAlpha: false,
            isNormalMap: false,
            div4Padded: (mip0.width !== width || mip0.height !== height),
            fileBytes: pixels.byteLength,
            gpuBytes: totalGpuBytes,
            totalTexels: sourceTexels,
            transcodedTexels,
            bitsPerPixel: (pixels.byteLength * 8) / sourceTexels,
            gpuBitsPerPixel: (totalGpuBytes * 8) / transcodedTexels,
            threadsUsed,
            transcodeMs: performance.now() - t0,
         };
         texture.userData.basisInfo = info;
         const onTx = (typeof opts.onTranscode === 'function') ? opts.onTranscode : this.onTranscode;
         if (typeof onTx === 'function') {
            try { onTx(info, texture); } catch (cbErr) {
               this._log('warn', 'onTranscode callback threw: ' + (cbErr && cbErr.message ? cbErr.message : cbErr));
            }
         }
         return texture;
      } finally {
         try { hdr.close(); } catch (_) {}
         try { hdr.delete(); } catch (_) {}
      }
   }
}
