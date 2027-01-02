/**
 * TypeScript declarations for BasisV3KTX2Loader
 * Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0
 *
 * Note for @types/three users:
 *   THREE.GLTFLoader.setKTX2Loader() is typed against the concrete KTX2Loader class.
 *   BasisV3KTX2Loader implements the full runtime contract; cast when passing in TS:
 *     gltfLoader.setKTX2Loader(ktx2 as unknown as KTX2Loader);
 */
import * as THREE from 'three';

export type BasisV3CpuDeblockMode = 'auto' | 'force' | 'off';
export type BasisV3LdrTarget =
   | 'auto' | 'bc7' | 'astc' | 'astc4x4' | 'etc2'
   | 'bc1_3' | 'bc1' | 'bc2' | 'bc3' | 'bc4' | 'bc5'
   | 'pvrtc' | 'rgba4444' | 'rgba32';
export type BasisV3HdrTarget = 'auto' | 'bc6h' | 'astc_hdr' | 'astc_hdr_4x4' | 'astc_hdr_6x6' | 'rgba16f';
export type BasisV3LogLevel = 'info' | 'ok' | 'warn' | 'err';

export interface BasisV3WasmFeatures {
   threads: boolean;
   simd: boolean;
   memory64: boolean;
   coi: boolean;
}

export interface BasisV3WasmCandidate {
   file: string;
   threaded: boolean;
   wasm64: boolean;
   simd: boolean;
}

export interface BasisV3TargetDescriptor {
   label: string;
   tf: number;
   threeFmt: THREE.AnyPixelFormat;
   compressed: boolean;
   family: 'astc' | 'bc' | 'etc' | 'pvrtc' | 'uncompressed';
   blockW: number;
   blockH: number;
   hdr: boolean;
   type: THREE.TextureDataType;
}

export interface BasisV3Module {
   basisu_decode_flags: Record<string, { value: number }>;
   transcoder_texture_format: Record<string, { value: number }>;
   basis_tex_format: Record<string, { value: number }>;
   BASISU_WASM_PTHREAD_POOL_SIZE?: number;
   initializeBasis(): void;
   initializeBasisMT?(numExtraWorkerThreads: number): void;
   setGlobalJobPoolThreads?(numExtraWorkerThreads: number): boolean;
   getGlobalJobPoolThreads?(): number;
   transcoderSIMDKind?(): string;
   getBuildInfo?(): string;
   isFormatSupported?(tf: number, btf: number): boolean;
   [key: string]: unknown;
}

export interface BasisV3EmscriptenConfig {
   locateFile?: (path: string, scriptDirectory: string) => string;
   wasmBinary?: ArrayBuffer | Uint8Array;
   mainScriptUrlOrBlob?: string | Blob;
   instantiateWasm?: (imports: WebAssembly.Imports, receiveInstance: (inst: WebAssembly.Instance) => void) => WebAssembly.Exports | Record<string, unknown>;
   print?: (text: string) => void;
   printErr?: (text: string) => void;
   onAbort?: (why: unknown) => void;
   [key: string]: unknown;
}

export interface BasisV3Options {
   /** Boot-time: disable WASM pthread builds even when crossOriginIsolated is true. */
   noThreads?: boolean;
   /** Boot-time: disable WASM SIMD builds. */
   noSimd?: boolean;
   /** Boot-time: opt-in to WASM64 builds (default false -> WASM32 + threads + SIMD). */
   wasm64?: boolean;
   /** Boot-time: legacy alias that forces wasm64 off. */
   noWasm64?: boolean;
   /** Boot-time: load debug WASM builds. */
   debugModule?: boolean;
   /** Boot-time: explicit directory for debug WASM builds when debugModule is true. */
   debugTranscoderPath?: string;
   /** Max background WASM pthread workers (default 7; 0 = single-threaded). */
   workerLimit?: number;
   /** Boot-time: Emscripten Module config object or (candidate, url) => config. */
   moduleConfig?: BasisV3EmscriptenConfig | ((cand: BasisV3WasmCandidate, url: string) => BasisV3EmscriptenConfig) | null;
   /** Boot-time: pre-loaded BASIS() factory function (skips <script> tag injection). */
   moduleFactory?: ((config?: BasisV3EmscriptenConfig) => Promise<BasisV3Module>) | null;
   /** Boot-time: custom WASM candidate list. */
   wasmCandidates?: BasisV3WasmCandidate[] | null;
   /** Boot-time: single explicit transcoder JS filename. */
   transcoderFile?: string;
   /** Boot-time: CSP nonce for injected <script> tag. */
   scriptNonce?: string;
   /** Boot-time: auto pagehide/pageshow Safari pthread cleanup (default true). */
   autoPageHideCleanup?: boolean;
   /** Boot-time: post-fetch pthread worker startup timeout in ms before falling back (default 20000; 0 disables; outer download+startup cap is 2x for <5000 ms else max(2x, 60000)). */
   startupTimeoutMs?: number;

