/**
 * TypeScript definitions for BasisV3ImageLoader (Basis Universal v3.0 WASM ImageFile & HDRImage).
 * Copyright (C) 2026 Binomial LLC. Licensed under the Apache License, Version 2.0 (see LICENSE).
 */
import * as THREE from 'three';
import type {
   BasisV3KTX2Loader,
   BasisV3Caps,
   BasisV3RuntimeInfo,
   BasisV3LogLevel,
   BasisV3WasmCandidate,
   BasisV3EmscriptenConfig,
   BasisV3Module,
} from './basis_v3_ktx2_loader.js';

export type BasisImageRole = 'auto' | 'srgb' | 'albedo' | 'emissive' | 'normal' | 'linear' | 'orm';
export type BasisImageDiv4Mode = 'auto' | 'none' | 'replicate' | 'point' | 'point_resample' | 0 | 1 | 2;
export type BasisImageMipFilter = 'box' | 'cr4' | 0 | 1;
export type BasisImageMipFixup = 'auto' | 'none' | 'normalize_xyz' | 0 | 1;
export type BasisImageDecoder = 'auto' | 'wuffs' | 'libjpeg' | 'libjxl' | number;

export interface BasisImageTranscodeInfo {
   container: 'image' | 'hdr_image';
   sourceName: string;
   codec: string;
   decoder: string;
   targetLabel: string;
   targetFormat: number;
   compressed: boolean;
   width: number;
   height: number;
   sourceWidth: number;
   sourceHeight: number;
   levels: number;
   totalLevels: number;
   layers: number;
   totalLayers: number;
   faces: number;
   isVideo: false;
   isHDR: boolean;
   isSRGB: boolean;
   hasAlpha: boolean;
   isAlphaPremultiplied?: boolean;
   isNormalMap: boolean;
   role?: string;
   div4Padded?: boolean;
   mipFilter?: 'Box' | 'CR4';
   mipFixup?: 'None' | 'NormalizeXYZ';
   fileBytes: number;
   gpuBytes: number;
   totalTexels: number;
   transcodedTexels: number;
   bitsPerPixel: number;
   gpuBitsPerPixel: number;
   threadsUsed: number;
   transcodeMs: number;
}

export interface BasisV3ImageLoaderOptions {
   forceLdrTarget?: 'auto' | 'bc7' | 'astc' | 'astc_4x4' | 'astc4x4' | 'etc2' | 'etc1' | 'bc5' | 'bc4' | 'bc3' | 'bc2' | 'bc1' | 'bc1_3' | 'rgba32' | 'rgba4444';
   forceHdrTarget?: 'auto' | 'bc6h' | 'astc_hdr' | 'astc_hdr_4x4' | 'rgba16f';
   /** Use the WASM global pthread job pool (`cDecodeFlagsAllowJobPool`) when active (default true). */
   useThreads?: boolean;
   role?: BasisImageRole;
   isSRGB?: 'auto' | boolean;
   isNormalMap?: 'auto' | boolean;
   generateMipmaps?: boolean;
   maxLevels?: number;
   smallestDimension?: number;
   div4Mode?: BasisImageDiv4Mode;
   mipFilter?: BasisImageMipFilter;
   mipFixup?: BasisImageMipFixup;
   srgbMipMask?: 'auto' | number;
   yFlip?: boolean;
   swizzle?: string | [number, number, number, number] | null;
   decoder?: BasisImageDecoder;
   decodeFlags?: number;
   /** Alias OR'd with decodeFlags (parity with BasisV3KTX2Loader). */
   extraDecodeFlags?: number;
   highQuality?: boolean;
   anisotropy?: number;
   minFilter?: THREE.MinificationTextureFilter | null;
   magFilter?: THREE.MagnificationTextureFilter | null;
   wrapS?: THREE.Wrapping | null;
   wrapT?: THREE.Wrapping | null;
   colorSpace?: 'auto' | THREE.ColorSpace;
   imageFormat?: number | null;
   channels?: 0 | 1 | 2 | 3 | 4;
   numComps?: 0 | 1 | 2 | 3 | 4;
   rowPitch?: number;
   sourceName?: string;
   onTranscode?: ((info: BasisImageTranscodeInfo, texture: THREE.Texture) => void) | null;
   selectTarget?: ((ctx: Record<string, unknown>, recommended: unknown, helpers: Record<string, unknown>) => unknown) | null;
   // Boot-time options forwarded when running standalone (without shareFrom):
   noThreads?: boolean;
   noSimd?: boolean;
   wasm64?: boolean;
   noWasm64?: boolean;
   debugModule?: boolean;
   debugTranscoderPath?: string;
   transcoderFile?: string;
   wasmCandidates?: BasisV3WasmCandidate[] | null;
   moduleConfig?: BasisV3EmscriptenConfig | ((cand: BasisV3WasmCandidate, url: string) => BasisV3EmscriptenConfig) | null;
   moduleFactory?: ((config?: BasisV3EmscriptenConfig) => Promise<BasisV3Module>) | null;
   scriptNonce?: string;
   autoPageHideCleanup?: boolean;
   startupTimeoutMs?: number;
   workerLimit?: number;
}

