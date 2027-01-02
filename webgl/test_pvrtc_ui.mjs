#!/usr/bin/env node
// Lightweight Node.js regression tests for the WebGL PVRTC1 square power-of-2 rule,
// KTX2 Studio KTX2/DDS note emission & target override exclusion, and basisu_image's
// formatUsable() / buildFormatList() / defaultFormatIndex() logic.
//
// Executes the real, unmodified scripts from webgl/basisu_image/app.js and
// webgl/ktx2_studio/index.html inside Node vm sandboxes with minimal DOM mocks.
//
// Usage:
//   node webgl/test_pvrtc_ui.mjs

import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import assert from 'node:assert/strict';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';

const WEBGL_DIR = path.dirname(fileURLToPath(import.meta.url));
const BASISU_IMAGE_APP_JS = path.join(WEBGL_DIR, 'basisu_image', 'app.js');
const KTX2_STUDIO_HTML = path.join(WEBGL_DIR, 'ktx2_studio', 'index.html');

// ---------------------------------------------------------------------------
// Minimal DOM mock sufficient to load app.js and ktx2_studio's inline script.
// ---------------------------------------------------------------------------
function makeElement(tag = 'div', id = '') {
  const classes = new Set();
  const children = [];
  const attrs = new Map();
  let innerHtml = '';
  let text = '';
  const el = {
    tagName: tag.toUpperCase(),
    id,
    value: '0',
    checked: false,
    disabled: false,
    hidden: false,
    title: '',
    innerText: '',
    options: [],
    style: {},
    dataset: {},
    children,
    get childElementCount() { return children.length; },
    get textContent() { return text; },
    set textContent(v) { text = String(v); if (text === '') children.length = 0; },
    get innerHTML() { return innerHtml; },
    set innerHTML(v) { innerHtml = String(v); if (innerHtml === '') { children.length = 0; el.options.length = 0; } },
    className: '',
    classList: {
      add(...cs) { for (const c of cs) classes.add(c); },
      remove(...cs) { for (const c of cs) classes.delete(c); },
      contains(c) { return classes.has(c); },
      toggle(c, force) {
        if (force === undefined) {
          if (classes.has(c)) { classes.delete(c); return false; }
          classes.add(c); return true;
        }
        if (force) classes.add(c); else classes.delete(c);
        return !!force;
      },
    },
    appendChild(child) {
      children.push(child);
      if (child && child.tagName === 'OPTION') el.options.push(child);
      return child;
    },
    append(...nodes) { for (const n of nodes) el.appendChild(n); },
    prepend(...nodes) { for (const n of nodes) children.unshift(n); },
    after() {},
    before() {},
    remove() {},
    addEventListener() {},
    removeEventListener() {},
    setAttribute(k, v) { attrs.set(k, String(v)); },
    getAttribute(k) { return attrs.has(k) ? attrs.get(k) : null; },
    closest(sel) {
      if (sel === 'label') {
        if (!el._label) el._label = makeElement('label');
        return el._label;
      }
      return null;
    },
    querySelector() { return null; },
    querySelectorAll() { return []; },
    focus() {},
    blur() {},
    scrollIntoView() {},
    showModal() {},
    getContext() { return null; },
  };
  return el;
}

function makeMockEnv() {
  const byId = new Map();
  const getById = (id) => {
    if (!byId.has(id)) byId.set(id, makeElement('div', id));
    return byId.get(id);
  };
  const document = {
    getElementById: getById,
    createElement: (tag) => makeElement(tag),
    querySelector: () => null,
    querySelectorAll: () => [],
    addEventListener() {},
    body: makeElement('body'),
    documentElement: makeElement('html'),
  };
  const windowObj = {
    location: { search: '', href: 'http://localhost/' },
    addEventListener() {},
    removeEventListener() {},
    matchMedia: () => ({ matches: false, addEventListener() {} }),
    devicePixelRatio: 1,
    navigator: { hardwareConcurrency: 4, userAgent: 'node-test' },
    document,
    performance,
    URLSearchParams,
    console,
    setTimeout,
    clearTimeout,
    Uint8Array,
    Uint16Array,
    Int32Array,
    Uint32Array,
    Float32Array,
    ArrayBuffer,
    DataView,
    Math,
    Number,
    String,
    Boolean,
    Array,
    Object,
    Map,
    Set,
    JSON,
    Error,
    RegExp,
    Promise,
  };
  windowObj.window = windowObj;
  windowObj.self = windowObj;
  windowObj.globalThis = windowObj;
  return { byId, getById, document, windowObj };
}

