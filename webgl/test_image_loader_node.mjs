#!/usr/bin/env node
/**
 * Offline zero-dependency Node.js unit & WASM integration tests for:
 *   - webgl/gltf/basis_v3_image_loader.js (ImageFile, HDRImage, glTF plugin, roles, browser fallback)
 *   - webgl/gltf/basis_v3_ktx2_loader.js  (ASTC force-deblock step-down, decode flags, Batch A startup fault-injection)
 *
 * Works completely offline with zero node_modules/ via Node's module.registerHooks / module.register.
 * Copyright (C) 2026 Binomial LLC. Licensed under the Apache License, Version 2.0 (see LICENSE).
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import moduleAPI, { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);
const REPO_ROOT = path.resolve(__dirname, '..');
const FIXTURES = path.join(REPO_ROOT, 'test_files', 'image_input');
const TX_ST_PATH = path.join(__dirname, 'transcoder', 'build', 'basis_transcoder.js');
const require = createRequire(import.meta.url);

// ---------------------------------------------------------------------------
// 1. Offline minimal Three.js r174 mock registered before dynamic import()
// ---------------------------------------------------------------------------
const THREE_MOCK_SRC = `
export const REVISION = '174';
export const UnsignedByteType = 1009;
export const UnsignedShort4444Type = 1017;
export const UnsignedShort565Type = 1019;
export const HalfFloatType = 1016;
export const RGBAFormat = 1023;
export const RGBA_ASTC_4x4_Format = 37808;
export const RGBA_ASTC_5x4_Format = 37809;
export const RGBA_ASTC_5x5_Format = 37810;
export const RGBA_ASTC_6x5_Format = 37811;
export const RGBA_ASTC_6x6_Format = 37812;
export const RGBA_ASTC_8x5_Format = 37813;
export const RGBA_ASTC_8x6_Format = 37814;
export const RGBA_ASTC_8x8_Format = 37815;
export const RGBA_ASTC_10x5_Format = 37816;
export const RGBA_ASTC_10x6_Format = 37817;
export const RGBA_ASTC_10x8_Format = 37818;
export const RGBA_ASTC_10x10_Format = 37819;
export const RGBA_ASTC_12x10_Format = 37820;
export const RGBA_ASTC_12x12_Format = 37821;
export const RGBA_BPTC_Format = 36492;
export const RGB_BPTC_UNSIGNED_Format = 36495;
export const RED_GREEN_RGTC2_Format = 36285;
export const RED_RGTC1_Format = 36283;
export const RGBA_S3TC_DXT5_Format = 33779;
export const RGBA_S3TC_DXT3_Format = 33778;
export const RGB_S3TC_DXT1_Format = 33776;
export const RGBA_ETC2_EAC_Format = 37496;
export const RGB_ETC2_Format = 37492;
export const RGBA_PVRTC_4BPPV1_Format = 35842;
export const RGB_PVRTC_4BPPV1_Format = 35840;
export const SRGBColorSpace = 'srgb';
export const NoColorSpace = '';
export const LinearSRGBColorSpace = 'srgb-linear';
export const LinearFilter = 1006;
export const NearestFilter = 1003;
export const LinearMipmapLinearFilter = 1008;
export const NearestMipmapLinearFilter = 1007;
export const NearestMipmapNearestFilter = 1004;
export const RepeatWrapping = 1000;
export const ClampToEdgeWrapping = 1001;
export const EquirectangularReflectionMapping = 303;
export const CubeReflectionMapping = 301;
export class LoadingManager {
  constructor(onLoad, onProgress, onError) {
    this.onLoad = onLoad;
    this.onProgress = onProgress;
    this.onError = onError;
    this.itemsLoaded = 0;
    this.itemsTotal = 0;
    this.isLoading = false;
  }
  itemStart(url) {
    this.itemsTotal++;
    this.isLoading = true;
  }
  itemEnd(url) {
    this.itemsLoaded++;
    if (this.itemsLoaded === this.itemsTotal) {
      this.isLoading = false;
      if (typeof this.onLoad === 'function') this.onLoad();
    }
  }
  itemError(url) {
    if (typeof this.onError === 'function') this.onError(url);
  }
  getHandler() { return null; }
}
export const DefaultLoadingManager = new LoadingManager();
export class Loader {
  constructor(manager) {
    this.manager = manager || DefaultLoadingManager;
    this.path = '';
    this.resourcePath = '';
    this.crossOrigin = 'anonymous';
    this.requestHeader = {};
    this.withCredentials = false;
  }
  setPath(p) { this.path = p; return this; }
  setResourcePath(p) { this.resourcePath = p; return this; }
  setCrossOrigin(v) { this.crossOrigin = v; return this; }
  setRequestHeader(v) { this.requestHeader = v; return this; }
  setWithCredentials(v) { this.withCredentials = v; return this; }
}
export class FileLoader extends Loader {
  load(url, onLoad, onProgress, onError) {
    const mgr = this.manager;
    if (typeof FileLoader.mockHandler === 'function') {
      mgr.itemStart(url);
      FileLoader.mockHandler(
        url,
        (buf) => {
          if (onLoad) onLoad(buf);
          mgr.itemEnd(url);
        },
        (err) => {
          // Match Three.js r174 FileLoader ordering: onError -> itemError -> itemEnd (microtask)
          if (onError) onError(err);
          mgr.itemError(url);
          queueMicrotask(() => mgr.itemEnd(url));
        }
      );
      return;
    }
    if (onError) onError(new Error('FileLoader stub called in Node test for ' + url));
  }
  setResponseType(t) { this.responseType = t; return this; }
}
FileLoader.mockHandler = null;
export class Texture {
  constructor(image = null) {
    this.image = image;
    this.mipmaps = [];
    this.generateMipmaps = true;
    this.minFilter = LinearMipmapLinearFilter;
    this.magFilter = LinearFilter;
    this.wrapS = ClampToEdgeWrapping;
    this.wrapT = ClampToEdgeWrapping;
    this.flipY = true;
    this.colorSpace = NoColorSpace;
    this.anisotropy = 1;
    this.needsUpdate = false;
    this.userData = {};
  }
  dispose() {}
}
export class CompressedTexture extends Texture {
  constructor(mipmaps, width, height, format, type) {
    super({ width, height });
    this.isCompressedTexture = true;
    this.mipmaps = mipmaps;
    this.format = format;
    this.type = type;
    this.generateMipmaps = false;
  }
}
export class CompressedArrayTexture extends CompressedTexture {
  constructor(mipmaps, width, height, depth, format, type) {
    super(mipmaps, width, height, format, type);
    this.isCompressedArrayTexture = true;
    this.image = { width, height, depth };
  }
}
export class CompressedCubeTexture extends CompressedTexture {
  constructor(images, format, type) {
    super([], images[0]?.width || 0, images[0]?.height || 0, format, type);
    this.isCompressedCubeTexture = true;
    this.images = images;
  }
}
export class DataTexture extends Texture {
  constructor(data, width, height, format, type) {
    super({ data, width, height });
    this.isDataTexture = true;
    this.format = format;
    this.type = type;
  }
}
export class DataArrayTexture extends DataTexture {
  constructor(data, width, height, depth) {
    super(data, width, height, RGBAFormat, UnsignedByteType);
    this.isDataArrayTexture = true;
    this.image = { data, width, height, depth };
  }
}
export class CubeTexture extends Texture {
  constructor(images = []) {
    super(images);
    this.isCubeTexture = true;
    this.images = images;
  }
}
`;

const THREE_DATA_URL = 'data:text/javascript;base64,' + Buffer.from(THREE_MOCK_SRC, 'utf8').toString('base64');

if (typeof moduleAPI.registerHooks === 'function') {
  moduleAPI.registerHooks({
    resolve(specifier, context, nextResolve) {
      if (specifier === 'three') return { url: THREE_DATA_URL, shortCircuit: true };
      return nextResolve(specifier, context);
    },
  });
} else if (typeof moduleAPI.register === 'function') {
  const hookSrc = `export async function resolve(s, c, n) { if (s === 'three') return { url: ${JSON.stringify(THREE_DATA_URL)}, shortCircuit: true }; return n(s, c); }`;
  moduleAPI.register('data:text/javascript;base64,' + Buffer.from(hookSrc, 'utf8').toString('base64'));
} else {
  throw new Error('Node.js >= 20.6 required for module.register / module.registerHooks');
}

const THREE = await import('three');
const { BasisV3KTX2Loader } = await import('./gltf/basis_v3_ktx2_loader.js');
const { BasisV3ImageLoader } = await import('./gltf/basis_v3_image_loader.js');

const CAPS_BC7 = {
  astcLdr: false, astcHdr: false, bc7: true, bc6h: true,
  s3tc: true, s3tcSrgb: true, rgtc: true, etc2: false, pvrtc: false,
  halfFloat: true, halfFloatLinear: true, maxAnisotropy: 16,
};
const CAPS_ASTC_ONLY = {
  astcLdr: true, astcHdr: true, bc7: false, bc6h: false,
  s3tc: false, s3tcSrgb: false, rgtc: false, etc2: true, pvrtc: false,
  halfFloat: true, halfFloatLinear: true, maxAnisotropy: 16,
};

let passCount = 0;
function pass(msg) {
  passCount++;
  console.log('  [PASS] ' + msg);
}

// ---------------------------------------------------------------------------
// 2. Load real in-tree ST WASM transcoder module
// ---------------------------------------------------------------------------
assert(fs.existsSync(TX_ST_PATH), `Missing ST transcoder module: ${TX_ST_PATH}`);
const BASIS = require(TX_ST_PATH);
const M = await BASIS();
M.initializeBasis();
assert(M.HEAP8 instanceof Int8Array, 'ST transcoder missing HEAP8');
assert(M.BASISU_WASM_PTHREAD_POOL_SIZE === 0, 'ST transcoder pool size must be 0');
assert(M.transcoderSupportsImageInput() === true, 'Default transcoder must have BASISU_IMAGE_INPUT=ON');

function makeImageLoader(caps = CAPS_BC7, mod = M) {
  const ktx2 = new BasisV3KTX2Loader();
  ktx2.Module = mod;
  ktx2.caps = Object.assign({}, caps);
  ktx2.runtimeInfo = { threaded: false, workers: 0, poolMax: 0 };
  ktx2._initPromise = Promise.resolve(mod);
  return new BasisV3ImageLoader().shareFrom(ktx2);
}

// ---------------------------------------------------------------------------
// 3. Real WASM ImageFile format tests (checked-in test_files/image_input/*)
// ---------------------------------------------------------------------------
console.log('--- [1/4] BasisV3ImageLoader real WASM ImageFile & HDRImage tests ---');
{
  const loader = makeImageLoader(CAPS_BC7);
  const cases = [
    { file: 'k23_64x48.jpg',          codec: /^JPEG /,  srgb: true  },
    { file: 'k23_64x48_lossless.webp', codec: /^WebP /,  srgb: true  },
    { file: 'k23_61x37.png',          codec: /^PNG /,   srgb: true  },
    { file: 'k23_61x37.qoi',          codec: /^QOI /,   srgb: true  },
    { file: 'k23_61x37.bmp',          codec: /^BMP /,   srgb: true  },
    { file: 'k23_61x37.tga',          codec: /^TGA /,   srgb: true  },
    { file: 'k23_61x37_pal.gif',      codec: /^GIF /,   srgb: true  },
  ];
  for (const tc of cases) {
    const p = path.join(FIXTURES, tc.file);
    assert(fs.existsSync(p), `Missing fixture: ${p}`);
    const bytes = new Uint8Array(fs.readFileSync(p));
    const tex = await loader.parseAsync(bytes, tc.file);
    const info = tex.userData.basisInfo;
    assert(info && info.container === 'image', `${tc.file} missing basisInfo`);
    assert(tc.codec.test(info.codec), `${tc.file} unexpected codec: ${info.codec}`);
    assert.equal(info.targetLabel, 'BC7', `${tc.file} targetLabel=${info.targetLabel}`);
    assert.equal(info.isSRGB, tc.srgb, `${tc.file} isSRGB`);
    assert(tex.mipmaps.length > 1, `${tc.file} expected mip chain`);
    pass(`ImageFile ${tc.file} -> ${info.codec} -> ${info.targetLabel} (${info.width}x${info.height}, ${tex.mipmaps.length} mips)`);
  }

  // Raw LDR parsePixels: 1ch/2ch/3ch/4ch + default isSRGB + isNormalMap: 'auto' | boolean
  const rgba16 = new Uint8Array(16 * 16 * 4).fill(128);
  const tDef = await loader.parsePixels(rgba16, 16, 16);
  assert.equal(tDef.userData.basisInfo.isSRGB, true, 'default parsePixels must be sRGB');
  assert.equal(tDef.userData.basisInfo.isNormalMap, false, 'default parsePixels must not be normal');

  const tNorm = await loader.parsePixels(rgba16, 16, 16, { role: 'normal' });
  assert.equal(tNorm.userData.basisInfo.isSRGB, false, 'role=normal must be linear');
  assert.equal(tNorm.userData.basisInfo.isNormalMap, true, 'role=normal must set isNormalMap');
  assert.equal(tNorm.userData.basisInfo.mipFixup, 'NormalizeXYZ');

  const tOptOut = await loader.parsePixels(rgba16, 16, 16, { role: 'normal', isNormalMap: false });
  assert.equal(tOptOut.userData.basisInfo.isNormalMap, false, 'explicit isNormalMap:false must override role=normal');
  assert.equal(tOptOut.userData.basisInfo.isSRGB, true, 'explicit isNormalMap:false with auto isSRGB defaults to sRGB');

  // 1ch non-div-4 auto promotion + swizzle
  const gray13x11 = new Uint8Array(13 * 11).fill(200);
  const tGray = await loader.parsePixels(gray13x11, 13, 11, { isSRGB: false, swizzle: 'rrr1' });
  assert.equal(tGray.userData.basisInfo.width, 16);
  assert.equal(tGray.userData.basisInfo.height, 12);
  assert.equal(tGray.userData.basisInfo.targetLabel, 'BC7');
  pass('parsePixels LDR (default sRGB, role=normal, isNormalMap:false opt-out, 1ch non-div4 swizzle)');

  // Error message check for auto-channel byte mismatch (#10)
  await assert.rejects(
    () => loader.parsePixels(new Uint8Array(10), 4, 4),
    (err) => err.message.includes('valid 1/2/3/4-channel byte count (16..64 bytes)') && err.message.includes('(auto)')
  );
  pass('expandLdrPixelsToRGBA32 clean auto-channel error message');

  // Error message uses _displayName instead of blob: URL (#10)
  const logs = [];
  loader.onLog = (lvl, msg) => logs.push({ lvl, msg });
  await assert.rejects(
    () => loader.parseAsync(new Uint8Array([0xFF, 0xD8, 0xFF, 0x00, 0x01, 0x02]), 'blob:http://localhost/abc-123', { _displayName: 'corrupt_albedo.jpg' }),
    (err) => err.message.includes('corrupt_albedo.jpg') && !err.message.includes('blob:http://')
  );
  assert(logs.some((l) => l.msg.includes('corrupt_albedo.jpg') && !l.msg.includes('blob:http://')), 'parse() log should use _displayName');
  loader.onLog = null;
  pass('parse() & _transcodeLdrBuffer() error messages use _displayName');

  // HDR Float32 & non-div4 auto vs div4Mode=none
  const hdr13x11 = new Float32Array(13 * 11 * 3).fill(1.5);
  const tHdrAuto = await loader.parsePixels(hdr13x11, 13, 11, { channels: 3 });
  assert.equal(tHdrAuto.userData.basisInfo.targetLabel, 'BC6H');
  assert.equal(tHdrAuto.userData.basisInfo.width, 16);
  assert.equal(tHdrAuto.userData.basisInfo.height, 12);
  const tHdrNone = await loader.parsePixels(hdr13x11, 13, 11, { channels: 3, div4Mode: 'none' });
  assert.equal(tHdrNone.userData.basisInfo.targetLabel, 'RGBA16F');
  assert.equal(tHdrNone.userData.basisInfo.width, 13);
  assert.equal(tHdrNone.userData.basisInfo.height, 11);
  pass('HDRImage Float32 non-div4 auto (BC6H 16x12) & explicit div4Mode=none (RGBA16F 13x11)');
}

// ---------------------------------------------------------------------------
// 4. createGLTFPlugin() — PBR roles (#3), EXT_materials_bump, & browser fallback (#2)
// ---------------------------------------------------------------------------
console.log('--- [2/4] BasisV3ImageLoader createGLTFPlugin roles & browser fallback tests ---');
{
  const loader = makeImageLoader(CAPS_BC7);
  const jpgBytes = new Uint8Array(fs.readFileSync(path.join(FIXTURES, 'k23_64x48.jpg')));
  const webpBytes = new Uint8Array(fs.readFileSync(path.join(FIXTURES, 'k23_64x48_lossless.webp')));

  // Build a mock GLTFParser exercising role inference across core + EXT_materials_bump + unknown vendor ext
  const mockJson = {
    images: [
      { name: 'albedo.jpg', mimeType: 'image/jpeg' },
      { name: 'bump.jpg',   mimeType: 'image/jpeg' },
      { name: 'custom.jpg', mimeType: 'image/jpeg' },
      { name: 'jxl.jxl',    mimeType: 'image/jxl'  },
      { name: 'corrupt.jpg', mimeType: 'image/jpeg' },
      { name: 'webp_only.webp', mimeType: 'image/webp' },
      { name: 'diff_trans_color.jpg', mimeType: 'image/jpeg' },
      { name: 'missing_404.jpg', mimeType: 'image/jpeg' },
    ],
    textures: [
      { source: 0 },
      { source: 1 },
      { source: 2 },
      { source: 3 },
      { source: 4 },
      { extensions: { EXT_texture_webp: { source: 5 } } }, // WebP-only (no textureDef.source!)
      { source: 6 },
      { source: 7 },
      { source: 0, extensions: { EXT_texture_webp: { source: 5 } } }, // Dual-source WebP + JPEG fallback
    ],
    materials: [{
      pbrMetallicRoughness: { baseColorTexture: { index: 0 } },
      extensions: {
        EXT_materials_bump: { bumpTexture: { index: 1 } },
        EXT_vendor_custom_data: { dataTexture: { index: 2 } },
        KHR_materials_diffuse_transmission: { diffuseTransmissionColorTexture: { index: 6 } },
      },
    }],
  };

  function makeMockParser(fbLoader, manager = null) {
    return {
      json: mockJson,
      options: { manager },
      textureLoader: fbLoader,
      loadTextureImage(texIdx, srcIdx, ldr) {
        return new Promise((resolve) => {
          ldr.load(
            'mock://img/' + srcIdx,
            (tex) => {
              // Simulate GLTFLoader.loadTextureImage behavior on unwrapped/DataTexture vs browser Texture
              if (!tex.isCompressedTexture) tex.generateMipmaps = true;
              resolve(tex);
            },
            undefined,
            () => resolve(null) // matches GLTFLoader .catch(() => null)!
          );
        });
      },
    };
  }

  // Serve fixture buffers through real THREE.FileLoader (exercises real BasisV3ImageLoader.prototype.load & LoadingManager!)
  THREE.FileLoader.mockHandler = (url, onLoad, onError) => {
    queueMicrotask(() => {
      if (url === 'mock://img/4') {
        onLoad(new Uint8Array([0xFF, 0xD8, 0xFF, 0x00]).buffer);
      } else if (url === 'mock://img/7') {
        onError(new Error('HTTP 404 Not Found'));
      } else if (url === 'mock://img/5') {
        onLoad(webpBytes.buffer.slice(webpBytes.byteOffset, webpBytes.byteOffset + webpBytes.byteLength));
      } else {
        onLoad(jpgBytes.buffer.slice(jpgBytes.byteOffset, jpgBytes.byteOffset + jpgBytes.byteLength));
      }
    });
  };

  try {
    // (a) Role inference: albedo=sRGB, EXT_materials_bump=linear, unknown vendor ext=linear, diffuseTransmissionColor=sRGB
  const parserTex = makeMockParser({
    isImageBitmapLoader: false,
    load(url, onLoad) {
      const t = new THREE.Texture({ src: url });
      t.userData.decodedBy = 'TextureLoader';
      onLoad(t);
    },
  });
  const plugin = loader.createGLTFPlugin(parserTex);

  const tAlbedo = await plugin.loadTexture(0);
  assert.equal(tAlbedo.userData.basisInfo.isSRGB, true, 'baseColor must be sRGB');
  assert.equal(tAlbedo.colorSpace, THREE.SRGBColorSpace);

  const tBump = await plugin.loadTexture(1);
  assert.equal(tBump.userData.basisInfo.isSRGB, false, 'EXT_materials_bump.bumpTexture must be linear');
  assert.equal(tBump.colorSpace, THREE.NoColorSpace);

  const tCustom = await plugin.loadTexture(2);
  assert.equal(tCustom.userData.basisInfo.isSRGB, false, 'unknown glTF extension slot must default to linear');
  assert.equal(tCustom.colorSpace, THREE.NoColorSpace);

  const tDiffTransColor = await plugin.loadTexture(6);
  assert.equal(tDiffTransColor.userData.basisInfo.isSRGB, true, 'KHR_materials_diffuse_transmission color must be sRGB');
  pass('createGLTFPlugin roles: baseColor=sRGB, EXT_materials_bump=linear, unknown=linear, diffuseTransmissionColor=sRGB');

  // (b) Sync fallback for unsupported MIME (image/jxl on default Wuffs build) -> returns null directly
  const jxlRes = plugin.loadTexture(3);
  assert.equal(jxlRes, null, 'Unsupported image/jxl must return null synchronously for GLTFLoader browser fallback');
  pass('createGLTFPlugin sync fallback returns null for unsupported image/jxl');

  // (c) Runtime decode failure inside shimLoader -> TextureLoader fallback (preserves generateMipmaps = true!)
  const tFallbackTex = await plugin.loadTexture(4);
  assert(tFallbackTex !== null, 'Corrupt JPEG fallback must not return null');
  assert.equal(tFallbackTex.userData.decodedBy, 'TextureLoader');
  assert.equal(tFallbackTex.generateMipmaps, true, 'Browser-fallback texture must preserve generateMipmaps=true');
  assert.equal(tFallbackTex.minFilter, THREE.LinearMipmapLinearFilter, 'Browser-fallback texture must preserve mipmap minFilter');
  pass('createGLTFPlugin runtime fallback via TextureLoader preserves generateMipmaps & minFilter');

  // (d) Runtime decode failure with ImageBitmapLoader (modern browsers) -> wraps ImageBitmap in THREE.Texture!
  const parserBmp = makeMockParser({
    isImageBitmapLoader: true,
    load(url, onLoad) {
      onLoad({ width: 64, height: 48, _fakeImageBitmap: true });
    },
  });
  const pluginBmp = loader.createGLTFPlugin(parserBmp);
  const tFallbackBmp = await pluginBmp.loadTexture(4);
  assert(tFallbackBmp instanceof THREE.Texture, 'ImageBitmapLoader result must be wrapped in THREE.Texture');
  assert.equal(tFallbackBmp.image._fakeImageBitmap, true);
  assert.equal(tFallbackBmp.needsUpdate, true);
  assert.equal(tFallbackBmp.generateMipmaps, true);
  pass('createGLTFPlugin runtime fallback wraps ImageBitmapLoader output in THREE.Texture');

  // (e) EXT_texture_webp fallback on WebP-only GLB, warm dual-source, AND cold-start (!Module) dual-source when WASM lacks WebP
  const mockNoWebpMod = Object.assign(Object.create(Object.getPrototypeOf(M)), M, {
    transcoderSupportsImageInput: () => true,
    isImageInputSupported: (fmt) => fmt !== M.image_format.cWebP.value,
    image_format: M.image_format,
  });
  const loaderNoWebp = makeImageLoader(CAPS_BC7, mockNoWebpMod);
  const webpPlugin = loaderNoWebp.createGLTFPlugin(parserBmp, null, 'EXT_texture_webp');
  const tWebpFb = await webpPlugin.loadTexture(5);
  assert(tWebpFb instanceof THREE.Texture && tWebpFb.image._fakeImageBitmap === true, 'WebP-only GLB must fall back via shimLoader when WASM lacks WebP');
  const tDualSrc = await webpPlugin.loadTexture(8);
  assert(tDualSrc instanceof THREE.CompressedTexture && tDualSrc.userData.basisInfo, 'Dual-source EXT_texture_webp + textureDef.source must decode fallback JPEG via WASM when WASM lacks WebP');

  // Cold-start dual-source: loader starts with Module === null, awaits init(), chooses JPEG fallback,
  // AND keeps LoadingManager busy across init() so onLoad fires once (after decode completes, never prematurely)
  {
    let coldLoads = 0;
    let coldErrors = 0;
    let initFinished = false;
    let onLoadBeforeInit = false;
    const coldMgr = new THREE.LoadingManager(
      () => {
        coldLoads++;
        if (!initFinished) onLoadBeforeInit = true;
      },
      undefined,
      () => { coldErrors++; }
    );
    const coldKtx2 = new BasisV3KTX2Loader(coldMgr);
    coldKtx2.caps = Object.assign({}, CAPS_BC7);
    coldKtx2.runtimeInfo = { threaded: false, workers: 0, poolMax: 0 };
    coldKtx2.init = () => new Promise((resolve) => setTimeout(() => {
      initFinished = true;
      coldKtx2.Module = mockNoWebpMod;
      resolve(mockNoWebpMod);
    }, 15));
    const coldLoader = new BasisV3ImageLoader(coldMgr).shareFrom(coldKtx2);
    const coldParser = makeMockParser(parserBmp.textureLoader, coldMgr);
    // Simulate GLTFLoader.load() ending the outer GLB item synchronously while cold init() is pending
    coldMgr.itemStart('dual.glb');
    const coldPlugin = coldLoader.createGLTFPlugin(coldParser, null, 'EXT_texture_webp');
    const coldPromise = coldPlugin.loadTexture(8);
    coldMgr.itemEnd('dual.glb');
    const tColdDual = await coldPromise;
    assert(tColdDual instanceof THREE.CompressedTexture && tColdDual.userData.basisInfo, 'Cold-start dual-source EXT_texture_webp must await init() and decode fallback JPEG via WASM');
    assert.equal(coldErrors, 0, 'Cold-start dual-source EXT_texture_webp must report 0 LoadingManager errors');
    assert.equal(onLoadBeforeInit, false, 'LoadingManager.onLoad must NOT fire prematurely while cold init() is pending');
    assert.equal(coldLoads, 1, 'LoadingManager.onLoad must fire exactly once on cold-start dual-source EXT_texture_webp');
  }
  pass('EXT_texture_webp handles WebP-only, warm dual-source, and cold-start dual-source (with single LoadingManager.onLoad) when BASISU_SUPPORT_WEBP=OFF');

  // (f) Real LoadingManager + FileLoader: WASM decode failure -> async browser fallback must fire onLoad ONCE (after fallback) & onError 0 times
  {
    let mgrErrors = 0;
    let mgrLoads = 0;
    let fbFinished = false;
    let onLoadFiredBeforeFb = false;
    const mgr = new THREE.LoadingManager(
      () => {
        mgrLoads++;
        if (!fbFinished) onLoadFiredBeforeFb = true;
      },
      undefined,
      () => { mgrErrors++; }
    );
    const asyncFbLoader = {
      isImageBitmapLoader: false,
      load(url, onLoad) {
        mgr.itemStart(url);
        setTimeout(() => {
          fbFinished = true;
          const t = new THREE.Texture({ src: url });
          t.userData.decodedBy = 'AsyncTextureLoader';
          onLoad(t);
          mgr.itemEnd(url);
        }, 15);
      },
    };
    const pMgr = makeMockParser(asyncFbLoader, mgr);
    const plMgr = loader.createGLTFPlugin(pMgr);
    const tex = await plMgr.loadTexture(4);
    assert(tex && tex.userData.decodedBy === 'AsyncTextureLoader');
    assert.equal(mgrErrors, 0, 'Recovered browser fallback must report 0 LoadingManager errors');
    assert.equal(onLoadFiredBeforeFb, false, 'LoadingManager.onLoad must NOT fire prematurely before fallback completes');
    assert.equal(mgrLoads, 1, 'LoadingManager.onLoad must fire exactly once');
    pass('LoadingManager: recovered browser fallback fires onLoad once (after fallback) and 0 errors');
  }

  // (g) Real LoadingManager + FileLoader HTTP 404: must NOT retry in fbLoader, must report exactly 1 error, and direct load() must NOT mutate err
  {
    let mgrErrors = 0;
    let mgrLoads = 0;
    let fbCalls = 0;
    const mgr = new THREE.LoadingManager(() => { mgrLoads++; }, undefined, () => { mgrErrors++; });
    const fbSpy = {
      isImageBitmapLoader: false,
      load(url, onLoad, onProgress, onError) {
        fbCalls++;
        mgr.itemStart(url);
        mgr.itemError(url);
        mgr.itemEnd(url);
        if (onError) onError(new Error('duplicate 404'));
      },
    };
    const p404 = makeMockParser(fbSpy, mgr);
    const pl404 = loader.createGLTFPlugin(p404);
    const tex404 = await pl404.loadTexture(7);
    await new Promise((r) => queueMicrotask(r));
    assert.equal(tex404, null, '404 image must resolve to null');
    assert.equal(fbCalls, 0, 'FileLoader 404 must NOT trigger a second fetch via fbLoader');
    assert.equal(mgrErrors, 1, 'FileLoader 404 must report exactly 1 LoadingManager error (no double count)');
    assert.equal(mgrLoads, 1, 'LoadingManager.onLoad must complete once');

    // Direct loadAsync() must NOT mutate or wrap caller/FileLoader Error objects
    const directErr = await loader.loadAsync('mock://img/7').catch((e) => e);
    assert(directErr instanceof Error && !('_basisFetchError' in directErr), 'Direct loadAsync() must not stamp internal properties onto FileLoader errors');
    pass('LoadingManager: FileLoader 404 skips duplicate fbLoader fetch, reports 1 error, and never mutates err');
  }

  // (h) Real LoadingManager: missing fbLoader, sync-throwing fbLoader, and mid-load dispose() must all report itemError and settle
  {
    let mgrErrors = 0;
    let mgrLoads = 0;
    const mgr = new THREE.LoadingManager(() => { mgrLoads++; }, undefined, () => { mgrErrors++; });
    const pNoFb = makeMockParser(null, mgr);
    const plNoFb = loader.createGLTFPlugin(pNoFb);
    const texNoFb = await plNoFb.loadTexture(4);
    assert.equal(texNoFb, null);
    assert.equal(mgrErrors, 1, 'Missing fbLoader must still report LoadingManager.itemError');
    assert.equal(mgrLoads, 1, 'LoadingManager.onLoad must complete once');

    // Sync-throwing fbLoader must NOT hang GLTFLoader.parse() or drop itemError
    let throwMgrErrors = 0;
    let throwMgrLoads = 0;
    const throwMgr = new THREE.LoadingManager(() => { throwMgrLoads++; }, undefined, () => { throwMgrErrors++; });
    const throwingFb = { load() { throw new Error('sync fbLoader boom'); } };
    const plThrow = loader.createGLTFPlugin(makeMockParser(throwingFb, throwMgr));
    const texThrow = await plThrow.loadTexture(4);
    assert.equal(texThrow, null, 'Sync-throwing fbLoader must settle cleanly to null');
    assert.equal(throwMgrErrors, 1, 'Sync-throwing fbLoader must report LoadingManager.itemError');
    assert.equal(throwMgrLoads, 1, 'Sync-throwing fbLoader must complete LoadingManager.onLoad');

    // Mid-load dispose() must still call reportMgrError()
    let dispMgrErrors = 0;
    const dispMgr = new THREE.LoadingManager(undefined, undefined, () => { dispMgrErrors++; });
    const dispLoader = makeImageLoader(CAPS_BC7, M);
    const origParse = dispLoader.parse.bind(dispLoader);
    dispLoader.parse = function (buf, onLoad, onError, url, opts) {
      this._disposed = true;
      return origParse(buf, onLoad, onError, url, opts);
    };
    const plDisp = dispLoader.createGLTFPlugin(makeMockParser(parserTex.textureLoader, dispMgr));
    const texDisp = await plDisp.loadTexture(4);
    assert.equal(texDisp, null);
    assert.equal(dispMgrErrors, 1, 'Mid-load disposed loader must still report LoadingManager.itemError');
    pass('LoadingManager: missing fbLoader, sync-throwing fbLoader, and mid-load dispose all settle and report itemError');
  }
  } finally {
    THREE.FileLoader.mockHandler = null;
  }
}

// ---------------------------------------------------------------------------
// 5. BasisV3KTX2Loader: _buildDecodeFlags & ASTC Force CPU Deblock step-down
// ---------------------------------------------------------------------------
console.log('--- [3/4] BasisV3KTX2Loader decode flags & ASTC force-deblock step-down ---');
{
  const ktx2 = new BasisV3KTX2Loader();
  ktx2.Module = M;
  ktx2.caps = Object.assign({}, CAPS_ASTC_ONLY);
  ktx2.runtimeInfo = { threaded: false, workers: 0, poolMax: 0 };

  // Passing cDecodeFlagsAllowJobPool via extraDecodeFlags on ST build must be stripped!
  const poolBit = M.basisu_decode_flags.cDecodeFlagsAllowJobPool.value;
  const flags = ktx2._buildDecodeFlags(false, { cpuDeblock: 'auto', extraDecodeFlags: poolBit });
  assert.equal(flags & poolBit, 0, 'cDecodeFlagsAllowJobPool must be stripped when job pool is inactive');
  pass('_buildDecodeFlags strips cDecodeFlagsAllowJobPool from extraDecodeFlags on ST builds');

  // Force CPU deblocking on non-4x4 XUASTC 8x8 on ASTC-only GPU steps down to ASTC 4x4
  const xu8x8 = { width: 256, height: 256, levels: 1, btf: M.basis_tex_format.cXUASTC_LDR_8x8.value, blockW: 8, blockH: 8, isXUASTC: true, isHDR: false, hasAlpha: false, isFormatSupported: () => true };
  const autoTgt = ktx2._selectTarget(xu8x8, { forceLdrTarget: 'auto', cpuDeblock: 'auto' }, 256, 256, 1);
  assert.equal(autoTgt.label, 'ASTC 8×8', 'Auto deblock should keep native ASTC 8x8 passthrough');
  const forceTgt = ktx2._selectTarget(xu8x8, { forceLdrTarget: 'auto', cpuDeblock: 'force' }, 256, 256, 1);
  assert.equal(forceTgt.label, 'ASTC 4×4', 'Force deblock on non-4x4 XUASTC must step down to ASTC 4x4 on ASTC-only GPU');
  pass('Force CPU deblocking steps non-4x4 XUASTC down to ASTC 4x4 on ASTC-only GPU');
}

// ---------------------------------------------------------------------------
// 6. Batch A fault-injection: two-stage preRun timer & PThread.terminateAllThreads()
// ---------------------------------------------------------------------------
console.log('--- [4/4] Batch A startup fault-injection (4 failure modes + preRun merge) ---');
{
  async function runStartupScenario(name, threadedFactoryBehavior, extraOpts = {}) {
    let terminatedCount = 0;
    let stLoaded = false;
    let skippedSecondThreaded = true;

    const ktx2 = new BasisV3KTX2Loader().setOptions(Object.assign({
      startupTimeoutMs: 60,
      moduleConfig: extraOpts.moduleConfig || {},
    }, extraOpts.loaderOpts || {}));

    const origGlobalBasis = globalThis.BASIS;
    const origDoc = globalThis.document;
    const prevCoi = globalThis.crossOriginIsolated;
    const runTag = name + '_' + Math.random().toString(36).slice(2);

    // Minimal DOM stub so loadScriptOnce() runs the real candidate loop in Node
    globalThis.document = {
      createElement() { return { async: false, src: '', onload: null, onerror: null }; },
      head: {
        appendChild(s) {
          const url = String(s.src || '');
          queueMicrotask(() => {
            if (url.includes('threads_simd')) {
              globalThis.BASIS = (cfg) => {
                cfg.PThread = { terminateAllThreads() { terminatedCount++; } };
                return threadedFactoryBehavior(cfg);
              };
            } else if (url.includes('threads.js')) {
              skippedSecondThreaded = false;
              globalThis.BASIS = () => new Promise(() => {});
            } else {
              globalThis.BASIS = () => {
                stLoaded = true;
                return Promise.resolve({
                  initializeBasis() {},
                  getBuildInfo() { return 'mock ST'; },
                  transcoderSIMDKind() { return 'none'; },
                  BASISU_WASM_PTHREAD_POOL_SIZE: 0,
                });
              };
            }
            if (typeof s.onload === 'function') s.onload();
          });
        },
      },
    };
    Object.defineProperty(globalThis, 'crossOriginIsolated', { value: true, configurable: true });
    try {
      ktx2.setTranscoderPath('/mock/' + runTag + '/');
      ktx2.options.wasm64 = false;
      ktx2.options.noThreads = false;
      ktx2.options.noSimd = false;
      await ktx2.init();
    } finally {
      if (origDoc === undefined) delete globalThis.document;
      else globalThis.document = origDoc;
      if (origGlobalBasis === undefined) delete globalThis.BASIS;
      else globalThis.BASIS = origGlobalBasis;
      if (prevCoi === undefined) delete globalThis.crossOriginIsolated;
      else Object.defineProperty(globalThis, 'crossOriginIsolated', { value: prevCoi, configurable: true });
    }

    assert.equal(stLoaded, true, `${name}: must fall back to ST module`);
    assert(terminatedCount >= 1, `${name}: must call modCfg.PThread.terminateAllThreads() (got ${terminatedCount})`);
    return { terminatedCount, skippedSecondThreaded };
  }

  // Case (a): "worker sent an error!" during startup -> immediate termination + skip remaining threaded
  {
    const r = await runStartupScenario('worker-error', (cfg) => {
      setTimeout(() => cfg.printErr('worker sent an error! 404'), 5);
      return new Promise(() => {});
    });
    assert.equal(r.skippedSecondThreaded, true, 'worker-error must skip remaining threaded candidates');
    pass('Batch A fault (a): "worker sent an error!" terminates PThread pool & skips remaining threaded');
  }

  // Case (b): silent dead worker during loadWasmModuleToAllWorkers() -> preRun tightens 120ms outer cap to 60ms & merges caller preRun (function & array)
  {
    let fnPreRunRan = false;
    let armedDelays = [];
    const origSetTimeout = globalThis.setTimeout;
    globalThis.setTimeout = function (fn, ms, ...rest) {
      armedDelays.push(ms);
      return origSetTimeout.call(this, fn, ms, ...rest);
    };
    try {
      await runStartupScenario('dead-worker-fn-preRun', (cfg) => {
        origSetTimeout(() => {
          for (const fn of (cfg.preRun || [])) fn();
        }, 5);
        return new Promise(() => {});
      }, { moduleConfig: { preRun: () => { fnPreRunRan = true; } } });
    } finally {
      globalThis.setTimeout = origSetTimeout;
    }
    assert.equal(fnPreRunRan, true, 'caller function preRun must still be invoked');
    assert(armedDelays.includes(120) && armedDelays.includes(60), `Expected outer 120ms tightened to 60ms in preRun, saw ${armedDelays}`);

    let arrPreRunRan = false;
    await runStartupScenario('dead-worker-arr-preRun', (cfg) => {
      setTimeout(() => {
        for (const fn of (cfg.preRun || [])) fn();
      }, 5);
      return new Promise(() => {});
    }, { moduleConfig: { preRun: [() => { arrPreRunRan = true; }] } });
    assert.equal(arrPreRunRan, true, 'caller array preRun must still be invoked');
    pass('Batch A fault (b): preRun post-fetch timer tightened 120ms outer cap to 60ms & merged function/array user preRun');
  }

  // Case (e): default startupTimeoutMs===20000, explicit startupTimeoutMs=45000 honored, happy-path & guarded hooks verified
  {
    const defaultLoader = new BasisV3KTX2Loader();
    assert.equal(defaultLoader.options.startupTimeoutMs, 20000, 'Default startupTimeoutMs must be 20000');

    let armedDelays = [];
    const origSetTimeout = globalThis.setTimeout;
    let preRunCount = 0;
    let abandonedRuntimeInitCalled = false;
    let happyRuntimeInitThis = null;
    globalThis.setTimeout = function (fn, ms, ...rest) {
      armedDelays.push(ms);
      return origSetTimeout.call(this, fn, ms, ...rest);
    };
    try {
      await runStartupScenario('explicit-large-timeout-and-guarded-hooks', (cfg) => {
        for (const fn of (cfg.preRun || [])) fn();
        assert.equal(preRunCount, 1, 'Caller preRun must fire before guard wins');
        cfg.printErr('worker sent an error! simulated');
        for (const fn of (cfg.preRun || [])) fn();
        if (typeof cfg.onRuntimeInitialized === 'function') cfg.onRuntimeInitialized();
        return new Promise(() => {});
      }, {
        loaderOpts: { startupTimeoutMs: 45000 },
        moduleConfig: {
          preRun: () => { preRunCount++; },
          onRuntimeInitialized: () => { abandonedRuntimeInitCalled = true; },
        },
      });
    } finally {
      globalThis.setTimeout = origSetTimeout;
    }
    assert(armedDelays.includes(90000), `Expected outerMs=90000 for explicit startupTimeoutMs=45000, saw ${armedDelays}`);
    assert(armedDelays.includes(45000), `Expected postFetchMs=45000 (not clamped to 20000), saw ${armedDelays}`);
    assert.equal(preRunCount, 1, 'Guarded caller preRun must NOT fire a second time after startup guard won');
    assert.equal(abandonedRuntimeInitCalled, false, 'Guarded caller onRuntimeInitialized must NOT fire after startup guard won');

    // Happy-path onRuntimeInitialized preserves `this` when module wins
    const happyLoader = new BasisV3KTX2Loader().setOptions({
      noThreads: true,
      moduleFactory: (cfg) => {
        const fakeMod = {
          initializeBasis() {},
          getBuildInfo() { return 'mock happy'; },
          transcoderSIMDKind() { return 'none'; },
          BASISU_WASM_PTHREAD_POOL_SIZE: 0,
        };
        if (typeof cfg.onRuntimeInitialized === 'function') cfg.onRuntimeInitialized.call(fakeMod);
        return Promise.resolve(fakeMod);
      },
      moduleConfig: {
        onRuntimeInitialized() { happyRuntimeInitThis = this; },
      },
    });
    const happyMod = await happyLoader.init();
    assert.equal(happyRuntimeInitThis, happyMod, 'Happy-path onRuntimeInitialized must fire with Emscripten `this` preserved');
    pass('Batch A fault (e): default 20000ms & explicit 45000ms timeouts + happy-path & guarded caller hooks verified');
  }

  // Case (c): .wasm 404 / factory() rejects after PThread.init() spawned idle workers -> catch calls terminateAllThreads()
  {
    await runStartupScenario('wasm-fetch-reject', () => Promise.reject(new Error('HTTP 404 .wasm')));
    pass('Batch A fault (c): factory() rejection after PThread.init() terminates pre-spawned idle workers');
  }

  // Case (d): stalled .wasm fetch (preRun never fires) -> outer cap fires & terminates idle workers
  {
    const t0 = Date.now();
    await runStartupScenario('stalled-wasm-fetch', () => new Promise(() => {}));
    const dt = Date.now() - t0;
    assert(dt >= 90 && dt < 2000, `Expected outer 2x timer (~120ms), took ${dt}ms`);
    pass(`Batch A fault (d): stalled .wasm fetch caught by outer cap (${dt} ms) & terminates workers`);
  }
}

console.log(`\nALL ${passCount} BASIS_V3_IMAGE_LOADER & STARTUP TESTS PASSED!`);