   /** Pass cDecodeFlagsHighQuality to transcoder. */
   highQuality?: boolean;
   /** Pass cDecodeFlagsETC1SHighQualityChromaFiltering to transcoder (default true). */
   etc1sHQChroma?: boolean;
   /** CPU deblocking mode for XUASTC / ASTC LDR on non-passthrough targets (default 'auto'). */
   cpuDeblock?: BasisV3CpuDeblockMode;
   /** Extra basisu_decode_flags bitmask OR'd into transcode flags (default 0). */
   extraDecodeFlags?: number;
   /** Source RGBA channel (0..3, -1 = auto) for one-channel (BC4/EAC_R11) and two-channel (BC5/EAC_RG11) formats. */
   channel0?: number;
   /** Second source RGBA channel (0..3, -1 = auto) for two-channel (BC5/EAC_RG11) formats. */
   channel1?: number;
   /** First mip level to decode (default 0). */
   baseLevel?: number;
   /** Maximum mip levels to decode (default 0 = all remaining levels). */
   maxLevels?: number;
   /** Override automatic LDR GPU target selection (default 'auto'). */
   forceLdrTarget?: BasisV3LdrTarget;
   /** Override automatic HDR GPU target selection (default 'auto'). */
   forceHdrTarget?: BasisV3HdrTarget;
   /** Optional custom GPU target selector hook. */
   selectTarget?: ((
      texInfo: { codec: string; width: number; height: number; levels: number; isHDR: boolean; isSRGB: boolean; hasAlpha: boolean; blockW: number; blockH: number },
      defaultTarget: BasisV3TargetDescriptor,
      ctx: {
         caps: Partial<BasisV3Caps>;
         Module: BasisV3Module;
         canUse: (t: BasisV3TargetDescriptor | null) => boolean;
         make: (label: string, tf: number, threeFmt: THREE.AnyPixelFormat, compressed: boolean, family: BasisV3TargetDescriptor['family'], blockW: number, blockH: number, hdr?: boolean, type?: THREE.TextureDataType) => BasisV3TargetDescriptor;
         isDiv4: boolean;
      }
   ) => BasisV3TargetDescriptor | null | undefined) | null;

   /** Texture anisotropy clamped to [1, caps.maxAnisotropy] (default 4). */
   anisotropy?: number;
   /** Optional Three.js minFilter override. */
   minFilter?: THREE.MinificationTextureFilter | null;
   /** Optional Three.js magFilter override. */
   magFilter?: THREE.MagnificationTextureFilter | null;
   /** Optional Three.js wrapS override. */
   wrapS?: THREE.Wrapping | null;
   /** Optional Three.js wrapT override. */
   wrapT?: THREE.Wrapping | null;
   /** Color space override ('auto' uses KTX2/.basis header). */
   colorSpace?: 'auto' | THREE.ColorSpace;
}

export interface BasisV3Caps {
   astcLdr: boolean;
   astcHdr: boolean;
   bc7: boolean;
   bc6h: boolean;
   rgtc: boolean;
   s3tc: boolean;
   s3tcSrgb: boolean;
   etc2: boolean;
   pvrtc: boolean;
   maxAnisotropy: number;
   maxTextureSize: number;
}