let passed = 0;
function runTest(name, fn) {
  try {
    fn();
  } catch (err) {
    console.error(`  [FAIL] ${name}`);
    throw err;
  }
  passed++;
  console.log(`  [PASS] ${name}`);
}

// ===========================================================================
// Part 1: webgl/basisu_image/app.js
// ===========================================================================
console.log('--- [1/2] webgl/basisu_image/app.js PVRTC1 square-PoT rules ---');

function loadBasisuImageVm() {
  const env = makeMockEnv();
  const code = fs.readFileSync(BASISU_IMAGE_APP_JS, 'utf8');
  // Stub globals that app.js may reference on top-level init
  env.windowObj.detectWasmFeatures = async () => ({});
  env.windowObj.fillUrlOptionsHelp = async () => {};
  const ctx = vm.createContext(env.windowObj);
  vm.runInContext(code, ctx, { filename: BASISU_IMAGE_APP_JS });
  // Expose const/function bindings cleanly via an accessor helper in the same realm
  const api = vm.runInContext(
    `({ FORMATS, S, isPow2, mip0Size, formatUsable, buildFormatList, defaultFormatIndex, gpuCan })`,
    ctx
  );
  return { env, ctx, api };
}

function setupBasisuImage(api, env, { width, height, hdr = false, hasAlpha = true, div4 = '0', pvrtcGpu = true, otherGpu = false, supported = true }) {
  const tfMap = {};
  api.FORMATS.forEach((f, idx) => { tfMap[f.id] = { value: idx + 1 }; });
  api.S.module = { transcoder_texture_format: tfMap };
  api.S.hdr = hdr;
  api.S.contextLost = false;
  api.S.fmtIndex = -1;
  api.S.view = {
    caps: {
      has: {
        pvrtc: pvrtcGpu,
        astc4x4: otherGpu,
        bc7: otherGpu,
        etc2rgba: otherGpu,
        etc2rgb: otherGpu,
        bc3: otherGpu,
        bc1: otherGpu,
        etc1: otherGpu,
      },
    },
  };
  api.S.img = {
    getWidth: () => width,
    getHeight: () => height,
    getHasAlpha: () => hasAlpha,
    isTranscodeFormatSupported: () => supported,
  };
  env.getById('chk-mips').checked = false;
  env.getById('sel-div4').value = String(div4);
}

runTest('basisu_image: isPow2 edge cases', () => {
  const { api } = loadBasisuImageVm();
  assert.equal(api.isPow2(0), false);
  assert.equal(api.isPow2(-4), false);
  assert.equal(api.isPow2(1), true);
  assert.equal(api.isPow2(2), true);
  assert.equal(api.isPow2(3), false);
  assert.equal(api.isPow2(256), true);
  assert.equal(api.isPow2(512), true);
  assert.equal(api.isPow2(300), false);
});

