#!/usr/bin/env node
// Automated Node.js functional + SHA-256 bit-exact parity test runner for the
// Emscripten WebGL WASM modules (transcoder, encoder, and basisu_exr).
//
// Usage:
//   node webgl/test_node.mjs --st-only
//   node webgl/test_node.mjs --mt-transcoder-dir <dir> --mt-encoder-dir <dir> [--threads 4]
//
// In-tree ST modules (webgl/{transcoder,encoder,exr}/build/) run directly in Node.js.
// Multithreaded modules in webgl/*/build/ are built with BASISU_THREADS_ENVIRONMENT=web,worker
// for browsers; use webgl/test_node.sh to build temporary web,worker,node MT modules and
// run the full 12-module matrix automatically.

import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { performance } from 'node:perf_hooks';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const WEBGL_DIR = path.dirname(fileURLToPath(import.meta.url));
const REPO_DIR = path.resolve(WEBGL_DIR, '..');
const TEST_FILES = path.join(REPO_DIR, 'test_files');

function usage() {
  console.log(`Usage: node webgl/test_node.mjs [options]
  --st-only                    Test only the 4 in-tree single-threaded modules
  --mt-transcoder-dir <dir>    Directory with Node-enabled basis_transcoder_threads*.js
  --mt-encoder-dir <dir>       Directory with Node-enabled basis_encoder_threads*.js
  --threads <N>                Worker threads for MT modules (1..32, default: 4)
  -h, --help                   Show this help`);
}

function parseArgs(argv) {
  const opts = {
    stOnly: false,
    mtTranscoderDir: null,
    mtEncoderDir: null,
    threads: 4,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--st-only') {
      opts.stOnly = true;
    } else if (a === '--mt-transcoder-dir') {
      if (i + 1 >= argv.length) throw new Error('--mt-transcoder-dir requires a path');
      opts.mtTranscoderDir = path.resolve(argv[++i]);
    } else if (a === '--mt-encoder-dir') {
      if (i + 1 >= argv.length) throw new Error('--mt-encoder-dir requires a path');
      opts.mtEncoderDir = path.resolve(argv[++i]);
    } else if (a === '--threads') {
      if (i + 1 >= argv.length) throw new Error('--threads requires a positive integer');
      const raw = argv[++i];
      if (!/^[1-9][0-9]*$/.test(raw)) {
        throw new Error(`Invalid --threads value: ${raw} (expected 1..32)`);
      }
      const n = Number(raw);
      if (n < 1 || n > 32) {
        throw new Error(`Invalid --threads value: ${raw} (expected 1..32)`);
      }
      opts.threads = n;
    } else if (a === '-h' || a === '--help') {
      usage();
      process.exit(0);
    } else {
      throw new Error(`Unknown argument: ${a} (try --help)`);
    }
  }
  if (opts.stOnly && (opts.mtTranscoderDir || opts.mtEncoderDir)) {
    throw new Error('--st-only cannot be combined with --mt-transcoder-dir or --mt-encoder-dir');
  }
  if (!opts.stOnly && (!opts.mtTranscoderDir || !opts.mtEncoderDir)) {
    if (opts.mtTranscoderDir || opts.mtEncoderDir) {
      throw new Error('Pass both --mt-transcoder-dir and --mt-encoder-dir, or use --st-only');
    }
    opts.stOnly = true;
  }
  return opts;
}

function sha256(u8) {
  return crypto.createHash('sha256').update(u8).digest('hex');
}

function assert(cond, msg) {
  if (!cond) throw new Error('ASSERT FAILED: ' + msg);
}

function computeRGBPSNR(refRGBA, decRGBA) {
  assert(refRGBA.length === decRGBA.length, `PSNR len mismatch: ${refRGBA.length} vs ${decRGBA.length}`);
  const numPixels = refRGBA.length / 4;
  let sse = 0;
  let nonZero = 0;
  for (let i = 0; i < refRGBA.length; i += 4) {
    const dr = refRGBA[i] - decRGBA[i];
    const dg = refRGBA[i + 1] - decRGBA[i + 1];
    const db = refRGBA[i + 2] - decRGBA[i + 2];
    sse += dr * dr + dg * dg + db * db;
    if ((decRGBA[i] | decRGBA[i + 1] | decRGBA[i + 2]) !== 0) nonZero++;
  }
  const mse = sse / (numPixels * 3);
  const psnr = mse === 0 ? 999.0 : 10 * Math.log10((255 * 255) / mse);
  return { psnr, nonZeroRatio: nonZero / numPixels };
}

function verifyHalfRGBA(u8, width, height, M) {
  const u16 = new Uint16Array(u8.buffer, u8.byteOffset, u8.byteLength / 2);
  assert(u16.length === width * height * 4, `RGBA_HALF len ${u16.length} != ${width * height * 4}`);
  let finiteCount = 0;
  let nonZeroRGB = 0;
  let maxVal = -Infinity;
  let minVal = Infinity;
  for (let i = 0; i < u16.length; i += 4) {
    const r = M.convertHalfToFloat(u16[i]);
    const g = M.convertHalfToFloat(u16[i + 1]);
    const b = M.convertHalfToFloat(u16[i + 2]);
    const a = M.convertHalfToFloat(u16[i + 3]);
    if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b) && Number.isFinite(a)) {
      finiteCount++;
    }
    if (r !== 0 || g !== 0 || b !== 0) nonZeroRGB++;
    if (r > maxVal) maxVal = r;
    if (g > maxVal) maxVal = g;
    if (b > maxVal) maxVal = b;
    if (r < minVal) minVal = r;
    if (g < minVal) minVal = g;
    if (b < minVal) minVal = b;
  }
  const numPixels = width * height;
  assert(finiteCount === numPixels, `Non-finite HDR pixels: ${numPixels - finiteCount}`);
  assert(nonZeroRGB > numPixels * 0.5, `Too few non-zero HDR pixels: ${nonZeroRGB}/${numPixels}`);
  assert(maxVal > 0.5, `Unexpectedly tiny HDR maxVal: ${maxVal}`);
  return { minVal, maxVal, nonZeroRatio: nonZeroRGB / numPixels };
}