export class BasisV3ImageLoader extends THREE.Loader<THREE.CompressedTexture | THREE.DataTexture> {
   options: BasisV3ImageLoaderOptions;
   onLog: ((level: BasisV3LogLevel, msg: string) => void) | null;
   onTranscode: ((info: BasisImageTranscodeInfo, texture: THREE.Texture) => void) | null;
   readonly Module: BasisV3Module | null;
   readonly caps: BasisV3Caps | null;
   readonly runtimeInfo: BasisV3RuntimeInfo | null;

   constructor(manager?: THREE.LoadingManager);
   shareFrom(ktx2Loader: BasisV3KTX2Loader): this;
   setTranscoderPath(path: string): this;
   setWorkerLimit(limit: number): this;
   detectSupport(rendererOrGl: THREE.WebGLRenderer | WebGL2RenderingContext): this;
   setOptions(opts: BasisV3ImageLoaderOptions): this;
   init(): Promise<BasisV3Module>;
   dispose(): this;

   load(
      url: string,
      onLoad?: (texture: THREE.CompressedTexture | THREE.DataTexture) => void,
      onProgress?: (event: ProgressEvent) => void,
      onError?: (err: unknown) => void,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): void;
   loadAsync(
      url: string,
      onProgress?: (event: ProgressEvent) => void
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   loadAsync(
      url: string,
      overrideOpts: BasisV3ImageLoaderOptions | null,
      onProgress?: (event: ProgressEvent) => void
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   parse(
      buffer: ArrayBuffer | ArrayBufferView,
      onLoad?: (texture: THREE.CompressedTexture | THREE.DataTexture) => void,
      onError?: (err: unknown) => void,
      sourceName?: string,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): void;
   parseAsync(
      buffer: ArrayBuffer | ArrayBufferView,
      sourceName?: string,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   parsePixels(
      pixels: ArrayBuffer | ArrayBufferView | Float32Array | Uint16Array,
      width: number,
      height: number,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   parseRGBA32(
      pixels: ArrayBuffer | ArrayBufferView,
      width: number,
      height: number,
      sourceName?: string,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   parseHDR(
      pixels: Float32Array | Uint16Array,
      width: number,
      height: number,
      numComps?: 3 | 4,
      sourceName?: string,
      overrideOpts?: BasisV3ImageLoaderOptions | null
   ): Promise<THREE.CompressedTexture | THREE.DataTexture>;
   registerWithGLTF(
      gltfLoader: { register(callback: (parser: unknown) => unknown): unknown },
      pluginOpts?: BasisV3ImageLoaderOptions | null
   ): this;
   createGLTFPlugin(
      parser: unknown,
      pluginOpts?: BasisV3ImageLoaderOptions | null,
      pluginName?: string
   ): {
      name: string;
      loadTexture(textureIndex: number): Promise<THREE.Texture | null> | null;
   };
}