runTest('basisu_image: square PoT enables PVRTC1 RGB & RGBA and selects it as default when only PVRTC is on GPU', () => {
  const { env, api } = loadBasisuImageVm();
  const pvrtcRgba = api.FORMATS.find((f) => f.id === 'cTFPVRTC1_4_RGBA');
  const pvrtcRgb = api.FORMATS.find((f) => f.id === 'cTFPVRTC1_4_RGB');
  assert.ok(pvrtcRgba && pvrtcRgba.pvrtc);
  assert.ok(pvrtcRgb && pvrtcRgb.pvrtc);

  for (const dim of [16, 64, 256, 512]) {
    setupBasisuImage(api, env, { width: dim, height: dim, hasAlpha: true, pvrtcGpu: true, otherGpu: false });
    const uRgba = api.formatUsable(pvrtcRgba);
    const uRgb = api.formatUsable(pvrtcRgb);
    assert.equal(uRgba.ok, true, `${dim}x${dim} RGBA ok`);
    assert.equal(uRgba.why, '', `${dim}x${dim} RGBA why`);
    assert.equal(uRgb.ok, true, `${dim}x${dim} RGB ok`);
    assert.equal(uRgb.why, '', `${dim}x${dim} RGB why`);

    const defIdx = api.defaultFormatIndex();
    assert.equal(api.FORMATS[defIdx].id, 'cTFPVRTC1_4_RGBA', `${dim}x${dim} default with alpha`);

    api.buildFormatList();
    const listItems = env.getById('format-list').children;
    const rgbaIdx = api.FORMATS.filter((f) => !f.hdr).findIndex((f) => f.id === 'cTFPVRTC1_4_RGBA');
    const li = listItems[rgbaIdx];
    assert.equal(li.classList.contains('disabled'), false);
    assert.equal(li.children[1].textContent, 'GPU');
  }
});

runTest('basisu_image: non-square PoT and non-PoT disable PVRTC1 with square-PoT reason & tooltip', () => {
  const { env, api } = loadBasisuImageVm();
  const pvrtcRgba = api.FORMATS.find((f) => f.id === 'cTFPVRTC1_4_RGBA');
  const pvrtcRgb = api.FORMATS.find((f) => f.id === 'cTFPVRTC1_4_RGB');

  for (const [w, h] of [[256, 512], [512, 256], [64, 32], [300, 300], [100, 200], [128, 127]]) {
    setupBasisuImage(api, env, { width: w, height: h, hasAlpha: true, pvrtcGpu: true, otherGpu: false });
    const uRgba = api.formatUsable(pvrtcRgba);
    const uRgb = api.formatUsable(pvrtcRgb);
    assert.equal(uRgba.ok, false, `${w}x${h} RGBA should be disabled`);
    assert.equal(uRgba.why, 'needs square power-of-2 size');
    assert.equal(uRgb.ok, false, `${w}x${h} RGB should be disabled`);
    assert.equal(uRgb.why, 'needs square power-of-2 size');

    // Only PVRTC is on GPU and it's unusable -> defaultFormatIndex falls back to RGBA32
    const defIdx = api.defaultFormatIndex();
    assert.equal(api.FORMATS[defIdx].id, 'cTFRGBA32', `${w}x${h} should fall back to RGBA32`);

    api.buildFormatList();
    const listItems = env.getById('format-list').children;
    const rgbaIdx = api.FORMATS.filter((f) => !f.hdr).findIndex((f) => f.id === 'cTFPVRTC1_4_RGBA');
    const li = listItems[rgbaIdx];
    assert.equal(li.classList.contains('disabled'), true);
    assert.equal(li.children[1].textContent, 'needs square power-of-2 size');
    assert.match(li.children[1].title, /square power-of-2/i);
    assert.match(li.children[1].title, /Apple Metal|WebGL/i);
  }
});

runTest('basisu_image: div4 padding interacts correctly with square-PoT check', () => {
  const { env, api } = loadBasisuImageVm();
  const pvrtcRgba = api.FORMATS.find((f) => f.id === 'cTFPVRTC1_4_RGBA');

  setupBasisuImage(api, env, { width: 254, height: 254, div4: '0' });
  assert.equal(api.formatUsable(pvrtcRgba).ok, false, '254x254 raw is non-PoT');

  setupBasisuImage(api, env, { width: 254, height: 254, div4: '1' });
  assert.deepEqual([...api.mip0Size()], [256, 256]);
  assert.equal(api.formatUsable(pvrtcRgba).ok, true, '254x254 padded to 256x256 is square PoT');

  setupBasisuImage(api, env, { width: 254, height: 510, div4: '1' });
  assert.deepEqual([...api.mip0Size()], [256, 512]);
  assert.equal(api.formatUsable(pvrtcRgba).ok, false, '254x510 padded to 256x512 is non-square PoT');
});