export interface BasisV3RuntimeInfo {
   file: string;
   debugModule: boolean;
   wasm64: boolean;
   simd: boolean;
   simdKind: string;
   threaded: boolean;
   workers: number;
   poolMax: number;
   features: BasisV3WasmFeatures;
   why: string;
   buildInfo: string;
}

export interface BasisV3TextureInfo {
   sourceName: string;
   container: '.KTX2' | '.basis';
   codec: string;
   width: number;
   height: number;
   levels: number;
   totalLevels: number;
   faces: number;
   layers: number;
   totalLayers: number;
   isVideo: boolean;
   totalTexels: number;
   transcodedTexels: number;
   bitsPerPixel: number;
   gpuBitsPerPixel: number;
   blockW: number;
   blockH: number;
   isHDR: boolean;
   isSRGB: boolean;
   hasAlpha: boolean;
   yUp: boolean;
   targetLabel: string;
   targetFormat: number;
   threeFormat: THREE.AnyPixelFormat;
   compressed: boolean;
   fileBytes: number;
   gpuBytes: number;
   transcodeMs: number;
   threadsUsed: number;
   cpuDeblocked: boolean;
   astcPassthroughSkippedDeblock: boolean;
   deblockId: number;
   ldrHdrScale: number;
}

export interface BasisV3PMREMOptions {
   /** Control GPU Y-flip for equirectangular textures ('auto' flips top-down KTX2). */
   yFlip?: 'auto' | boolean;
   /** Optional cap on temporary Y-flip render target resolution (pixels). */
   maxResolution?: number;
   /** Optional temporary Y-flip render target texture data type. */
   type?: THREE.TextureDataType;
   /** Optional colorSpace override applied to source texture before PMREM. */
   colorSpace?: THREE.ColorSpace;
   /** Optional existing WebGLRenderTarget (previously returned by the same PMREMGenerator at matching size) to reuse. */
   renderTarget?: THREE.WebGLRenderTarget;
}

export function chooseWasmCandidates(
   feats: BasisV3WasmFeatures,
   opts?: Pick<BasisV3Options, 'noThreads' | 'noSimd' | 'wasm64' | 'noWasm64' | 'workerLimit' | 'wasmCandidates' | 'transcoderFile'>
): BasisV3WasmCandidate[];

export type BasisV3Texture =
   | THREE.CompressedTexture
   | THREE.CompressedCubeTexture
   | THREE.CompressedArrayTexture;

export class BasisV3KTX2Loader extends THREE.Loader<BasisV3Texture> {
   transcoderPath: string;
   options: Required<BasisV3Options>;
   caps: BasisV3Caps | null;
   Module: BasisV3Module | null;
   runtimeInfo: BasisV3RuntimeInfo | null;
   onTranscode: ((info: BasisV3TextureInfo) => void) | null;
   onLog: ((level: BasisV3LogLevel, msg: string) => void) | null;

   constructor(manager?: THREE.LoadingManager);
   setTranscoderPath(path: string): this;
   setWorkerLimit(limit: number): this;
   setOptions(opts?: BasisV3Options): this;
   detectSupport(rendererOrContext: THREE.WebGLRenderer | WebGL2RenderingContext): this;
   init(): Promise<BasisV3Module>;
   load(
      url: string,
      onLoad?: (texture: BasisV3Texture) => void,
      onProgress?: (event: ProgressEvent) => void,
      onError?: (err: unknown) => void,
      overrideManager?: THREE.LoadingManager | null
   ): void;
   parse(
      buffer: ArrayBuffer | ArrayBufferView,
      onLoad?: (texture: BasisV3Texture) => void,
      onError?: (err: unknown) => void,
      sourceName?: string,
      overrideOpts?: BasisV3Options | null
   ): void;
   parseAsync(
      buffer: ArrayBuffer | ArrayBufferView,
      sourceName?: string,
      overrideOpts?: BasisV3Options | null
   ): Promise<BasisV3Texture>;
   createPMREM(
      renderer: THREE.WebGLRenderer,
      pmrem: THREE.PMREMGenerator,
      tex: THREE.Texture,
      opts?: BasisV3PMREMOptions
   ): THREE.WebGLRenderTarget;
   dispose(): this;
}