function compareBuffers(a, b) {
  if (a.length !== b.length) {
    return { equal: false, reason: `len ${a.length} vs ${b.length}`, diffBytes: -1, maxDiff: -1, totalBytes: a.length };
  }
  let diffBytes = 0;
  let maxDiff = 0;
  for (let i = 0; i < a.length; i++) {
    const d = Math.abs(a[i] - b[i]);
    if (d !== 0) {
      diffBytes++;
      if (d > maxDiff) maxDiff = d;
    }
  }
  return { equal: diffBytes === 0, diffBytes, maxDiff, totalBytes: a.length };
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const failures = [];
  const transcoders = [];
  const encoders = [];
  let poolShutdownFailed = false;

  const TRANSCODER_SPECS = [
    { name: 'ST', path: path.join(WEBGL_DIR, 'transcoder/build/basis_transcoder.js'), mt: false, simd: false, wasm64: false, inTree: true },
    { name: 'ST-SIMD', path: path.join(WEBGL_DIR, 'transcoder/build/basis_transcoder_simd.js'), mt: false, simd: true, wasm64: false, inTree: true },
  ];
  const ENCODER_SPECS = [
    { name: 'ST', path: path.join(WEBGL_DIR, 'encoder/build/basis_encoder.js'), mt: false, simd: false, wasm64: false, inTree: true },
  ];

  if (!opts.stOnly) {
    TRANSCODER_SPECS.push(
      { name: 'MT', path: path.join(opts.mtTranscoderDir, 'basis_transcoder_threads.js'), mt: true, simd: false, wasm64: false, inTree: false },
      { name: 'MT-SIMD', path: path.join(opts.mtTranscoderDir, 'basis_transcoder_threads_simd.js'), mt: true, simd: true, wasm64: false, inTree: false },
      { name: 'MT-WASM64', path: path.join(opts.mtTranscoderDir, 'basis_transcoder_threads_wasm64.js'), mt: true, simd: false, wasm64: true, inTree: false },
      { name: 'MT-WASM64-SIMD', path: path.join(opts.mtTranscoderDir, 'basis_transcoder_threads_wasm64_simd.js'), mt: true, simd: true, wasm64: true, inTree: false },
    );
    ENCODER_SPECS.push(
      { name: 'MT', path: path.join(opts.mtEncoderDir, 'basis_encoder_threads.js'), mt: true, simd: false, wasm64: false, inTree: false },
      { name: 'MT-SIMD', path: path.join(opts.mtEncoderDir, 'basis_encoder_threads_simd.js'), mt: true, simd: true, wasm64: false, inTree: false },
      { name: 'MT-WASM64', path: path.join(opts.mtEncoderDir, 'basis_encoder_threads_wasm64.js'), mt: true, simd: false, wasm64: true, inTree: false },
      { name: 'MT-WASM64-SIMD', path: path.join(opts.mtEncoderDir, 'basis_encoder_threads_wasm64_simd.js'), mt: true, simd: true, wasm64: true, inTree: false },
    );
  }

  const EXR_PATH = path.join(WEBGL_DIR, 'exr/build/basisu_exr.js');
  const totalModules = TRANSCODER_SPECS.length + ENCODER_SPECS.length + 1;

  console.log('========================================================================');
  console.log(`Node.js WebGL WASM Test Suite (${opts.stOnly ? 'ST-only: 4 modules' : `Full: ${totalModules} modules`})`);
  console.log(`Node: ${process.version} | MT threads: ${opts.stOnly ? 'N/A' : opts.threads}`);
  console.log('========================================================================\n');

  try {
    // ------------------------------------------------------------------------
    // 1. Load & verify module metadata / SIMD / thread pools
    // ------------------------------------------------------------------------
    console.log(`--- [1/6] Loading and verifying ${totalModules} Emscripten WASM modules ---`);

    for (const spec of TRANSCODER_SPECS) {
      assert(fs.existsSync(spec.path), `Missing transcoder module: ${spec.path}`);
      const factory = require(spec.path);
      const M = await factory();
      if (spec.mt) M.initializeBasisMT(opts.threads);
      else M.initializeBasis();
      transcoders.push({ spec, M });

      const info = M.getBuildInfo();
      const simdEnabled = M.transcoderSIMDEnabled();
      const simdKind = M.transcoderSIMDKind();
      const poolCur = M.getGlobalJobPoolThreads();
      const poolMax = M.BASISU_WASM_PTHREAD_POOL_SIZE;

      assert(info.includes('transcoder'), `${spec.name} buildInfo missing 'transcoder': ${info}`);
      assert(info.includes(spec.wasm64 ? 'WASM64' : 'WASM32'), `${spec.name} arch mismatch: ${info}`);
      assert(info.includes(spec.simd ? ', SIMD' : ', no-SIMD'), `${spec.name} SIMD tag mismatch: ${info}`);
      assert(info.includes(spec.mt ? ', threads' : ', single-threaded'), `${spec.name} threads tag mismatch: ${info}`);
      assert(simdEnabled === spec.simd, `${spec.name} transcoderSIMDEnabled()=${simdEnabled}, expected ${spec.simd}`);
      assert(simdKind === (spec.simd ? 'WASM SIMD' : 'none'), `${spec.name} simdKind=${simdKind}`);
      assert(poolCur === (spec.mt ? Math.min(opts.threads, poolMax) : 0), `${spec.name} poolCur=${poolCur}, poolMax=${poolMax}`);
      assert(spec.mt ? poolMax === 16 : poolMax === 0, `${spec.name} poolMax=${poolMax}`);
      if (spec.mt) {
        assert(M.PThread && typeof M.PThread.terminateAllThreads === 'function', `${spec.name} missing exported M.PThread.terminateAllThreads`);
      }
      assert(M.HEAP8 instanceof Int8Array, `${spec.name} missing exported M.HEAP8`);

      console.log(`  [PASS] transcoder/${spec.name.padEnd(14)} (${spec.inTree ? 'in-tree' : 'tmp-MT '}) | ${info} | pool=${poolCur}/${poolMax}`);
    }

    for (const spec of ENCODER_SPECS) {
      assert(fs.existsSync(spec.path), `Missing encoder module: ${spec.path}`);
      const factory = require(spec.path);
      const M = await factory();
      if (spec.mt) M.initializeBasisMT(opts.threads);
      else M.initializeBasis();
      encoders.push({ spec, M });

      const info = M.getBuildInfo();
      const simdEnabled = M.transcoderSIMDEnabled();
      const simdKind = M.transcoderSIMDKind();
      const poolCur = M.getGlobalJobPoolThreads();
      const poolMax = M.BASISU_WASM_PTHREAD_POOL_SIZE;

      assert(info.includes('encoder'), `${spec.name} buildInfo missing 'encoder': ${info}`);
      assert(info.includes(spec.wasm64 ? 'WASM64' : 'WASM32'), `${spec.name} arch mismatch: ${info}`);
      assert(info.includes(spec.simd ? ', SIMD' : ', no-SIMD'), `${spec.name} SIMD tag mismatch: ${info}`);
      assert(info.includes(spec.mt ? ', threads' : ', single-threaded'), `${spec.name} threads tag mismatch: ${info}`);
      assert(simdEnabled === spec.simd, `${spec.name} transcoderSIMDEnabled()=${simdEnabled}, expected ${spec.simd}`);
      assert(simdKind === (spec.simd ? 'WASM SIMD' : 'none'), `${spec.name} simdKind=${simdKind}`);
      assert(poolCur === (spec.mt ? Math.min(opts.threads, poolMax) : 0), `${spec.name} poolCur=${poolCur}, poolMax=${poolMax}`);
      assert(spec.mt ? poolMax === 32 : poolMax === 0, `${spec.name} poolMax=${poolMax}`);
      if (spec.mt) {
        assert(M.PThread && typeof M.PThread.terminateAllThreads === 'function', `${spec.name} missing exported M.PThread.terminateAllThreads`);
      }
      assert(M.HEAP8 instanceof Int8Array, `${spec.name} missing exported M.HEAP8`);

      console.log(`  [PASS] encoder/${spec.name.padEnd(17)} (${spec.inTree ? 'in-tree' : 'tmp-MT '}) | ${info} | pool=${poolCur}/${poolMax}`);
    }

    // ------------------------------------------------------------------------
    // 2. Test basisu_exr.js
    // ------------------------------------------------------------------------
    console.log('\n--- [2/6] Testing webgl/exr/build/basisu_exr.js ---');
    assert(fs.existsSync(EXR_PATH), `Missing EXR module: ${EXR_PATH}`);
    {
      const exrFactory = require(EXR_PATH);
      const EXR = await exrFactory();
      assert(typeof EXR.decodeEXR === 'function', 'EXR.decodeEXR missing');

      for (const exrName of ['Desk.exr', 'memorial.exr']) {
        const exrBytes = new Uint8Array(fs.readFileSync(path.join(TEST_FILES, exrName)));
        const t0 = performance.now();
        const dec = EXR.decodeEXR(exrBytes);
        const dt = (performance.now() - t0).toFixed(1);
        assert(dec && dec.width > 0 && dec.height > 0, `decodeEXR(${exrName}) returned null/empty`);
        assert(dec.pixels instanceof Float32Array, `decodeEXR(${exrName}) pixels not Float32Array`);
        assert(dec.pixels.length === dec.width * dec.height * 4, `decodeEXR(${exrName}) length mismatch`);
        let nonFinite = 0;
        let maxRGB = -Infinity;
        let minRGB = Infinity;
        let nonZero = 0;
        for (let i = 0; i < dec.pixels.length; i += 4) {
          const r = dec.pixels[i];
          const g = dec.pixels[i + 1];
          const b = dec.pixels[i + 2];
          const a = dec.pixels[i + 3];
          if (!Number.isFinite(r) || !Number.isFinite(g) || !Number.isFinite(b) || !Number.isFinite(a)) nonFinite++;
          if (r !== 0 || g !== 0 || b !== 0) nonZero++;
          if (r > maxRGB) maxRGB = r;
          if (g > maxRGB) maxRGB = g;
          if (b > maxRGB) maxRGB = b;
          if (r < minRGB) minRGB = r;
          if (g < minRGB) minRGB = g;
          if (b < minRGB) minRGB = b;
        }
        assert(nonFinite === 0, `${exrName} had ${nonFinite} non-finite pixels`);
        assert(nonZero > dec.width * dec.height * 0.5, `${exrName} mostly zero`);
        console.log(`  [PASS] basisu_exr.decodeEXR(${exrName}): ${dec.width}x${dec.height}, floats=${dec.pixels.length}, RGB=[${minRGB.toFixed(4)}, ${maxRGB.toFixed(2)}], ${dt}ms`);
      }
      const bad = EXR.decodeEXR(new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8]));
      assert(bad === null, 'decodeEXR on invalid bytes should return null');
      console.log('  [PASS] basisu_exr.decodeEXR(invalid) cleanly returned null');
    }

    // Load test images & decode reference RGBA32 for kodim19.png
    const pngBytes = new Uint8Array(fs.readFileSync(path.join(TEST_FILES, 'kodim19.png')));
    const exrHdrBytes = new Uint8Array(fs.readFileSync(path.join(TEST_FILES, 'memorial.exr')));
    const stT = transcoders[0].M;
    let refW = 0;
    let refH = 0;
    let refRGBA;
    const refImg = new stT.ImageFile(pngBytes, stT.image_format.cPNG.value);
    try {
      assert(refImg.isValid(), 'ImageFile(kodim19.png) invalid');
      refW = refImg.getWidth();
      refH = refImg.getHeight();
      assert(refImg.startTranscoding() !== 0, 'ImageFile.startTranscoding failed');
      refRGBA = new Uint8Array(refImg.getImageTranscodedSizeInBytes(stT.transcoder_texture_format.cTFRGBA32.value));
      assert(refImg.transcodeImageWithFlags(refRGBA, stT.transcoder_texture_format.cTFRGBA32.value, 0) !== 0, 'ImageFile transcode RGBA32 failed');
    } finally {
      refImg.close();
      refImg.delete();
    }
    console.log(`\nReference LDR image: kodim19.png (${refW}x${refH}, ${pngBytes.length} bytes PNG)`);
    console.log(`Reference HDR image: memorial.exr (${exrHdrBytes.length} bytes EXR)\n`);

    // ------------------------------------------------------------------------
    // 3. Encode all format cases across active encoder variants
    // ------------------------------------------------------------------------
    console.log(`--- [3/6] Encoding 10 format cases across ${encoders.length} encoder variant(s) ---`);
    const FORMAT_CASES = [
      { id: 'ETC1S',                hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cETC1S.value, 128, 1, true); } },
      { id: 'UASTC_LDR_4x4',        hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cUASTC_LDR_4x4.value, -1, 1, true); enc.setKTX2UASTCSupercompression(true); } },
      { id: 'XUASTC_LDR_4x4',       hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_4x4.value, 75, 1, true); } },
      { id: 'XUASTC_LDR_6x6_NODCT', hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_6x6.value, 75, 1, true); enc.setXUASTCLDRUseDCT(false); } },
      { id: 'XUASTC_LDR_6x6_DCT',   hdr: false, allowIdctTieBreak: true,  setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_6x6.value, 75, 1, true); enc.setXUASTCLDRUseDCT(true); } },
      { id: 'XUASTC_LDR_8x8',       hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_8x8.value, 75, 1, true); } },
      { id: 'XUASTC_LDR_10x10',     hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_10x10.value, 75, 1, true); } },
      { id: 'XUASTC_LDR_12x12',     hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUASTC_LDR_12x12.value, 75, 1, true); } },
      { id: 'XUBC7',                hdr: false, allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatModeAndQualityEffort(M.basis_tex_format.cXUBC7.value, -1, 1, true); } },
      { id: 'UASTC_HDR_4x4',        hdr: true,  allowIdctTieBreak: false, setup: (enc, M) => { enc.setFormatMode(M.basis_tex_format.cUASTC_HDR_4x4.value); enc.setUASTCHDRQualityLevel(0); enc.setKTX2UASTCSupercompression(true); } },
    ];

    const encodedKtx2 = {};
    const encBuf = new Uint8Array(16 * 1024 * 1024);

    for (const fc of FORMAT_CASES) {
      encodedKtx2[fc.id] = {};
      const lineParts = [];
      for (const { spec, M } of encoders) {
        const enc = new M.BasisEncoder();
        try {
          enc.setCreateKTX2File(true);
          enc.setComputeStats(true);
          enc.setPrintStats(false);
          enc.setStatusOutput(false);
          enc.controlThreading(spec.mt);
          if (fc.hdr) {
            const ok = enc.setSliceSourceImageHDR(0, exrHdrBytes, 0, 0, M.hdr_image_type.cHITEXRImage.value, false, 1.0);
            assert(ok, `setSliceSourceImageHDR failed for ${fc.id} on ${spec.name}`);
          } else {
            const ok = enc.setSliceSourceImage(0, pngBytes, 0, 0, M.ldr_image_type.cPNGImage.value);
            assert(ok, `setSliceSourceImage failed for ${fc.id} on ${spec.name}`);
          }
          fc.setup(enc, M);

          const t0 = performance.now();
          const numBytes = enc.encode(encBuf);
          const dt = performance.now() - t0;
          const psnr = enc.getLastEncodeMip0RGBAPSNR();

          assert(numBytes > 64, `encode failed (${numBytes} bytes) for ${fc.id} on ${spec.name}`);
          const ktx2 = encBuf.slice(0, numBytes);
          assert(
            ktx2[0] === 0xAB && ktx2[1] === 0x4B && ktx2[2] === 0x54 && ktx2[3] === 0x58 && ktx2[5] === 0x32 && ktx2[6] === 0x30,
            `Invalid KTX2 magic for ${fc.id} on ${spec.name}`
          );
          assert(psnr > 15.0, `Unexpectedly low PSNR (${psnr.toFixed(2)} dB) for ${fc.id} on ${spec.name}`);

          const hash = sha256(ktx2);
          encodedKtx2[fc.id][spec.name] = { bytes: ktx2, sha: hash, psnr, ms: dt };
          lineParts.push(`${spec.name}:${numBytes}B/${psnr.toFixed(2)}dB/${dt.toFixed(0)}ms`);
        } finally {
          enc.delete();
        }
      }
      const entries = Object.entries(encodedKtx2[fc.id]);
      const uniqueShas = new Set(entries.map(([, v]) => v.sha));
      const scalarEntries = entries.filter(([k]) => !k.includes('SIMD'));
      const simdEntries = entries.filter(([k]) => k.includes('SIMD'));
      const scalarShas = new Set(scalarEntries.map(([, v]) => v.sha));
      const simdShas = new Set(simdEntries.map(([, v]) => v.sha));

      // XUASTC LDR encoder uses SIMD float kernels that can differ by a few bytes between scalar and WASM SIMD
      // (while remaining bit-exact within scalar [ST/MT/MT-WASM64] and within SIMD [MT-SIMD/MT-WASM64-SIMD]).
      // All other formats (ETC1S, UASTC_LDR_4x4, XUBC7, UASTC_HDR_4x4) must be bit-exact across all 5 variants.
      const allowScalarSimdSplit = fc.id.startsWith('XUASTC_LDR_');
      let parityOk = false;
      let parityNote = '';
      if (uniqueShas.size === 1) {
        parityOk = true;
        parityNote = `uniqueKTX2=1`;
      } else if (allowScalarSimdSplit && scalarShas.size === 1 && simdShas.size === 1) {
        const psnrDiff = Math.abs(scalarEntries[0][1].psnr - simdEntries[0][1].psnr);
        if (psnrDiff <= 0.05) {
          parityOk = true;
          parityNote = `uniqueKTX2=2 (scalar=exact, simd=exact, dPSNR=${psnrDiff.toFixed(3)}dB)`;
        } else {
          parityNote = `uniqueKTX2=2 (scalar/simd dPSNR=${psnrDiff.toFixed(3)}dB > 0.05dB)`;
        }
      } else {
        parityNote = `uniqueKTX2=${uniqueShas.size} (scalar=${scalarShas.size}, simd=${simdShas.size})`;
      }

      if (!parityOk) {
        const detail = entries
          .map(([k, v]) => `${k}:${v.bytes.length}B/${v.sha.slice(0, 12)}`)
          .join(', ');
        failures.push(`Encoder KTX2 parity mismatch on ${fc.id} (${parityNote}: ${detail})`);
      }
      console.log(`  [${parityOk ? 'PASS' : 'FAIL'}] ${fc.id.padEnd(20)} | ${lineParts.join(' | ')} | ${parityNote}`);
    }

    // ------------------------------------------------------------------------
    // 4. Transcode all canonical KTX2s across all active transcoder variants
    // ------------------------------------------------------------------------
    console.log(`\n--- [4/6] Transcoding all 10 format cases across ${transcoders.length} transcoder variants (SHA-256 parity) ---`);

    const LDR_TARGETS = [
      { name: 'RGBA32', enumName: 'cTFRGBA32' },
      { name: 'BC7_RGBA', enumName: 'cTFBC7_RGBA' },
      { name: 'ASTC_4x4', enumName: 'cTFASTC_4x4_RGBA' },
      { name: 'ETC2_RGBA', enumName: 'cTFETC2_RGBA' },
    ];
    const HDR_TARGETS = [
      { name: 'RGBA_HALF', enumName: 'cTFRGBA_HALF' },
      { name: 'BC6H', enumName: 'cTFBC6H' },
      { name: 'ASTC_HDR_4x4', enumName: 'cTFASTC_HDR_4x4_RGBA' },
    ];

    for (const fc of FORMAT_CASES) {
      const ktx2Data = encodedKtx2[fc.id].ST.bytes;
      const targets = fc.hdr ? HDR_TARGETS.slice() : LDR_TARGETS.slice();

      let blockW = 0;
      let blockH = 0;
      const probe = new stT.KTX2File(ktx2Data);
      try {
        assert(probe.isValid() && probe.startTranscoding() !== 0, `Probe KTX2 failed for ${fc.id}`);
        const stripes = probe.getImageLevelNumStripes(0, 0, 0);
        blockW = probe.getBlockWidth();
        blockH = probe.getBlockHeight();
        const nativeAstcFmt = stT.getTranscoderTextureFormatFromBasisTexFormat(probe.getBasisTexFormat());
        const astc4x4Fmt = stT.transcoder_texture_format.cTFASTC_4x4_RGBA.value;
        if (!fc.hdr && (blockW !== 4 || blockH !== 4)) {
          assert(nativeAstcFmt !== astc4x4Fmt, `Expected non-4x4 native ASTC format for ${fc.id}`);
          assert(probe.isTranscodeFormatSupported(nativeAstcFmt), `Native ASTC target unexpectedly unsupported for ${fc.id}`);
          targets.push({ name: 'NATIVE_ASTC', fmtValue: nativeAstcFmt });
        }
        console.log(`\n  Format: ${fc.id} (${probe.getWidth()}x${probe.getHeight()}, block=${blockW}x${blockH}, stripes=${stripes.numStripes}, primed=${stripes.primedModels})`);
      } finally {
        probe.close();
        probe.delete();
      }

      for (const tgt of targets) {
        const results = {};

        for (const { spec, M } of transcoders) {
          const fmtVal = tgt.fmtValue !== undefined ? tgt.fmtValue : M.transcoder_texture_format[tgt.enumName].value;
          const ktx2 = new M.KTX2File(ktx2Data);
          try {
            assert(ktx2.isValid(), `KTX2File invalid for ${fc.id} on ${spec.name}`);
            assert(ktx2.startTranscoding() !== 0, `startTranscoding failed for ${fc.id} on ${spec.name}`);
            assert(ktx2.isTranscodeFormatSupported(fmtVal), `Target ${tgt.name} unexpectedly unsupported for ${fc.id} on ${spec.name}`);

            const outW = ktx2.getWidth();
            const outH = ktx2.getHeight();
            const dstSize = ktx2.getImageTranscodedSizeInBytes(0, 0, 0, fmtVal);
            assert(dstSize > 0, `dstSize=0 for ${fc.id}->${tgt.name} on ${spec.name}`);
            const dst = new Uint8Array(dstSize);
            const flags = spec.mt ? M.basisu_decode_flags.cDecodeFlagsAllowJobPool.value : 0;

            const t0 = performance.now();
            const ok = ktx2.transcodeImageWithFlags(dst, 0, 0, 0, fmtVal, flags);
            const dt = performance.now() - t0;
            assert(ok !== 0, `transcodeImageWithFlags failed for ${fc.id}->${tgt.name} on ${spec.name}`);

            let extra = '';
            if (tgt.name === 'RGBA32') {
              const { psnr, nonZeroRatio } = computeRGBPSNR(refRGBA, dst);
              assert(nonZeroRatio > 0.9, `Mostly zero RGBA32 pixels for ${fc.id} on ${spec.name}`);
              assert(psnr > 20.0, `Low transcoded PSNR ${psnr.toFixed(2)} dB for ${fc.id} on ${spec.name}`);
              extra = `psnr=${psnr.toFixed(2)}dB`;
            } else if (tgt.name === 'RGBA_HALF') {
              const { minVal, maxVal } = verifyHalfRGBA(dst, outW, outH, M);
              extra = `range=[${minVal.toFixed(3)},${maxVal.toFixed(1)}]`;
            } else {
              let nz = 0;
              for (let i = 0; i < dst.length; i++) if (dst[i] !== 0) nz++;
              assert(nz > dst.length * 0.1, `Compressed output nearly all zero for ${fc.id}->${tgt.name} on ${spec.name}`);
            }

            results[spec.name] = { bytes: dst, sha: sha256(dst), ms: dt, extra };
          } finally {
            ktx2.close();
            ktx2.delete();
          }
        }

        const scalarNames = transcoders.filter((t) => !t.spec.simd).map((t) => t.spec.name);
        const simdNames = transcoders.filter((t) => t.spec.simd).map((t) => t.spec.name);
        const scalarExact = new Set(scalarNames.map((n) => results[n].sha)).size === 1;
        const simdExact = new Set(simdNames.map((n) => results[n].sha)).size === 1;
        const allExact = new Set(Object.values(results).map((r) => r.sha)).size === 1;
        const diffVsSimd = compareBuffers(results.ST.bytes, results['ST-SIMD'].bytes);
        const stInfo = results.ST.extra ? ` (${results.ST.extra})` : '';
        const shaShort = results.ST.sha.slice(0, 16);
        const fastLabel = results['MT-WASM64-SIMD']
          ? `MT-W64-SIMD=${results['MT-WASM64-SIMD'].ms.toFixed(1)}ms`
          : `ST-SIMD=${results['ST-SIMD'].ms.toFixed(1)}ms`;

        if (allExact) {
          console.log(`    [PASS] ${tgt.name.padEnd(13)} | ALL ${transcoders.length} BIT-EXACT | sha256=${shaShort}... | ${results.ST.bytes.length}B${stInfo} | ST=${results.ST.ms.toFixed(1)}ms ${fastLabel}`);
        } else if (fc.allowIdctTieBreak && scalarExact && simdExact && diffVsSimd.diffBytes >= 0) {
          // Documented idct_2d_sse41_sum vs scalar IDCT floating-point summation-order tie-break
          // (see transcoder/basisu_idct_sse41.h:5-6). Must still be 100% bit-exact within scalar
          // variants and 100% bit-exact within SIMD variants, with identical lengths and tiny diff.
          const frac = diffVsSimd.diffBytes / diffVsSimd.totalBytes;
          const okTieBreak = tgt.name === 'RGBA32'
            ? (computeRGBPSNR(results.ST.bytes, results['ST-SIMD'].bytes).psnr > 60.0 && frac < 0.001)
            : (frac < 0.005);
          if (okTieBreak) {
            console.log(`    [PASS] ${tgt.name.padEnd(13)} | SCALAR & SIMD GROUPS BIT-EXACT (expected IDCT tie-break: ${diffVsSimd.diffBytes}/${diffVsSimd.totalBytes}B) | ST=${results.ST.ms.toFixed(1)}ms ${fastLabel}`);
          } else {
            const msg = `IDCT tie-break exceeded bound on ${fc.id}->${tgt.name}: diffBytes=${diffVsSimd.diffBytes}/${diffVsSimd.totalBytes} maxDiff=${diffVsSimd.maxDiff}`;
            console.log(`    [FAIL] ${tgt.name.padEnd(13)} | ${msg}`);
            failures.push(msg);
          }
        } else {
          const msg = `PARITY MISMATCH on ${fc.id}->${tgt.name}: scalarExact=${scalarExact}, simdExact=${simdExact}, ST vs ST-SIMD diffBytes=${diffVsSimd.diffBytes}/${diffVsSimd.totalBytes} maxDiff=${diffVsSimd.maxDiff}`;
          console.log(`    [FAIL] ${tgt.name.padEnd(13)} | ${msg}`);
          for (const k of Object.keys(results)) {
            console.log(`           ${k.padEnd(15)} sha256=${results[k].sha.slice(0, 24)}...`);
          }
          failures.push(msg);
        }
      }
    }

    // ------------------------------------------------------------------------
    // 5. Cross-check non-ST encoder outputs + .basis container (BasisFile)
    // ------------------------------------------------------------------------
    console.log('\n--- [5/6] Cross-checking encoder KTX2 outputs + BasisFile (.basis) container ---');
    if (encoders.length > 1) {
      const mt64SimdT = transcoders[transcoders.length - 1].M;
      let checked = 0;
      let crossFailures = 0;
      for (const fc of FORMAT_CASES) {
        for (const { spec } of encoders) {
          if (spec.name === 'ST') continue;
          const ktx2Data = encodedKtx2[fc.id][spec.name].bytes;
          const tgtEnum = fc.hdr ? 'cTFRGBA_HALF' : 'cTFRGBA32';
          const outs = [];
          for (const [tName, tM, isMT] of [['ST', stT, false], ['MT-WASM64-SIMD', mt64SimdT, true]]) {
            const fmtVal = tM.transcoder_texture_format[tgtEnum].value;
            const k = new tM.KTX2File(ktx2Data);
            try {
              assert(k.isValid() && k.startTranscoding() !== 0, `Cross-check open failed: ${fc.id} from encoder/${spec.name} on ${tName}`);
              const dst = new Uint8Array(k.getImageTranscodedSizeInBytes(0, 0, 0, fmtVal));
              const flags = isMT ? tM.basisu_decode_flags.cDecodeFlagsAllowJobPool.value : 0;
              assert(k.transcodeImageWithFlags(dst, 0, 0, 0, fmtVal, flags) !== 0, `Cross-check transcode failed: ${fc.id} from encoder/${spec.name} on ${tName}`);
              if (!fc.hdr) {
                const { psnr } = computeRGBPSNR(refRGBA, dst);
                assert(psnr > 20.0, `Low cross-check PSNR ${psnr} for ${fc.id} from encoder/${spec.name}`);
              } else {
                verifyHalfRGBA(dst, k.getWidth(), k.getHeight(), tM);
              }
              outs.push({ tName, dst, sha: sha256(dst) });
            } finally {
              k.close();
              k.delete();
            }
          }
          const match = outs[0].sha === outs[1].sha;
          if (!match) {
            const d = compareBuffers(outs[0].dst, outs[1].dst);
            const okTie = fc.allowIdctTieBreak && !fc.hdr && d.diffBytes >= 0
              && (d.diffBytes / d.totalBytes) < 0.001
              && computeRGBPSNR(outs[0].dst, outs[1].dst).psnr > 60.0;
            if (!okTie) {
              const msg = `Cross-check parity mismatch on encoder/${spec.name} ${fc.id}: diffBytes=${d.diffBytes}/${d.totalBytes} maxDiff=${d.maxDiff}`;
              console.log(`  [FAIL] ${msg}`);
              failures.push(msg);
              crossFailures++;
            }
          }
          checked++;
        }
      }
      if (crossFailures === 0) {
        console.log(`  [PASS] Cross-checked ${checked} non-ST encoder KTX2 outputs on ST vs MT-WASM64-SIMD`);
      } else {
        console.log(`  [FAIL] ${crossFailures}/${checked} non-ST encoder KTX2 cross-checks failed`);
      }
    }

    for (const basisFmt of ['cETC1S', 'cUASTC_LDR_4x4']) {
      const M = encoders[0].M;
      const enc = new M.BasisEncoder();
      let basisBytes;
      try {
        enc.setCreateKTX2File(false);
        enc.setPrintStats(false);
        enc.setStatusOutput(false);
        assert(enc.setSliceSourceImage(0, pngBytes, 0, 0, M.ldr_image_type.cPNGImage.value), '.basis setSliceSourceImage failed');
        enc.setFormatModeAndQualityEffort(M.basis_tex_format[basisFmt].value, basisFmt === 'cETC1S' ? 128 : -1, 1, true);
        const n = enc.encode(encBuf);
        assert(n > 64, `.basis encode failed for ${basisFmt}`);
        basisBytes = encBuf.slice(0, n);
      } finally {
        enc.delete();
      }

      const shas = [];
      for (const { spec, M: tM } of transcoders) {
        const bf = new tM.BasisFile(basisBytes);
        try {
          // Verify BasisFile <-> KTX2File parity APIs (#1-#6)
          assert(bf.isValid() === true, `BasisFile.isValid() false for ${basisFmt} on ${spec.name}`);
          assert(bf.getTextureType() === tM.basis_texture_type.cBASISTexType2D.value, `BasisFile.getTextureType() mismatch for ${basisFmt} on ${spec.name}`);
          assert(bf.isVideo() === false, `BasisFile.isVideo() expected false for ${basisFmt} on ${spec.name}`);
          assert(bf.isBC() === false, `BasisFile.isBC() expected false for ${basisFmt} on ${spec.name}`);
          assert(typeof bf.isSRGB() === 'boolean', `BasisFile.isSRGB() not boolean for ${basisFmt} on ${spec.name}`);
          const desc = bf.getFileDesc();
          assert(desc.texType === tM.basis_texture_type.cBASISTexType2D.value, `BasisFileDesc.texType mismatch on ${spec.name}`);
          assert(desc.srgb === bf.isSRGB(), `BasisFileDesc.srgb !== isSRGB() on ${spec.name}`);
          assert(bf.getLDRHDRUpconversionNitMultiplier() === 0, `BasisFile nit multiplier expected 0 on LDR ${basisFmt}`);
          assert(bf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFRGBA32.value) === true, `BasisFile RGBA32 unsupported on ${spec.name}`);
          assert(bf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFBC7_RGBA.value) === true, `BasisFile BC7 unsupported on ${spec.name}`);
          assert(bf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFBC6H.value) === false, `BasisFile LDR unexpectedly supports BC6H on ${spec.name}`);
          // kodim19 is 512x768 (768 is non-PoT), so PVRTC1 must report false
          assert(bf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFPVRTC1_4_RGB.value) === false, `BasisFile non-PoT unexpectedly supports PVRTC1 on ${spec.name}`);
          assert(bf.isTranscodeFormatSupported(99999) === false, `BasisFile out-of-range format unexpectedly supported on ${spec.name}`);
          // KVD parity: BasisULibVers is written by basisu encoder into .basis extended section
          assert(bf.getTotalKeys() >= 1, `BasisFile.getTotalKeys() expected >= 1 on ${spec.name}`);
          assert(bf.hasKey('BasisULibVers') === true, `BasisFile.hasKey('BasisULibVers') expected true on ${spec.name}`);
          assert(bf.hasKey('NoSuchKey_XYZ') === false, `BasisFile.hasKey(missing) expected false on ${spec.name}`);
          const ksz = bf.getKeyValueSize('BasisULibVers');
          assert(ksz >= 2, `BasisFile.getKeyValueSize('BasisULibVers') too small: ${ksz}`);
          const kbuf = new Uint8Array(ksz);
          assert(bf.getKeyValue('BasisULibVers', kbuf) !== 0, `BasisFile.getKeyValue('BasisULibVers') failed on ${spec.name}`);
          assert(kbuf[ksz - 1] === 0, `BasisFile.getKeyValue('BasisULibVers') not NUL-terminated`);
          assert(bf.getKey(99999) === '', `BasisFile.getKey(out-of-range) expected empty string`);

          assert(bf.getNumImages() === 1 && bf.startTranscoding() !== 0, `BasisFile failed for ${basisFmt} on ${spec.name}`);
          const fmtVal = tM.transcoder_texture_format.cTFRGBA32.value;
          const dst = new Uint8Array(bf.getImageTranscodedSizeInBytes(0, 0, fmtVal));
          const flags = spec.mt ? tM.basisu_decode_flags.cDecodeFlagsAllowJobPool.value : 0;
          assert(bf.transcodeImageWithFlags(dst, 0, 0, fmtVal, flags) !== 0, `BasisFile transcode failed for ${basisFmt} on ${spec.name}`);
          const { psnr } = computeRGBPSNR(refRGBA, dst);
          assert(psnr > 25.0, `BasisFile low PSNR ${psnr}`);
          shas.push(sha256(dst));
        } finally {
          bf.close();
          assert(bf.isValid() === false, `BasisFile.isValid() expected false after close() on ${spec.name}`);
          assert(bf.getTextureType() === tM.basis_texture_type.cBASISTexTypeTotal.value, `BasisFile.getTextureType() expected cBASISTexTypeTotal after close()`);
          assert(bf.getTotalKeys() === 0 && !bf.hasKey('BasisULibVers') && !bf.isSRGB() && !bf.isVideo(), `BasisFile stale metadata after close()`);
          assert(bf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFRGBA32.value) === false, `BasisFile format supported after close()`);
          bf.delete();
        }
        // Invalid .basis buffer safety check
        const badBf = new tM.BasisFile(new Uint8Array([0x73, 0x42, 0, 0, 1, 2, 3, 4]));
        try {
          assert(badBf.isValid() === false, `Invalid BasisFile reported isValid()=true on ${spec.name}`);
          assert(badBf.getTextureType() === tM.basis_texture_type.cBASISTexTypeTotal.value, `Invalid BasisFile textureType sentinel mismatch`);
          assert(badBf.getFileDesc().texType === tM.basis_texture_type.cBASISTexTypeTotal.value, `Invalid BasisFileDesc.texType sentinel mismatch`);
          assert(badBf.isTranscodeFormatSupported(tM.transcoder_texture_format.cTFRGBA32.value) === false, `Invalid BasisFile format supported`);
        } finally {
          badBf.close();
          badBf.delete();
        }
      }
      const allExact = new Set(shas).size === 1;
      if (!allExact) failures.push(`BasisFile parity mismatch on ${basisFmt}`);
      console.log(`  [${allExact ? 'PASS' : 'FAIL'}] BasisFile (.basis) ${basisFmt}: ${basisBytes.length}B | ALL ${transcoders.length} BIT-EXACT=${allExact} | sha256=${shas[0].slice(0, 16)}...`);
    }
  } finally {
    // ------------------------------------------------------------------------
    // 6. Always shut down MT global job pools so Node.js exits cleanly
    // ------------------------------------------------------------------------
    const mtModules = [...transcoders, ...encoders].filter((x) => x.spec.mt);
    if (mtModules.length > 0) {
      console.log(`\n--- [6/6] Shutting down ${mtModules.length} MT global job pools ---`);
      for (const { spec, M } of mtModules) {
        try {
          const ok = M.setGlobalJobPoolThreads(0);
          const rem = M.getGlobalJobPoolThreads();
          if (!ok || rem !== 0) {
            poolShutdownFailed = true;
            failures.push(`Clean pool shutdown failed for ${spec.name}: ok=${ok}, remaining=${rem}`);
          }
        } catch (err) {
          poolShutdownFailed = true;
          failures.push(`Exception shutting down pool for ${spec.name}: ${err.message}`);
        }
      }
      if (!poolShutdownFailed) {
        console.log(`  [PASS] All ${mtModules.length} MT worker pools shut down cleanly.`);
      } else {
        console.error('  [FAIL] One or more MT worker pools failed to shut down cleanly.');
      }
    }
  }

  console.log('\n========================================================================');
  if (failures.length === 0) {
    console.log('ALL NODE.JS WASM TESTS PASSED!');
  } else {
    console.error(`COMPLETED WITH ${failures.length} FAILURE(S):`);
    for (const f of failures) console.error('  -', f);
    process.exitCode = 1;
  }
  console.log('========================================================================');
  if (poolShutdownFailed) {
    process.exit(1);
  }
}

main().catch((err) => {
  console.error('FATAL ERROR:', err);
  process.exit(1);
});