// ===========================================================================
// Part 2: webgl/ktx2_studio/index.html
// ===========================================================================
console.log('\n--- [2/2] webgl/ktx2_studio/index.html PVRTC1 square-PoT, overrides & KTX2/DDS notes ---');

function loadKtx2StudioVm() {
  const html = fs.readFileSync(KTX2_STUDIO_HTML, 'utf8');
  const m = html.match(/<script type="text\/javascript">([\s\S]*?)<\/script>/);
  assert.ok(m, 'Could not find main <script type="text/javascript"> block in webgl/ktx2_studio/index.html');
  const scriptSrc = m[1];

  const env = makeMockEnv();
  // Provide minimal stubs for helpers referenced by transcodeTexture / transcodeDDSTexture
  env.windowObj.alert = () => {};
  env.windowObj.Renderer = function () {};
  const ctx = vm.createContext(env.windowObj);
  vm.runInContext(scriptSrc, ctx, { filename: KTX2_STUDIO_HTML });

  // Enable logging so log() writes divs into #log-panel we can inspect
  vm.runInContext('setLoggingDisabled(false);', ctx);
  return { env, ctx };
}

function setKtx2StudioCaps(ctx, { pvrtcSupported = true, pvrtcDisabled = false } = {}) {
  vm.runInContext(
    `
    astcSupported = false; astcDisabled = false;
    astcHDRSupported = false; astcHDRDisabled = false;
    bc7Supported = false; bc7Disabled = false;
    dxtSupported = false; dxtDisabled = false;
    rgtcSupported = false; rgtcDisabled = false;
    etcSupported = false; etcDisabled = false;
    etc2Supported = false; etc2Disabled = false;
    eacSupported = false; eacDisabled = false;
    bc6hSupported = false; bc6hDisabled = false;
    rgbaHalfSupported = false; rgbaHalfDisabled = false;
    pvrtcSupported = ${!!pvrtcSupported};
    pvrtcDisabled = ${!!pvrtcDisabled};
    g_pendingOverrideResetLabel = null;
    `,
    ctx
  );
}

runTest('ktx2_studio: updateMessageLine / updateNoteLine uses default color (empty string), error=red, status=green', () => {
  const { env, ctx } = loadKtx2StudioVm();
  const errLine = env.getById('error-line');

  vm.runInContext('updateErrorLine("bad thing");', ctx);
  assert.equal(errLine.textContent, 'bad thing');
  assert.equal(errLine.style.color, 'red');

  vm.runInContext('updateStatusLine("working...");', ctx);
  assert.equal(errLine.textContent, 'working...');
  assert.equal(errLine.style.color, 'green');

  vm.runInContext('updateNoteLine("Note: PVRTC is available...");', ctx);
  assert.equal(errLine.textContent, 'Note: PVRTC is available...');
  assert.equal(errLine.style.color, '', 'updateNoteLine must clear inline color to use default text color');

  vm.runInContext('updateErrorLine("");', ctx);
  assert.equal(errLine.textContent, '');
  assert.equal(errLine.style.color, '');
});

runTest('ktx2_studio: needsSquarePoT override exclusion works for KTX2 and DDS', () => {
  const { env, ctx } = loadKtx2StudioVm();
  setKtx2StudioCaps(ctx, { pvrtcSupported: true, pvrtcDisabled: false });

  const pvrtcEntries = vm.runInContext(
    `[VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgb'], VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgba']]`,
    ctx
  );
  for (const e of pvrtcEntries) {
    assert.ok(e, 'PVRTC1 override entry must exist');
    assert.equal(e.needsSquarePoT, true, `${e.value} must have needsSquarePoT === true`);
  }

  for (const kind of ['ktx2', 'dds']) {
    // Square PoT 256x256 -> PVRTC1 usable and selectable
    const sqCtx = vm.runInContext(`buildViewerOverrideCtx('${kind}', false, 256, 256, () => true)`, ctx);
    assert.equal(sqCtx.isSquarePow2, true);
    assert.equal(vm.runInContext(`viewerTargetUsable(VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgba'], buildViewerOverrideCtx('${kind}', false, 256, 256, () => true))`, ctx), true);
    assert.equal(vm.runInContext(`viewerTargetUsable(VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgb'], buildViewerOverrideCtx('${kind}', false, 256, 256, () => true))`, ctx), true);

    env.getById('ktx2_transcode_target_override').value = 'pvrtc1rgba';
    const sqRes = vm.runInContext(`resolveViewerTargetOverride(buildViewerOverrideCtx('${kind}', false, 256, 256, () => true))`, ctx);
    assert.ok(sqRes.entry && sqRes.entry.value === 'pvrtc1rgba', `${kind} 256x256 should honor pvrtc1rgba override`);
    assert.equal(sqRes.resetFromLabel, null);

    vm.runInContext(`refreshKTX2TargetOverrideOptions(buildViewerOverrideCtx('${kind}', false, 256, 256, () => true), 'pvrtc1rgba')`, ctx);
    const sqOpts = env.getById('ktx2_transcode_target_override').options.map((o) => o.value);
    assert.ok(sqOpts.includes('pvrtc1rgb') && sqOpts.includes('pvrtc1rgba'), `${kind} 256x256 options should include PVRTC1`);

    // Non-square PoT 256x512 & non-PoT 300x300 -> PVRTC1 excluded & override resets to Auto
    for (const [w, h] of [[256, 512], [512, 256], [300, 300]]) {
      const badCtx = vm.runInContext(`buildViewerOverrideCtx('${kind}', false, ${w}, ${h}, () => true)`, ctx);
      assert.equal(badCtx.isSquarePow2, false, `${kind} ${w}x${h}`);
      assert.equal(vm.runInContext(`viewerTargetUsable(VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgba'], buildViewerOverrideCtx('${kind}', false, ${w}, ${h}, () => true))`, ctx), false);
      assert.equal(vm.runInContext(`viewerTargetUsable(VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgb'], buildViewerOverrideCtx('${kind}', false, ${w}, ${h}, () => true))`, ctx), false);

      env.getById('ktx2_transcode_target_override').value = 'pvrtc1rgba';
      const badRes = vm.runInContext(`resolveViewerTargetOverride(buildViewerOverrideCtx('${kind}', false, ${w}, ${h}, () => true))`, ctx);
      assert.equal(badRes.entry, null, `${kind} ${w}x${h} must reject pvrtc1rgba override`);
      assert.equal(badRes.resetFromLabel, 'PVRTC1 RGBA');

      // Also verify implicit override-reset path (omitting explicitValue resets sel.value -> 'auto' and sets g_pendingOverrideResetLabel)
      env.getById('ktx2_transcode_target_override').value = 'pvrtc1rgba';
      vm.runInContext(`g_pendingOverrideResetLabel = null; refreshKTX2TargetOverrideOptions(buildViewerOverrideCtx('${kind}', false, ${w}, ${h}, () => true))`, ctx);
      assert.equal(env.getById('ktx2_transcode_target_override').value, 'auto', `${kind} ${w}x${h} implicit refresh must reset override to auto`);
      assert.equal(vm.runInContext(`g_pendingOverrideResetLabel`, ctx), 'PVRTC1 RGBA', `${kind} ${w}x${h} must record reset label`);
      const badOpts = env.getById('ktx2_transcode_target_override').options.map((o) => o.value);
      assert.equal(badOpts.includes('pvrtc1rgb'), false, `${kind} ${w}x${h} dropdown must omit pvrtc1rgb`);
      assert.equal(badOpts.includes('pvrtc1rgba'), false, `${kind} ${w}x${h} dropdown must omit pvrtc1rgba`);
    }
  }

  // Disabled PVRTC excludes even square PoT
  setKtx2StudioCaps(ctx, { pvrtcSupported: true, pvrtcDisabled: true });
  assert.equal(vm.runInContext(`viewerTargetUsable(VIEWER_TARGET_OVERRIDE_BY_VALUE['pvrtc1rgba'], buildViewerOverrideCtx('ktx2', false, 256, 256, () => true))`, ctx), false);
});

// Helper to invoke the REAL transcodeTexture() or transcodeDDSTexture() up through
// dimension check, note emission, override resolution, and format selection.
const SENTINEL = '__STOP_AFTER_SELECT__';
const EXPECTED_NOTE = "Note: PVRTC is available but the texture's dimensions are not square powers of 2.";

function runRealTranscodePath(kind, { width, height, levels = 1, isHdr = false, hasAlpha = true, pvrtcSupported = true, pvrtcDisabled = false, overrideVal = 'auto', isTranscodeFormatSupported = null, expectEarlyReturn = false }) {
  const { env, ctx } = loadKtx2StudioVm();
  setKtx2StudioCaps(ctx, { pvrtcSupported, pvrtcDisabled });

  env.getById('log-panel').innerHTML = '';
  env.getById('mipmap-level-slider').value = '0';
  env.getById('cubemap-face-slider').value = '0';
  env.getById('array-layer-slider').value = '0';
  env.getById('transcode_alpha_to_opaque_formats').checked = false;
  env.getById('ktx2_transcode_target_override').value = overrideVal;

  const captured = { chosenFormat: null };

  // Stub UI helpers called before format selection so transcodeTexture / transcodeDDSTexture execute unmodified.
  ctx.resetDrawSettings = () => {};
  ctx.updateMipmapSliderRange = () => {};
  ctx.updateCubemapFaceRange = () => {};
  ctx.updateArrayLayerRange = () => {};
  ctx.dumpKTX2FileDesc = () => width * height;
  ctx.dumpDDSFileDesc = () => width * height;
  ctx.ddsFormatName = () => 'BC3';

  const makeMockFile = () => ({
    isValid: () => true,
    getWidth: () => width,
    getHeight: () => height,
    getBlockWidth: () => 4,
    getBlockHeight: () => 4,
    getBasisTexFormat: () => 1,
    isUASTC: () => true,
    isASTC_LDR: () => false,
    isXUASTC_LDR: () => false,
    isXUBC7: () => false,
    isBC: () => false,
    isHDR: () => isHdr,
    getLayers: () => 0,
    getLevels: () => levels,
    getFaces: () => 1,
    getHasAlpha: () => hasAlpha,
    isSRGB: () => !isHdr,
    getDeblockingFilterIndex: () => 0,
    getLDRHDRUpconversionNitMultiplier: () => 0.0,
    getImageLevelInfo: () => ({ origWidth: width, origHeight: height, blockWidth: 4, blockHeight: 4 }),
    isTranscodeFormatSupported: (fmt) => (isTranscodeFormatSupported ? isTranscodeFormatSupported(fmt) : true),
    getSourceKind: () => 99, // non-passthrough fallback so PVRTC / RGBA32 paths are exercised
    getDDSFormat: () => 0,
    startTranscoding: () => true,
    getImageTranscodedSizeInBytes: (_lvl, _lyr, _face, fmt) => {
      captured.chosenFormat = fmt;
      throw new Error(SENTINEL);
    },
    close() {},
    delete() {},
  });

  ctx.Module = {
    basis_tex_format: {
      cETC1S: { value: 0 },
      cUASTC4x4: { value: 1 },
      cUASTC_LDR_4x4: { value: 1 },
      cUASTC_HDR_4x4: { value: 2 },
      cASTC_HDR_4x4: { value: 3 },
      cASTC_HDR_6x6: { value: 4 },
      cBC6H: { value: 5 },
      cXUASTC_LDR_4x4: { value: 6 },
      cASTC_LDR_4x4: { value: 7 },
    },
    dds_source_kind: {
      cBC1: { value: 1 },
      cBC3: { value: 2 },
      cBC4: { value: 3 },
      cBC5: { value: 4 },
      cBC7: { value: 5 },
    },
    dds_format: {
      cBC4: { value: 10 },
      cR8: { value: 11 },
      cBC5: { value: 12 },
      cR8G8: { value: 13 },
    },
    KTX2File: function () { return makeMockFile(); },
    DDSFile: function () { return makeMockFile(); },
  };

  try {
    const fnName = kind === 'ktx2' ? 'transcodeTexture' : 'transcodeDDSTexture';
    vm.runInContext(`${fnName}(new ArrayBuffer(64), 'test.${kind}');`, ctx);
    if (!expectEarlyReturn) {
      assert.fail(`${fnName} did not reach getImageTranscodedSizeInBytes`);
    }
  } catch (e) {
    if (!e || e.message !== SENTINEL) throw e;
    if (expectEarlyReturn) {
      assert.fail(`expected early return before getImageTranscodedSizeInBytes`);
    }
  }

  const errLine = env.getById('error-line');
  const logs = env.getById('log-panel').children.map((c) => c.innerHTML);
  const basisFmt = vm.runInContext('BASIS_FORMAT', ctx);
  return {
    chosenFormat: captured.chosenFormat,
    formatDesc: env.getById('format').innerText,
    noteText: errLine.textContent,
    noteColor: errLine.style.color,
    logs,
    BASIS_FORMAT: basisFmt,
  };
}

for (const kind of ['ktx2', 'dds']) {
  runTest(`ktx2_studio (${kind.toUpperCase()}): square PoT selects PVRTC1 and emits no dimension note`, () => {
    const resRgba = runRealTranscodePath(kind, { width: 256, height: 256, hasAlpha: true, pvrtcSupported: true, pvrtcDisabled: false });
    assert.equal(resRgba.chosenFormat, resRgba.BASIS_FORMAT.cTFPVRTC1_4_RGBA);
    assert.equal(resRgba.noteText, '');
    assert.equal(resRgba.logs.includes(EXPECTED_NOTE), false);

    const resRgb = runRealTranscodePath(kind, { width: 128, height: 128, hasAlpha: false, pvrtcSupported: true, pvrtcDisabled: false });
    assert.equal(resRgb.chosenFormat, resRgb.BASIS_FORMAT.cTFPVRTC1_4_RGB);
    assert.equal(resRgb.noteText, '');
    assert.equal(resRgb.logs.includes(EXPECTED_NOTE), false);
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): non-square PoT & non-PoT skip PVRTC1 and emit default-color note + log`, () => {
    for (const [w, h] of [[256, 512], [512, 256], [300, 300]]) {
      const res = runRealTranscodePath(kind, { width: w, height: h, hasAlpha: true, pvrtcSupported: true, pvrtcDisabled: false });
      assert.equal(res.chosenFormat, res.BASIS_FORMAT.cTFRGBA32, `${kind} ${w}x${h} must not choose PVRTC1`);
      assert.equal(res.noteText, EXPECTED_NOTE, `${kind} ${w}x${h} must set #error-line note`);
      assert.equal(res.noteColor, '', `${kind} ${w}x${h} note must use default text color (not red/green)`);
      assert.equal(res.logs.includes(EXPECTED_NOTE), true, `${kind} ${w}x${h} must log the note`);
    }
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): no note when PVRTC is disabled, unsupported, or texture is HDR`, () => {
    const resDis = runRealTranscodePath(kind, { width: 256, height: 512, pvrtcSupported: true, pvrtcDisabled: true });
    assert.equal(resDis.noteText, '');
    assert.equal(resDis.logs.includes(EXPECTED_NOTE), false);

    const resUnsup = runRealTranscodePath(kind, { width: 256, height: 512, pvrtcSupported: false, pvrtcDisabled: false });
    assert.equal(resUnsup.noteText, '');
    assert.equal(resUnsup.logs.includes(EXPECTED_NOTE), false);

    const resHdr = runRealTranscodePath(kind, { width: 256, height: 512, isHdr: true, pvrtcSupported: true, pvrtcDisabled: false });
    assert.equal(resHdr.noteText, '');
    assert.equal(resHdr.logs.includes(EXPECTED_NOTE), false);
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): non-square PoT rejects pvrtc1rgba target override, resets to Auto, and keeps default-color note`, () => {
    const res = runRealTranscodePath(kind, { width: 256, height: 512, hasAlpha: true, pvrtcSupported: true, pvrtcDisabled: false, overrideVal: 'pvrtc1rgba' });
    assert.equal(res.chosenFormat, res.BASIS_FORMAT.cTFRGBA32);
    assert.equal(res.noteText, EXPECTED_NOTE);
    assert.equal(res.noteColor, '');
    assert.ok(res.logs.some((l) => l.includes('reset to Auto')), `${kind} should log override reset to Auto`);
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): invalid zero-dim file returns early without logging PVRTC note`, () => {
    const res = runRealTranscodePath(kind, { width: 0, height: 0, levels: 0, pvrtcSupported: true, pvrtcDisabled: false, expectEarlyReturn: true });
    assert.equal(res.chosenFormat, null);
    assert.equal(res.noteText, `Invalid .${kind} file`);
    assert.equal(res.logs.includes(EXPECTED_NOTE), false, `${kind} invalid file must not log PVRTC note`);
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): square PoT falls back when transcoder reports PVRTC1 unsupported`, () => {
    // Reject only the specific RGB or RGBA target to also guard against an RGB/RGBA swap in the check.
    const resRgba = runRealTranscodePath(kind, { width: 256, height: 256, hasAlpha: true, pvrtcSupported: true, pvrtcDisabled: false, isTranscodeFormatSupported: (fmt) => fmt !== 9 });
    assert.equal(resRgba.chosenFormat, resRgba.BASIS_FORMAT.cTFRGBA32);
    assert.equal(resRgba.noteText, '');

    const resRgb = runRealTranscodePath(kind, { width: 128, height: 128, hasAlpha: false, pvrtcSupported: true, pvrtcDisabled: false, isTranscodeFormatSupported: (fmt) => fmt !== 8 });
    assert.equal(resRgb.chosenFormat, resRgb.BASIS_FORMAT.cTFRGBA32);
    assert.equal(resRgb.noteText, '');
  });

  runTest(`ktx2_studio (${kind.toUpperCase()}): non-PoT still shows PVRTC note even when transcoder returns false for non-PoT PVRTC1`, () => {
    // Real C++ ktx2_transcoder/dds_transcoder::is_transcode_format_supported(PVRTC1) returns false for non-PoT dims;
    // the UI note must still explain why PVRTC wasn't used.
    const noPvrtc = (fmt) => fmt !== 8 && fmt !== 9;
    const res = runRealTranscodePath(kind, { width: 300, height: 300, hasAlpha: true, pvrtcSupported: true, pvrtcDisabled: false, isTranscodeFormatSupported: noPvrtc });
    assert.equal(res.chosenFormat, res.BASIS_FORMAT.cTFRGBA32);
    assert.equal(res.noteText, EXPECTED_NOTE);
    assert.equal(res.logs.includes(EXPECTED_NOTE), true);
  });
}

console.log(`\nALL ${passed} WebGL PVRTC1 UI regression tests PASSED.`);
