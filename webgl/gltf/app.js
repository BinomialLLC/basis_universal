/**
 * Basis Universal v3.0 — glTF 2.0 (KHR_texture_basisu) LDR & HDR Showcase
 * Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0
 *
 * Uses the reusable BasisV3KTX2Loader ES module (./basis_v3_ktx2_loader.js)
 * with modern Three.js WebGL2, GLTFLoader, OrbitControls, and PMREMGenerator.
 */
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { BasisV3KTX2Loader, chooseWasmCandidates } from './basis_v3_ktx2_loader.js';
import { BasisV3ImageLoader } from './basis_v3_image_loader.js';

window.__gltfViewerBooted = true;
const _bootBanner = document.getElementById('banner');
if (_bootBanner) _bootBanner.hidden = true;

const $ = (id) => document.getElementById(id);
const DEFAULT_BG_COLOR = new THREE.Color(0x161a22);
const STAGE_HUD_CONTROLS =
   'Drag: Orbit · Right-Drag/2-Finger: Pan · Wheel/Pinch: Zoom\n' +
   'Keys: Q/E or ↑/↓/PgUp/PgDn: Up/Down · A/D or ←/→: Strafe · W/S: Zoom · Shift/Alt: Fast/Slow · Space/R/Home: Reset';
const STAGE_HUD_CONTROLS_COMPACT =
   'Drag: Orbit · 2-Finger: Pan · Pinch: Zoom';
const MQ_COMPACT_HUD = window.matchMedia('(pointer: coarse), (max-width: 700px)');
const MQ_STACKED_SCROLL = window.matchMedia('(max-width: 1000px)');
const CAM_MOVE_CODES = new Set([
   'KeyW', 'KeyS', 'KeyA', 'KeyD', 'KeyQ', 'KeyE',
   'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight',
   'PageUp', 'PageDown',
]);
const _kbOffset = new THREE.Vector3();
const _kbRight = new THREE.Vector3();
const _kbUp = new THREE.Vector3();
const _kbMove = new THREE.Vector3();

const URL_PARAMS = new URLSearchParams(window.location.search);
function hasUrlFlag(name) {
   if (!URL_PARAMS.has(name)) return false;
   const v = (URL_PARAMS.get(name) || '').trim().toLowerCase();
   return v !== '0' && v !== 'false';
}

const OPT = {
   noThreads: hasUrlFlag('nothreads'),
   noSimd: hasUrlFlag('nosimd'),
   wasm64: hasUrlFlag('wasm64') && !hasUrlFlag('nowasm64'),
   debugModule: hasUrlFlag('debugmodule'),
   sample: (URL_PARAMS.get('sample') || '').trim().toLowerCase(),
   source: (URL_PARAMS.get('source') || '').trim().toLowerCase(),
};

const SAMPLES = {
   boombox: {
      id: 'boombox',
      title: '1. BoomBox (LDR)',
      glb: 'assets/boombox_v3.glb',
      glbJpeg: 'assets/boombox_jpeg.glb',
      origGlbBytes: 10614184,
      hdrEnv: null,
      ktx2Sub: 'XUASTC 8×8 + XUBC7 q100 Normal + XUBC7 ORM · 3.66 MiB glb',
      jpegSub: 'MozJPEG -notrellis YCbCr + RGB Normal/ORM · 2.78 MiB glb',
      note: 'LDR PBR (2048×2048): XUASTC 8×8 albedo + XUBC7 (q100, lrdo=0) normal + XUBC7 (q80) ORM + ETC1S emissive (2.8× smaller than PNG GLB).',
      jpegNote: 'JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:0 albedo (47.9 dB) & emissive + RGB 4:4:4 normal (53.2 dB, 0.30°) & ORM (52.8 dB).',
   },
   avocado: {
      id: 'avocado',
      title: '2. Avocado (LDR)',
      glb: 'assets/avocado_v3.glb',
      glbJpeg: 'assets/avocado_jpeg.glb',
      origGlbBytes: 8110040,
      hdrEnv: null,
      ktx2Sub: 'XUASTC 8×8 + XUBC7 q65 Normal + ETC1S · 1.41 MiB glb',
      jpegSub: 'MozJPEG -notrellis YCbCr + RGB B-2×2 Normal & 4:4:4 ORM · 1.13 MiB glb',
      note: 'LDR Organic PBR (2048×2048): XUASTC 8×8 (arith, q70, lrdo=30) albedo + XUBC7 (q65, lrdo=30, effort=8) normal + ETC1S metallicRoughness (5.5× smaller than PNG GLB).',
      jpegNote: 'JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:0 albedo (45.3 dB) + RGB B-2×2 normal (50.6 dB, 0.37°) & RGB 4:4:4 ORM (57.7 dB).',
   },
   lantern: {
      id: 'lantern',
      title: '3. Lantern (LDR)',
      glb: 'assets/lantern_v3.glb',
      glbJpeg: 'assets/lantern_jpeg.glb',
      origGlbBytes: 9564264,
      hdrEnv: null,
      ktx2Sub: 'XUASTC 8×8 arith + XUBC7 q100 Normal + XUASTC 6×6 ORM · 3.62 MiB glb',
      jpegSub: 'MozJPEG -notrellis YCbCr 4:2:2 + RGB 4:4:4 Normal/ORM · 3.19 MiB glb',
      note: 'LDR PBR (2048×2048): XUASTC 8×8 (arith, q80) albedo + XUBC7 (q100, lrdo=0) normal + XUASTC 6×6 ORM + ETC1S emissive (2.5× smaller than PNG GLB).',
      jpegNote: 'JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:2 albedo (43.2 dB) + YCbCr 4:2:0 emissive + RGB 4:4:4 normal (51.9 dB, 0.30°) & ORM (51.9 dB).',
   },
   barramundifish: {
      id: 'barramundifish',
      title: '4. BarramundiFish (LDR)',
      glb: 'assets/barramundifish_v3.glb',
      glbJpeg: 'assets/barramundifish_jpeg.glb',
      origGlbBytes: 12488144,
      hdrEnv: null,
      ktx2Sub: 'XUASTC 6×6 + XUBC7 q100 Normal · 4.07 MiB glb',
      jpegSub: 'MozJPEG -notrellis YCbCr + RGB 4:4:4 Normal/ORM · 2.88 MiB glb',
      note: 'LDR Organic PBR (2048×2048): XUASTC 6×6 (arith, q80) albedo & ORM + XUBC7 (q100, lrdo=0) normal (2.9× smaller than PNG GLB).',
      jpegNote: 'JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:0 albedo (44.0 dB) + RGB 4:4:4 normal (51.9 dB, 0.29°) & ORM (49.2 dB).',
   },
   corset: {
      id: 'corset',
      title: '5. Corset (LDR)',
      glb: 'assets/corset_v3.glb',
      glbJpeg: 'assets/corset_jpeg.glb',
      origGlbBytes: 13491364,
      hdrEnv: null,
      ktx2Sub: 'XUBC7 q80 + XUBC7 q100 Normal + XUASTC 6×6 ORM · 6.48 MiB glb',
      jpegSub: 'MozJPEG -notrellis YCbCr 4:2:2 + RGB 4:4:4 Normal/ORM · 4.62 MiB glb',
      note: 'LDR Fine-Detail PBR (2048×2048): XUBC7 (q80) albedo + XUBC7 (q100, lrdo=0) normal + XUASTC 6×6 ORM (2.0× smaller than PNG GLB).',
      jpegNote: 'JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:2 albedo (44.1 dB) + RGB 4:4:4 normal (49.1 dB, 0.51°) & ORM (49.8 dB).',
   },
   waterbottle_hdr: {
      id: 'waterbottle_hdr',
      title: '6. WaterBottle + Studio HDR 4×4',
      glb: 'assets/waterbottle_v3.glb',
      glbJpeg: 'assets/waterbottle_jpeg.glb',
      origGlbBytes: 8966700,
      hdrEnv: 'assets/studio_small_09_hdr.ktx2',
      ktx2Sub: 'UASTC HDR 4×4 env + XUASTC 8×8 / XUBC7 PBR · 2.88 MiB glb',
      jpegSub: 'UASTC HDR 4×4 env + MozJPEG -notrellis RGB Normal/ORM · 2.30 MiB glb',
      note: 'HDR IBL: UASTC HDR 4×4 .ktx2 env (BC6H / ASTC HDR 4×4 / RGBA16F) + 2048×2048 XUASTC 8×8 albedo, XUBC7 normal, XUASTC 6×6 ORM & ETC1S emissive (3.0× smaller than PNG GLB).',
      jpegNote: 'HDR IBL (.ktx2) + JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:2 albedo (46.6 dB) + YCbCr 4:2:0 emissive + RGB B-2×2 normal (49.5 dB, 0.51°) & ORM (52.1 dB).',
   },
   toycar_hdr: {
      id: 'toycar_hdr',
      title: '7. ToyCar + Royal Esplanade HDR 6×6i',
      glb: 'assets/toycar_v3.glb',
      glbJpeg: 'assets/toycar_jpeg.glb',
      origGlbBytes: 5422412,
      hdrEnv: 'assets/royal_esplanade_hdr_6x6i.ktx2',
      ktx2Sub: 'UASTC HDR 6×6i env + Clearcoat/Glass/Sheen · 4.82 MiB glb',
      jpegSub: 'UASTC HDR 6×6i env + Lossless/NL WebP + MozJPEG PBR · 4.20 MiB glb',
      note: 'HDR IBL + Clearcoat/Transmission/Sheen: UASTC HDR 6×6i (q100) env + XUBC7 albedo, velvet normal & clearcoat, XUASTC 4×4 car normal/emissive/ORM, XUASTC 6×6 velvet & ETC1S AO.',
      jpegNote: 'HDR IBL (.ktx2) + ImageFile → WASM GPU: Lossless WebP (EXT_texture_webp, ∞ dB) car albedo/normal/emissive/clearcoat, Near-Lossless WebP velvet albedo (41.3 dB) + MozJPEG -notrellis RGB ORM (51.8 dB) & velvet normal/AO.',
   },
   scifihelmet_hdr: {
      id: 'scifihelmet_hdr',
      title: '8. SciFiHelmet + Studio HDR 4×4',
      glb: 'assets/scifihelmet_v3.glb',
      glbJpeg: 'assets/scifihelmet_jpeg.glb',
      origGlbBytes: 30280248,
      hdrEnv: 'assets/studio_small_09_hdr.ktx2',
      ktx2Sub: 'UASTC HDR 4×4 env + XUASTC 8×8 / 10×10 PBR · 6.30 MiB glb',
      jpegSub: 'UASTC HDR 4×4 env + MozJPEG -notrellis 2K PBR · 9.33 MiB glb',
      note: 'HDR IBL + 2048×2048 Sci-Fi PBR (CC0): UASTC HDR 4×4 env + XUASTC 8×8 (q80, lrdo=25) albedo/ORM, XUASTC 8×8 (q90, lrdo=25, effort=9) normal & XUASTC 10×10 (q85) AO (4.6× smaller than PNG glTF).',
      jpegNote: 'HDR IBL (.ktx2) + JPEG → WASM GPU (2048×2048, -notrellis): YCbCr 4:2:2 albedo (44.1 dB), RGB 4:4:4 ORM (45.8 dB) & normal (49.2 dB, 0.49°), grayscale AO (48.0 dB).',
   },
   flighthelmet_hdr: {
      id: 'flighthelmet_hdr',
      title: '9. FlightHelmet + Studio HDR 4×4',
      glb: 'assets/flighthelmet_v3.glb',
      glbJpeg: 'assets/flighthelmet_jpeg.glb',
      origGlbBytes: 48394816,
      hdrEnv: 'assets/studio_small_09_hdr.ktx2',
      ktx2Sub: 'UASTC HDR 4×4 env + 15× XUASTC 8×8 PBR/Glass · 11.51 MiB glb',
      jpegSub: 'UASTC HDR 4×4 env + 14× MozJPEG + Lossless WebP · 19.72 MiB glb',
      note: 'HDR IBL + 15-Map Leather/Metal/Wood/Glass PBR (CC0, KHR_materials_transmission): UASTC HDR 4×4 env + 12× 2K & 3× 1K XUASTC 8×8 (arith, lrdo=25, effort=8) maps (4.0× smaller than PNG glTF).',
      jpegNote: 'HDR IBL (.ktx2) + ImageFile → WASM GPU (15 maps): MozJPEG -notrellis YCbCr/RGB 4:4:4/B-2×2 on 14 opaque maps + Lossless WebP (EXT_texture_webp, ∞ dB) on translucent lenses.',
   },
};

const state = {
   renderer: null,
   scene: null,
   camera: null,
   controls: null,
   pmrem: null,
   lights: null,
   resizeObserver: null,
   ktx2Loader: null,
   imageLoader: null,
   contextLost: false,
   restoringContext: false,
   texSourceMode: 'ktx2',

   currentModel: null,
   modelSphere: null,
   loadedModelKey: null,
   currentSample: SAMPLES.boombox,
   customFileUrl: null,
   customFileName: '',
   customFileBytes: 0,
   customEnvUrl: null,
   customEnvName: '',
   activeEnvUrl: null,
   hdrPmremRT: null,
   hdrEnvInfo: null,

   modelTextures: [],
   modelFileBytes: 0,
   modelLoadGen: 0,
   envLoadGen: 0,
   envCommitGen: 0,
   activeFetchCtrl: null,
   exposureEV: 0,
   showSkybox: true,
   wireframe: false,
   logs: [],
   logOpen: false,
   glErrCounts: new Map(),
   keysDown: new Set(),
   keyMods: { shift: false, alt: false },
   hudMode: '',
};

function updateStageHud() {
   const hud = $('stage-hud');
   if (!hud) return;
   const controls = MQ_COMPACT_HUD.matches ? STAGE_HUD_CONTROLS_COMPACT : STAGE_HUD_CONTROLS;
   hud.textContent = state.hudMode ? (state.hudMode + (MQ_COMPACT_HUD.matches ? '\n' : ' | ') + controls) : controls;
}

function formatBytes(n) {
   if (!Number.isFinite(n) || n < 0) return '-';
   if (n < 1024) return n + ' B';
   if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KiB';
   if (n < 1024 * 1024 * 1024) return (n / (1024 * 1024)).toFixed(2) + ' MiB';
   return (n / (1024 * 1024 * 1024)).toFixed(2) + ' GiB';
}

function formatBpp(bpp) {
   if (!Number.isFinite(bpp) || bpp <= 0) return '-';
   return (bpp < 10 ? bpp.toFixed(2) : bpp.toFixed(1)) + ' bpp';
}

function formatTexels(n) {
   if (!Number.isFinite(n) || n < 0) return '-';
   const r = Math.round(n);
   return r.toLocaleString() + (r === 1 ? ' texel' : ' texels');
}

function formatTextureShape(t) {
   const mips = t.totalLevels || t.levels || 1;
   const mipTxt = mips + (mips === 1 ? ' mip' : ' mips');
   const layers = t.totalLayers || t.layers || 1;
   const faces = t.faces || 1;
   const parts = [mipTxt];
   if (faces === 6) {
      parts.push(layers > 1 ? ('Cubemap Array ' + layers + '×6 faces') : 'Cubemap 6 faces');
   } else if (t.isVideo && layers > 1) {
      parts.push('Video ' + layers + ' frames');
   } else if (layers > 1) {
      parts.push(layers + ' layers');
   }
   return t.width + '×' + t.height + ' (' + parts.join(', ') + ')';
}

function formatExposureLabel(ev) {
   const n = Math.pow(2, Math.abs(ev));
   const t = String(Number(n.toFixed(n < 100 ? 2 : 0)));
   return (ev < 0 ? '1/' + t : t) + 'x (' + (ev > 0 ? '+' : '') + ev + ' EV)';
}

function appendLog(level, msg) {
   const now = new Date();
   const ts = now.toTimeString().slice(0, 8) + '.' + String(now.getMilliseconds()).padStart(3, '0');
   state.logs.push({ ts, level, msg: String(msg) });
   if (state.logs.length > 500) state.logs.shift();
   const panel = $('log-panel');
   if (panel) {
      const div = document.createElement('div');
      div.className = 'log-entry' + (level === 'warn' ? ' warn' : level === 'err' ? ' err' : level === 'ok' ? ' ok' : '');
      div.textContent = '[' + ts + '] ' + msg;
      panel.appendChild(div);
      if (panel.childElementCount > 500) panel.removeChild(panel.firstChild);
      panel.scrollTop = panel.scrollHeight;
   }
   $('log-count').textContent = '(' + state.logs.length + ')';
   if (level === 'err') console.error('[gltf]', msg);
   else if (level === 'warn') console.warn('[gltf]', msg);
}

function setError(msg) {
   $('error-line').textContent = msg || '';
}

function setOverlay(msg) {
   const el = $('overlay');
   el.textContent = msg || '';
   el.hidden = !msg;
}

function syncLoaderOptions() {
   const ldrTarget = $('sel-ldr-target').value;
   const hdrTarget = $('sel-hdr-target').value;
   const hq = $('chk-hq').checked;
   state.ktx2Loader.setOptions({
      forceLdrTarget: ldrTarget,
      forceHdrTarget: hdrTarget,
      cpuDeblock: $('sel-deblock').value,
      etc1sHQChroma: $('chk-etc1s-hq').checked,
      highQuality: hq,
   });
   if (state.imageLoader) {
      state.imageLoader.setOptions({
         forceLdrTarget: ldrTarget,
         forceHdrTarget: hdrTarget,
         highQuality: hq,
      });
   }
}

function drainGlErrors() {
   if (!state.renderer || state.contextLost) return;
   const gl = state.renderer.getContext();
   if (!gl || gl.isContextLost()) return;
   for (let i = 0; i < 64; i++) {
      if (gl.getError() === gl.NO_ERROR) break;
   }
}

function checkGlErrors(label) {
   if (!state.renderer || state.contextLost) return;
   const gl = state.renderer.getContext();
   if (!gl || gl.isContextLost()) return;
   const names = {
      0x0500: 'GL_INVALID_ENUM', 0x0501: 'GL_INVALID_VALUE',
      0x0502: 'GL_INVALID_OPERATION', 0x0505: 'GL_OUT_OF_MEMORY',
      0x0506: 'GL_INVALID_FRAMEBUFFER_OPERATION',
   };
   for (let i = 0; i < 8; i++) {
      const e = gl.getError();
      if (e === gl.NO_ERROR) break;
      const key = 'WebGL2 ' + (names[e] || ('0x' + e.toString(16))) + ' during ' + label;
      const cnt = (state.glErrCounts.get(key) || 0) + 1;
      state.glErrCounts.set(key, cnt);
      if (cnt <= 10) {
         setError(key);
         appendLog('err', key);
      } else if (cnt === 11) {
         appendLog('warn', key + ' (suppressed after 10 occurrences)');
      }
   }
}

function disposeObject(obj) {
   if (!obj) return;
   const seenGeo = new Set();
   const seenMat = new Set();
   const seenTex = new Set();
   const seenSkel = new Set();
   obj.traverse((child) => {
      if (child.geometry && !seenGeo.has(child.geometry)) {
         seenGeo.add(child.geometry);
         child.geometry.dispose();
      }
      if (child.skeleton && typeof child.skeleton.dispose === 'function' && !seenSkel.has(child.skeleton)) {
         seenSkel.add(child.skeleton);
         child.skeleton.dispose();
      }
      if (child.material) {
         const mats = Array.isArray(child.material) ? child.material : [child.material];
         for (const m of mats) {
            if (!m || seenMat.has(m)) continue;
            seenMat.add(m);
            for (const k of Object.keys(m)) {
               const v = m[k];
               if (v && v.isTexture && !seenTex.has(v)) {
                  seenTex.add(v);
                  v.dispose();
               }
            }
            if (m.uniforms && typeof m.uniforms === 'object') {
               for (const u of Object.values(m.uniforms)) {
                  const v = u && u.value;
                  if (v && v.isTexture && !seenTex.has(v)) {
                     seenTex.add(v);
                     v.dispose();
                  }
               }
            }
            m.dispose();
         }
      }
   });
}

function disposeHdrEnv() {
   if (state.hdrPmremRT) { state.hdrPmremRT.dispose(); state.hdrPmremRT = null; }
   state.hdrEnvInfo = null;
   state.activeEnvUrl = null;
   state.scene.environment = null;
   state.scene.background = DEFAULT_BG_COLOR;
   state.scene.backgroundBlurriness = 0.0;
   state.scene.environmentIntensity = 1.0;
   state.scene.backgroundIntensity = 1.0;
}

function applyLightingAndBackground() {
   const hasEnv = !!state.hdrPmremRT;
   const isHdrEnv = hasEnv && !!(state.hdrEnvInfo && state.hdrEnvInfo.isHDR);
   $('hdr-controls').hidden = !hasEnv;
   $('lbl-hdr-target').hidden = !isHdrEnv;
   const skyLbl = $('lbl-skybox');
   if (skyLbl) skyLbl.textContent = isHdrEnv ? 'HDR Skybox' : 'Env Skybox';

   if (state.lights) {
      // Keep direct studio lights strong for LDR-only samples; dial them down gently when real IBL is active
      state.lights.hemi.intensity = hasEnv ? 0.2 : 1.35;
      state.lights.key.intensity = hasEnv ? 0.45 : 2.2;
      state.lights.rim.intensity = hasEnv ? 0.2 : 1.0;
   }

   if (hasEnv) {
      const nitScale = (state.hdrEnvInfo && state.hdrEnvInfo.ldrHdrScale) || 1.0;
      state.scene.environment = state.hdrPmremRT.texture;
      state.scene.environmentIntensity = nitScale;
      state.scene.background = state.showSkybox ? state.hdrPmremRT.texture : DEFAULT_BG_COLOR;
      state.scene.backgroundIntensity = state.showSkybox ? nitScale : 1.0;
      state.scene.backgroundBlurriness = state.showSkybox ? 0.03 : 0.0;
      state.renderer.toneMapping = THREE.ACESFilmicToneMapping;
      state.renderer.toneMappingExposure = Math.pow(2, state.exposureEV);
   } else {
      state.scene.environment = null;
      state.scene.environmentIntensity = 1.0;
      state.scene.background = DEFAULT_BG_COLOR;
      state.scene.backgroundIntensity = 1.0;
      state.scene.backgroundBlurriness = 0.0;
      state.renderer.toneMapping = THREE.ACESFilmicToneMapping;
      state.renderer.toneMappingExposure = 1.0;
   }
}

function captureCameraState() {
   if (!state.camera || !state.controls) return null;
   return {
      position: state.camera.position.clone(),
      target: state.controls.target.clone(),
      zoom: state.camera.zoom,
   };
}

function restoreCameraState(camState) {
   if (!camState || !state.camera || !state.controls) return;
   const prevDamp = state.controls.enableDamping;
   const prevAuto = state.controls.autoRotate;
   state.controls.enableDamping = false;
   state.controls.autoRotate = false;
   // Flush any residual OrbitControls damping/pan/scale deltas before restoring the exact pose
   state.controls.update();
   state.camera.position.copy(camState.position);
   state.controls.target.copy(camState.target);
   if (Number.isFinite(camState.zoom) && camState.zoom > 0) {
      state.camera.zoom = camState.zoom;
      state.camera.updateProjectionMatrix();
   }
   state.controls.update();
   state.controls.enableDamping = prevDamp;
   state.controls.autoRotate = prevAuto;
}

function normalizeAndFrameModel(model, preserveCamera = false) {
   const box = new THREE.Box3().setFromObject(model);
   if (box.isEmpty()) {
      model.position.set(0, 0, 0);
      model.scale.set(1, 1, 1);
      state.modelSphere = new THREE.Sphere(new THREE.Vector3(0, 0, 0), 1.0);
      if (preserveCamera) {
         state.controls.minDistance = 0.6;
         state.controls.maxDistance = 12;
      } else {
         positionCameraToSphere(state.modelSphere);
         state.controls.saveState();
      }
      return;
   }
   const size = new THREE.Vector3();
   const center = new THREE.Vector3();
   box.getSize(size);
   box.getCenter(center);

   const maxDim = Math.max(size.x, size.y, size.z, 1e-4);
   const scale = 1.8 / maxDim;
   model.scale.multiplyScalar(scale);
   model.position.sub(center.multiplyScalar(scale));

   const box2 = new THREE.Box3().setFromObject(model);
   const sphere = new THREE.Sphere();
   box2.getBoundingSphere(sphere);
   state.modelSphere = sphere;
   if (preserveCamera) {
      state.controls.minDistance = Math.max(0.2, sphere.radius * 0.6);
      state.controls.maxDistance = Math.max(12, sphere.radius * 10);
   } else {
      positionCameraToSphere(sphere);
      state.controls.saveState();
   }
}

function positionCameraToSphere(sphere) {
   if (!sphere) return;
   const fovRad = THREE.MathUtils.degToRad(state.camera.fov);
   const dist = Math.max(1.5, (sphere.radius / Math.sin(fovRad * 0.5)) * 1.28);
   state.camera.position.set(dist * 0.55, dist * 0.25, dist * 0.85);
   state.controls.target.copy(sphere.center);
   state.controls.minDistance = Math.max(0.2, sphere.radius * 0.6);
   state.controls.maxDistance = Math.max(12, sphere.radius * 10);
   state.controls.update();
}

function resetCamera() {
   if (!state.controls) return;
   const prevDamp = state.controls.enableDamping;
   state.controls.enableDamping = false;
   state.controls.reset();
   if (state.modelSphere) positionCameraToSphere(state.modelSphere);
   state.controls.enableDamping = prevDamp;
}

function normalizeKeyCode(e) {
   if (e.code) return e.code;
   const k = e.key;
   if (!k) return '';
   if (k === ' ') return 'Space';
   if (k.length === 1) {
      const u = k.toUpperCase();
      if (u >= 'A' && u <= 'Z') return 'Key' + u;
   }
   return k;
}

function clearHeldKeys() {
   state.keysDown.clear();
   state.keyMods.shift = false;
   state.keyMods.alt = false;
}

function isKeyboardNavBlocked(target) {
   const helpDlg = $('help-dialog');
   if (helpDlg && (helpDlg.open || helpDlg.hasAttribute('open'))) return true;
   const licensesDlg = $('licenses-dialog');
   if (licensesDlg && (licensesDlg.open || licensesDlg.hasAttribute('open'))) return true;
   const isEditable = (el) => {
      if (!el || el.nodeType !== 1) return false;
      const tag = el.tagName;
      if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return true;
      if (el.isContentEditable) return true;
      return !!(typeof el.closest === 'function' && el.closest('[contenteditable=""], [contenteditable="true"], [contenteditable="plaintext-only"]'));
   };
   return isEditable(target) || isEditable(document.activeElement);
}

function applyKeyboardCamera(dt) {
   if (dt <= 0 || !state.camera || !state.controls || state.keysDown.size === 0) return;
   if (isKeyboardNavBlocked(null)) {
      clearHeldKeys();
      return;
   }

   const keys = state.keysDown;
   const panRight = (keys.has('KeyD') || keys.has('ArrowRight') ? 1 : 0)
      - (keys.has('KeyA') || keys.has('ArrowLeft') ? 1 : 0);
   const panUp = (keys.has('KeyE') || keys.has('ArrowUp') || keys.has('PageUp') ? 1 : 0)
      - (keys.has('KeyQ') || keys.has('ArrowDown') || keys.has('PageDown') ? 1 : 0);
   const dolly = (keys.has('KeyW') ? 1 : 0) - (keys.has('KeyS') ? 1 : 0);

   if (panRight === 0 && panUp === 0 && dolly === 0) return;

   const speedMul = state.keyMods.shift ? 2.5 : (state.keyMods.alt ? 0.3 : 1.0);
   const camera = state.camera;
   const controls = state.controls;

   _kbOffset.copy(camera.position).sub(controls.target);
   const dist = _kbOffset.length();

   if (panRight !== 0 || panUp !== 0) {
      camera.updateMatrixWorld();
      _kbRight.setFromMatrixColumn(camera.matrixWorld, 0).normalize();
      _kbUp.setFromMatrixColumn(camera.matrixWorld, 1).normalize();

      let rx = panRight;
      let uy = panUp;
      const mag = Math.hypot(rx, uy);
      if (mag > 1) {
         rx /= mag;
         uy /= mag;
      }

      const panDist = Math.max(dist, 0.25) * 0.75 * speedMul * dt;
      _kbMove.set(0, 0, 0)
         .addScaledVector(_kbRight, rx * panDist)
         .addScaledVector(_kbUp, uy * panDist);
      camera.position.add(_kbMove);
      controls.target.add(_kbMove);
   }

   if (dolly !== 0 && dist > 1e-6) {
      const minDist = Number.isFinite(controls.minDistance) && controls.minDistance > 0 ? controls.minDistance : 0.05;
      const maxDist = Number.isFinite(controls.maxDistance) && controls.maxDistance > minDist ? controls.maxDistance : 100;
      const newDist = THREE.MathUtils.clamp(dist * Math.exp(-dolly * 1.1 * speedMul * dt), minDist, maxDist);
      _kbOffset.multiplyScalar(newDist / dist);
      camera.position.copy(controls.target).add(_kbOffset);
   }
}

function applyWireframe(obj, enabled) {
   if (!obj) return;
   obj.traverse((c) => {
      if (c.isMesh && c.material) {
         const mats = Array.isArray(c.material) ? c.material : [c.material];
         for (const m of mats) m.wireframe = enabled;
      }
   });
}

function texMip0Texels(t) {
   const w = t.sourceWidth || t.width || 0;
   const h = t.sourceHeight || t.height || 0;
   const layers = Math.max(1, t.totalLayers || t.layers || 1);
   const faces = Math.max(1, t.faces || 1);
   return w * h * layers * faces;
}

function texUploadedTexels(t) {
   return (typeof t.transcodedTexels === 'number' && t.transcodedTexels > 0)
      ? t.transcodedTexels
      : (t.totalTexels || texMip0Texels(t));
}

function describeModelTexSource(texInfos, builtInUseJpeg) {
   if (!texInfos || !texInfos.length) return state.customFileUrl ? 'No textures' : (builtInUseJpeg ? 'JPEG / WebP → WASM GPU' : 'KTX2');
   const imgTexs = texInfos.filter((t) => t.container === 'image' || t.container === 'hdr_image');
   const nImg = imgTexs.length;
   const nKtx = texInfos.length - nImg;
   if (nImg > 0 && nKtx > 0) return nKtx + ' KTX2 + ' + nImg + ' image';
   if (nImg > 0) {
      if (builtInUseJpeg) {
         const fmts = [];
         if (imgTexs.some((t) => /^JPEG\b/i.test(t.codec || ''))) fmts.push('JPEG');
         if (imgTexs.some((t) => /^WebP\b/i.test(t.codec || ''))) fmts.push('WebP');
         if (imgTexs.some((t) => /^PNG\b/i.test(t.codec || ''))) fmts.push('PNG');
         return (fmts.length ? fmts.join(' / ') : 'ImageFile') + ' → WASM GPU';
      }
      return 'ImageFile → WASM GPU';
   }
   return 'KTX2';
}

function updateModeControls() {
   // CPU deblocking (XUASTC/ASTC LDR) and ETC1S HQ chroma only affect KTX2/Basis LDR textures (not JPEG ImageFile or HDR envs).
   const hasLdrKtxEnv = !!(state.hdrEnvInfo && !state.hdrEnvInfo.isHDR);
   let ktx2LdrActive;
   if (state.customFileUrl) {
      ktx2LdrActive = hasLdrKtxEnv || state.modelTextures.length === 0 ||
         state.modelTextures.some((t) => t.container !== 'image' && t.container !== 'hdr_image' && !t.isHDR);
   } else {
      ktx2LdrActive = hasLdrKtxEnv || state.texSourceMode !== 'jpeg';
   }
   $('sel-deblock').disabled = !ktx2LdrActive;
   $('chk-etc1s-hq').disabled = !ktx2LdrActive;
   const lblDeblock = $('lbl-deblock');
   const lblEtc1s = $('lbl-etc1s-hq');
   if (lblDeblock) lblDeblock.classList.toggle('disabled-ctrl', !ktx2LdrActive);
   if (lblEtc1s) lblEtc1s.classList.toggle('disabled-ctrl', !ktx2LdrActive);
}

function renderTextureListAndTiles() {
   const list = $('tex-list');
   list.textContent = '';
   const all = state.modelTextures.slice();
   const hasEnv = !!state.hdrEnvInfo;
   if (hasEnv) {
      const envRole = state.hdrEnvInfo.isHDR ? 'HDR Environment (IBL)' : 'Environment (LDR IBL)';
      all.unshift(Object.assign({ role: envRole }, state.hdrEnvInfo));
   }

   if (!all.length) {
      const sp = document.createElement('span');
      sp.className = 'hint';
      sp.textContent = '(no transcoded textures in this model)';
      list.appendChild(sp);
   }

   let totalVram = 0;
   let totalMs = 0;
   let totalFileBytes = 0;
   let totalMip0Texels = 0;
   let totalUploadedTexels = 0;
   for (const t of all) {
      totalVram += t.gpuBytes || 0;
      totalMs += t.transcodeMs || 0;
      totalFileBytes += t.fileBytes || 0;
      totalMip0Texels += texMip0Texels(t);
      totalUploadedTexels += texUploadedTexels(t);
   }
   // Consistent bitrate across KTX2, ImageFile, and mixed scenes:
   // file bits divided by total uploaded texels across all mip levels (matching texture_test / ktx2_studio).
   const avgAllMipsBpp = totalUploadedTexels > 0 ? (totalFileBytes * 8) / totalUploadedTexels : 0;
   const avgGpuBpp = totalUploadedTexels > 0 ? (totalVram * 8) / totalUploadedTexels : 0;
   const hasMips = totalUploadedTexels > 0 && totalUploadedTexels !== totalMip0Texels;

   if (all.length) {
      const sumDiv = document.createElement('div');
      sumDiv.className = 'tex-item tex-summary';
      const head = document.createElement('div');
      head.className = 't-head';
      const nm = document.createElement('span');
      nm.textContent = 'Total (' + all.length + ' texture' + (all.length === 1 ? '' : 's') + (hasEnv ? ', incl. env' : '') + ')';
      const bppEl = document.createElement('span');
      bppEl.style.color = 'var(--accent)';
      bppEl.textContent = formatBpp(avgAllMipsBpp) + (hasMips ? ' (all mips)' : '');
      head.append(nm, bppEl);

      const meta = document.createElement('div');
      meta.className = 't-meta';
      const sumTexelsLine = formatTexels(totalUploadedTexels) + (hasMips ? ' (all mips)' : '');
      meta.textContent =
         sumTexelsLine + '\n' +
         formatBytes(totalFileBytes) + ' → ' + formatBytes(totalVram) + ' VRAM (' +
         formatBpp(avgGpuBpp) + ' GPU)';
      sumDiv.append(head, meta);
      list.appendChild(sumDiv);
   }

   for (const t of all) {
      const div = document.createElement('div');
      div.className = 'tex-item';
      const head = document.createElement('div');
      head.className = 't-head';
      const nm = document.createElement('span');
      nm.textContent = t.role || t.displayName || t.codec;
      const tgt = document.createElement('span');
      tgt.style.color = t.compressed ? 'var(--ok)' : 'var(--muted)';
      tgt.textContent = t.targetLabel;
      head.append(nm, tgt);

      const meta = document.createElement('div');
      meta.className = 't-meta';
      const mip0 = texMip0Texels(t);
      const uploaded = texUploadedTexels(t);
      const allMipsBpp = uploaded > 0 ? ((t.fileBytes || 0) * 8) / uploaded : 0;
      const texHasMips = uploaded > 0 && uploaded !== mip0;
      const deblockTag = t.cpuDeblocked
         ? ' · CPU Deblocked'
         : (t.astcPassthroughSkippedDeblock ? ' · Native ASTC (no CPU deblock)'
            : (t.mipFixup === 'NormalizeXYZ' ? ' · NormalizeXYZ' : ''));
      const codecTxt = (t.container === 'image' && t.decoder) ? (t.codec + ' [' + t.decoder + ']') : t.codec;
      const bppLine = formatBpp(allMipsBpp) + (texHasMips ? ' (all mips)' : '') + ' · ' + formatTexels(uploaded);
      meta.textContent =
         codecTxt + ' · ' + formatTextureShape(t) + ' · ' + (t.isHDR ? 'HDR' : (t.isSRGB ? 'sRGB' : 'Linear')) + '\n' +
         bppLine + '\n' +
         formatBytes(t.fileBytes) + ' → ' + formatBytes(t.gpuBytes) + ' VRAM · ' +
         t.transcodeMs.toFixed(2) + ' ms' + deblockTag;
      div.append(head, meta);
      list.appendChild(div);
   }

   const res = $('results');
   res.textContent = '';
   const s = state.currentSample;
   const fileSz = state.customFileUrl ? state.customFileBytes : state.modelFileBytes;
   const ratioTxt = (!state.customFileUrl && s && s.origGlbBytes && fileSz > 0)
      ? ((s.origGlbBytes / fileSz).toFixed(1) + '× smaller than PNG GLB')
      : (state.modelTextures.length + ' model texture' + (state.modelTextures.length === 1 ? '' : 's'));
   const builtInUseJpeg = !state.customFileUrl && state.texSourceMode === 'jpeg' && !!(s && s.glbJpeg);
   const srcLabel = describeModelTexSource(state.modelTextures, builtInUseJpeg);
   const envKind = hasEnv ? (state.hdrEnvInfo.isHDR ? 'HDR IBL + PBR' : 'LDR IBL + PBR') : 'LDR PBR';

   const ri = state.ktx2Loader && state.ktx2Loader.runtimeInfo;
   const defaultThreads = (ri && ri.threaded && ri.workers > 0) ? (ri.workers + 1) : 1;
   let threadsUsed = 0;
   for (const t of all) {
      const th = (typeof t.threadsUsed === 'number' && t.threadsUsed > 0) ? t.threadsUsed : defaultThreads;
      if (th > threadsUsed) threadsUsed = th;
   }
   if (threadsUsed <= 0) threadsUsed = defaultThreads;
   const threadLabel = threadsUsed + (threadsUsed === 1 ? ' thread' : ' threads');

   const tiles = [
      { k: 'Active Sample', v: state.customFileUrl ? state.customFileName : s.title, s: srcLabel + ' · ' + envKind, cls: '' },
      { k: 'GLB File Size', v: formatBytes(fileSz), s: ratioTxt, cls: 'ok' },
      {
         k: hasEnv ? 'Textures + Env (File → VRAM)' : 'Textures (File → VRAM)',
         v: formatBytes(totalFileBytes) + ' → ' + formatBytes(totalVram),
         s: formatBpp(avgAllMipsBpp) + (hasMips ? ' (all mips)' : '') + ' · ' + formatTexels(totalUploadedTexels),
         cls: 'ok',
      },
      { k: 'Total Transcode', v: totalMs.toFixed(2) + ' ms' + (all.length ? (' (' + threadLabel + ')') : ''), s: all.length + ' texture' + (all.length === 1 ? '' : 's') + ' (WASM v3.0)', cls: '' },
   ];
   for (const m of tiles) {
      const d = document.createElement('div');
      d.className = 'metric' + (m.cls ? ' ' + m.cls : '');
      const k = document.createElement('div'); k.className = 'k'; k.textContent = m.k;
      const v = document.createElement('div'); v.className = 'v'; v.textContent = m.v; v.title = m.v;
      const sub = document.createElement('div'); sub.className = 's'; sub.textContent = m.s; sub.title = m.s;
      d.append(k, v, sub);
      res.appendChild(d);
   }

   state.hudMode = hasEnv
      ? (srcLabel + ' · ' + (state.hdrEnvInfo.isHDR ? 'HDR IBL (' : 'LDR IBL (') + state.hdrEnvInfo.codec + ' → ' + state.hdrEnvInfo.targetLabel + ')')
      : (srcLabel + ' · LDR PBR');
   updateStageHud();
}

function collectModelTextureInfos(model) {
   const roleByKey = new Map();
   const seenKeys = new Set();
   const ordered = [];
   const slotOrder = [
      ['map', 'Base Color (Albedo)'],
      ['roughnessMap', 'Metallic / Roughness'],
      ['metalnessMap', 'Metallic / Roughness'],
      ['normalMap', 'Normal Map'],
      ['emissiveMap', 'Emissive Map'],
      ['aoMap', 'Ambient Occlusion'],
      ['clearcoatMap', 'Clearcoat'],
      ['clearcoatRoughnessMap', 'Clearcoat Roughness'],
      ['clearcoatNormalMap', 'Clearcoat Normal'],
      ['sheenColorMap', 'Sheen Color'],
      ['sheenRoughnessMap', 'Sheen Roughness'],
      ['transmissionMap', 'Transmission'],
   ];
   // Deduplicate by tex.source so GLTFLoader cloned textures (multi-sampler / KHR_texture_transform) aren't double-counted.
   const keyOf = (tex) => tex.source || tex;
   model.traverse((c) => {
      if (!c.material) return;
      const mats = Array.isArray(c.material) ? c.material : [c.material];
      for (const m of mats) {
         for (const [prop, label] of slotOrder) {
            const tex = m[prop];
            if (!tex || !tex.isTexture) continue;
            const key = keyOf(tex);
            if (!roleByKey.has(key)) roleByKey.set(key, label);
            if (!seenKeys.has(key)) {
               seenKeys.add(key);
               if (tex.userData && tex.userData.basisInfo) {
                  tex.userData.basisInfo.role = roleByKey.get(key);
                  ordered.push(tex.userData.basisInfo);
               }
            }
         }
         for (const k of Object.keys(m)) {
            const tex = m[k];
            if (tex && tex.isTexture) {
               const key = keyOf(tex);
               if (!seenKeys.has(key)) {
                  seenKeys.add(key);
                  if (tex.userData && tex.userData.basisInfo) {
                     tex.userData.basisInfo.role = k;
                     ordered.push(tex.userData.basisInfo);
                  }
               }
            }
         }
      }
   });
   return ordered;
}

async function loadHdrEnvironment(url, displayName = '') {
   let tex;
   if (displayName) {
      const resp = await fetch(url);
      if (!resp.ok) throw new Error('HTTP ' + resp.status + ' loading ' + displayName);
      const buf = await resp.arrayBuffer();
      tex = await state.ktx2Loader.parseAsync(buf, displayName);
   } else {
      tex = await state.ktx2Loader.loadAsync(url);
   }
   const info = tex.userData.basisInfo;
   try {
      const rt = state.ktx2Loader.createPMREM(state.renderer, state.pmrem, tex);
      return { rt, info };
   } finally {
      // Source equirectangular texture is no longer needed once PMREM is baked
      tex.dispose();
   }
}

async function loadActiveScene(stagedCustom = null, { preserveCamera = false } = {}) {
   if (state.contextLost) {
      setError('Cannot load scene while WebGL2 context is lost.');
      return false;
   }
   const myGen = ++state.modelLoadGen;
   if (state.activeFetchCtrl) {
      try { state.activeFetchCtrl.abort(); } catch (_) {}
   }
   const fetchCtrl = new AbortController();
   state.activeFetchCtrl = fetchCtrl;

   setError('');
   state.glErrCounts.clear();
   setOverlay('Loading & transcoding with Basis Universal v3.0…');
   syncLoaderOptions();

   let pendingScene = null;
   let pendingEnvRT = null;

   try {
      await state.ktx2Loader.init();
      if (myGen !== state.modelLoadGen) return false;

      const s = state.currentSample;
      const useJpeg = !stagedCustom && !state.customFileUrl && state.texSourceMode === 'jpeg' && !!s.glbJpeg;
      const glbUrl = stagedCustom ? stagedCustom.url : (state.customFileUrl || (useJpeg ? s.glbJpeg : s.glb));
      const glbDisplayName = stagedCustom ? stagedCustom.name : (state.customFileName || glbUrl);

      const resp = await fetch(glbUrl, { signal: fetchCtrl.signal });
      if (!resp.ok) throw new Error('HTTP ' + resp.status + ' loading ' + glbDisplayName);
      const glbBuf = await resp.arrayBuffer();
      if (myGen !== state.modelLoadGen) return false;

      let gltf;
      let parseTexErrors = 0;
      // Use a fresh per-load LoadingManager & GLTFLoader so overlapping/superseded GLB loads
      // and concurrent standalone HDR env loads can never cross-contaminate parseTexErrors.
      const parseManager = new THREE.LoadingManager();
      parseManager.onError = (url) => {
         parseTexErrors++;
         if (myGen === state.modelLoadGen) {
            appendLog('err', 'Failed to load glTF resource: ' + url);
         }
      };
      const gltfLoader = new GLTFLoader(parseManager);
      gltfLoader.setKTX2Loader({
         load: (url, onLoad, onProgress, onError) => state.ktx2Loader.load(url, onLoad, onProgress, onError, parseManager),
      });
      state.imageLoader.registerWithGLTF(gltfLoader);
      try {
         gltf = await new Promise((resolve, reject) => {
            gltfLoader.parse(glbBuf, '', resolve, reject);
         });
      } catch (parseErr) {
         const detail = parseErr && parseErr.message ? parseErr.message : String(parseErr);
         throw new Error(glbDisplayName + ' is not a valid glTF/GLB file (' + detail + ')');
      }
      pendingScene = gltf.scene;
      if (myGen !== state.modelLoadGen) {
         disposeObject(pendingScene);
         pendingScene = null;
         return false;
      }

      const envCommitSnapshot = state.envCommitGen;
      const isCustomModel = !!(stagedCustom || state.customFileUrl);
      const envUrlToLoad = state.customEnvUrl || (isCustomModel ? state.activeEnvUrl : s.hdrEnv);
      const envDisplayName = state.customEnvUrl ? state.customEnvName : '';
      let envPack = null;
      if (envUrlToLoad) {
         try {
            envPack = await loadHdrEnvironment(envUrlToLoad, envDisplayName);
            pendingEnvRT = envPack.rt;
         } catch (envErr) {
            if (myGen !== state.modelLoadGen) {
               disposeObject(pendingScene);
               pendingScene = null;
               return false;
            }
            if (envCommitSnapshot !== state.envCommitGen) {
               // Superseded by a newly committed custom env (whose commit may have revoked envUrlToLoad)
               envPack = null;
            } else {
               throw envErr;
            }
         }
         if (envPack && (myGen !== state.modelLoadGen || envCommitSnapshot !== state.envCommitGen)) {
            pendingEnvRT.dispose();
            pendingEnvRT = null;
            if (myGen !== state.modelLoadGen) {
               disposeObject(pendingScene);
               pendingScene = null;
               return false;
            }
            // A newer custom env succeeded and committed while we were loading the model — keep that newer env
            envPack = null;
         }
      }

      // Commit staged custom model URL only after parse & env load succeed
      if (stagedCustom) {
         if (state.customFileUrl) URL.revokeObjectURL(state.customFileUrl);
         state.customFileUrl = stagedCustom.url;
         state.customFileName = stagedCustom.name;
         state.customFileBytes = stagedCustom.bytes;
         for (const b of $('sample-btns').querySelectorAll('.sample-btn')) b.classList.remove('active');
      }

      // Swap scene cleanly
      if (state.currentModel) {
         state.scene.remove(state.currentModel);
         disposeObject(state.currentModel);
         state.currentModel = null;
      }
      if (envPack) {
         disposeHdrEnv();
         state.hdrPmremRT = envPack.rt;
         state.hdrEnvInfo = envPack.info;
         state.activeEnvUrl = envUrlToLoad;
         pendingEnvRT = null;
      } else if (!state.customEnvUrl && !envUrlToLoad) {
         disposeHdrEnv();
      }
      if (state.restoringContext) {
         drainGlErrors();
         state.glErrCounts.clear();
         state.restoringContext = false;
      }

      // Clamp minFilter on single-mip KTX2 textures (GLTFLoader defaults omitted samplers to mipmap filtering)
      pendingScene.traverse((c) => {
         if (!c.material) return;
         const mats = Array.isArray(c.material) ? c.material : [c.material];
         for (const m of mats) {
            for (const k of Object.keys(m)) {
               const t = m[k];
               if (t && t.isCompressedTexture && t.mipmaps && t.mipmaps.length === 1) {
                  if (t.minFilter === THREE.NearestMipmapNearestFilter || t.minFilter === THREE.NearestMipmapLinearFilter) {
                     t.minFilter = THREE.NearestFilter;
                  } else if (t.minFilter !== THREE.NearestFilter) {
                     t.minFilter = THREE.LinearFilter;
                  }
               }
            }
         }
      });

      const desiredModelKey = state.customFileUrl ? ('custom:' + state.customFileUrl) : ('sample:' + s.id);
      const shouldPreserveCamera = !!(preserveCamera && !stagedCustom && state.modelSphere && state.loadedModelKey === desiredModelKey);
      const savedCamera = shouldPreserveCamera ? captureCameraState() : null;

      state.currentModel = pendingScene;
      pendingScene = null;
      const modelTexInfos = collectModelTextureInfos(state.currentModel);
      applyWireframe(state.currentModel, state.wireframe);
      state.scene.add(state.currentModel);
      normalizeAndFrameModel(state.currentModel, shouldPreserveCamera);
      if (savedCamera) restoreCameraState(savedCamera);
      state.loadedModelKey = desiredModelKey;
      applyLightingAndBackground();

      state.modelTextures = modelTexInfos;
      state.modelFileBytes = glbBuf.byteLength;
      const baseNote = state.customFileUrl
         ? ('Custom GLB: ' + state.customFileName + ' (' + formatBytes(glbBuf.byteLength) + ')')
         : (useJpeg && s.jpegNote ? s.jpegNote : s.note);
      $('sample-note').textContent = parseTexErrors > 0
         ? (baseNote + ' (' + parseTexErrors + ' texture' + (parseTexErrors === 1 ? '' : 's') + ' failed to load — see Log)')
         : baseNote;
      $('sample-note').className = parseTexErrors > 0 ? 'status-pill warn' : 'status-pill ok';

      renderTextureListAndTiles();
      updateModeControls();
      setOverlay('');
      const srcTag = describeModelTexSource(modelTexInfos, useJpeg);
      const envTag = state.hdrEnvInfo ? (state.hdrEnvInfo.isHDR ? ' + HDR IBL' : ' + LDR IBL') : '';
      if (parseTexErrors > 0) {
         appendLog('warn', 'Loaded ' + (state.customFileUrl ? state.customFileName : s.title) +
            ' with ' + parseTexErrors + ' failed texture' + (parseTexErrors === 1 ? '' : 's') +
            ' (' + modelTexInfos.length + ' model ' + srcTag + ' textures' + envTag + ')');
      } else {
         appendLog('ok', 'Loaded ' + (state.customFileUrl ? state.customFileName : s.title) +
            ' (' + modelTexInfos.length + ' model ' + srcTag + ' textures' + envTag + ')');
      }
      return true;
   } catch (e) {
      if (pendingEnvRT) { pendingEnvRT.dispose(); pendingEnvRT = null; }
      if (pendingScene) { disposeObject(pendingScene); pendingScene = null; }
      if (e && e.name === 'AbortError') return false;
      if (myGen !== state.modelLoadGen) return false;
      state.restoringContext = false;
      setOverlay('');
      const msg = e.message || String(e);
      setError(msg);
      appendLog('err', msg);
      return false;
   }
}

async function handleUserFile(file) {
   if (!file) return;
   if (state.contextLost) {
      setError('Cannot load files while WebGL2 context is lost.');
      return;
   }
   const lower = file.name.toLowerCase();
   if (lower.endsWith('.ktx2') || lower.endsWith('.basis')) {
      const myEnvGen = ++state.envLoadGen;
      const modelGenAtStart = state.modelLoadGen;
      setOverlay('Transcoding custom environment map…');
      setError('');
      syncLoaderOptions();
      const url = URL.createObjectURL(file);
      try {
         const envPack = await loadHdrEnvironment(url, file.name);
         if (myEnvGen !== state.envLoadGen) {
            envPack.rt.dispose();
            URL.revokeObjectURL(url);
            return;
         }
         if (state.customEnvUrl) URL.revokeObjectURL(state.customEnvUrl);
         state.customEnvUrl = url;
         state.customEnvName = file.name;
         state.envCommitGen++;
         disposeHdrEnv();
         state.hdrPmremRT = envPack.rt;
         state.hdrEnvInfo = envPack.info;
         state.activeEnvUrl = url;
         applyLightingAndBackground();
         renderTextureListAndTiles();
         updateModeControls();
         appendLog('ok', 'Loaded custom environment: ' + file.name + ' (' + envPack.info.codec + ' → ' + envPack.info.targetLabel + ')');
      } catch (e) {
         URL.revokeObjectURL(url);
         if (myEnvGen === state.envLoadGen) {
            setError(e.message || String(e));
            appendLog('err', e.message || String(e));
         }
      } finally {
         if (myEnvGen === state.envLoadGen && modelGenAtStart === state.modelLoadGen) setOverlay('');
      }
      return;
   }

   if (!lower.endsWith('.glb') && !lower.endsWith('.gltf')) {
      const msg = 'Unsupported file "' + file.name + '" (drop a .glb / embedded .gltf model, or a .ktx2 / .basis environment map).';
      setError(msg);
      appendLog('warn', msg);
      return;
   }

   const candidateUrl = URL.createObjectURL(file);
   const ok = await loadActiveScene({ url: candidateUrl, name: file.name, bytes: file.size });
   if (!ok) URL.revokeObjectURL(candidateUrl);
}

function updateRuntimeBadges() {
   const ri = state.ktx2Loader.runtimeInfo;
   const c = state.ktx2Loader.caps;
   if (ri) {
      $('build-info').textContent = ri.buildInfo;
      const rb = $('badge-runtime');
      if (rb) {
         const parts = [];
         if (ri.debugModule) parts.push('DEBUG');
         parts.push(ri.wasm64 ? 'WASM64' : 'WASM32');
         if (ri.threaded) parts.push('Threads (' + (ri.workers + 1) + ')');
         parts.push(ri.simd ? 'SIMD' : 'Scalar');
         rb.textContent = parts.join(' · ');
         rb.className = 'badge' + (ri.threaded ? ' ok' : '');
         rb.title = ri.file + ' — ' + ri.buildInfo;
      }
   }
   if (c) {
      const exts = [];
      if (c.astcLdr) exts.push(c.astcHdr ? 'ASTC(L+H)' : 'ASTC');
      if (c.bc7) exts.push('BC7/BC6H');
      if (c.s3tc && c.s3tcSrgb) exts.push('BC1/3');
      if (c.etc2) exts.push('ETC2');
      if (c.pvrtc) exts.push('PVRTC');
      $('badge-gpu').textContent = 'WebGL2: ' + (exts.length ? exts.join(', ') : 'Uncompressed');

      const selLdr = $('sel-ldr-target');
      selLdr.querySelector('option[value="bc7"]').disabled = !c.bc7;
      selLdr.querySelector('option[value="astc4x4"]').disabled = !c.astcLdr;
      selLdr.querySelector('option[value="etc2"]').disabled = !c.etc2;
      selLdr.querySelector('option[value="bc1_3"]').disabled = !(c.s3tc && c.s3tcSrgb);
      if (selLdr.selectedOptions[0] && selLdr.selectedOptions[0].disabled) selLdr.value = 'auto';
      const selHdr = $('sel-hdr-target');
      selHdr.querySelector('option[value="bc6h"]').disabled = !c.bc6h;
      selHdr.querySelector('option[value="astc_hdr"]').disabled = !c.astcHdr;
      if (selHdr.selectedOptions[0] && selHdr.selectedOptions[0].disabled) selHdr.value = 'auto';
   }
}

function setupScene() {
   const canvas = $('canvas');
   const gl = canvas.getContext('webgl2', { antialias: (window.devicePixelRatio || 1) < 2, powerPreference: 'high-performance' });
   if (!gl) {
      const msg = 'WebGL2 is required for this viewer.';
      $('banner').textContent = msg;
      $('banner').className = 'banner error';
      $('banner').hidden = false;
      throw new Error(msg);
   }

   const renderer = new THREE.WebGLRenderer({ canvas, context: gl, antialias: (window.devicePixelRatio || 1) < 2 });
   renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
   renderer.outputColorSpace = THREE.SRGBColorSpace;
   renderer.toneMapping = THREE.ACESFilmicToneMapping;
   renderer.toneMappingExposure = 1.0;

   const scene = new THREE.Scene();
   scene.background = DEFAULT_BG_COLOR;

   // Balanced studio key + fill + rim lighting for LDR samples (dialed down when HDR IBL is active)
   const hemi = new THREE.HemisphereLight(0xdce8ff, 0x303642, 1.35);
   scene.add(hemi);
   const key = new THREE.DirectionalLight(0xffffff, 2.2);
   key.position.set(3.0, 4.0, 3.5);
   scene.add(key);
   const rim = new THREE.DirectionalLight(0x9ec4ff, 1.0);
   rim.position.set(-3.5, 2.0, -3.0);
   scene.add(rim);

   const camera = new THREE.PerspectiveCamera(42, 1, 0.05, 100);
   camera.position.set(1.6, 0.8, 2.2);

   const controls = new OrbitControls(camera, canvas);
   controls.enableDamping = true;
   controls.dampingFactor = 0.08;
   controls.screenSpacePanning = true;
   controls.autoRotate = true;
   controls.autoRotateSpeed = 1.5;

   const pmrem = new THREE.PMREMGenerator(renderer);
   pmrem.compileEquirectangularShader();
   pmrem.compileCubemapShader();

   const ktx2Loader = new BasisV3KTX2Loader()
      .setTranscoderPath('../transcoder/build/')
      .setOptions({
         noThreads: OPT.noThreads,
         noSimd: OPT.noSimd,
         wasm64: OPT.wasm64,
         debugModule: OPT.debugModule,
      })
      .detectSupport(renderer);
   ktx2Loader.onLog = (lvl, msg) => {
      appendLog(lvl, msg);
      if (lvl === 'err') setError(msg);
   };

   const imageLoader = new BasisV3ImageLoader().shareFrom(ktx2Loader);
   imageLoader.onLog = (lvl, msg) => {
      appendLog(lvl, msg);
      if (lvl === 'err') setError(msg);
   };

   state.renderer = renderer;
   state.scene = scene;
   state.camera = camera;
   state.controls = controls;
   state.pmrem = pmrem;
   state.lights = { hemi, key, rim };
   state.ktx2Loader = ktx2Loader;
   state.imageLoader = imageLoader;

   canvas.addEventListener('pointerdown', () => {
      if (document.activeElement && document.activeElement !== document.body && typeof document.activeElement.blur === 'function') {
         document.activeElement.blur();
      }
   });
   canvas.addEventListener('webglcontextlost', (e) => {
      e.preventDefault();
      state.contextLost = true;
      clearHeldKeys();
      $('banner').textContent = 'WebGL2 context lost — waiting for GPU recovery…';
      $('banner').className = 'banner warn';
      $('banner').hidden = false;
      appendLog('warn', 'WebGL2 context lost');
   });
   canvas.addEventListener('webglcontextrestored', () => {
      state.contextLost = false;
      state.restoringContext = true;
      $('banner').hidden = true;
      appendLog('ok', 'WebGL2 context restored — reinitializing PMREM and scene');
      // Detach and dispose stale lost-context GPU objects immediately before animate() can render them.
      if (state.currentModel) {
         try { state.scene.remove(state.currentModel); disposeObject(state.currentModel); } catch (_) {}
         state.currentModel = null;
      }
      const prevActiveEnvUrl = state.activeEnvUrl;
      try { disposeHdrEnv(); } catch (_) {}
      state.activeEnvUrl = prevActiveEnvUrl;
      if (state.pmrem) { try { state.pmrem.dispose(); } catch (_) {} }
      drainGlErrors();
      state.glErrCounts.clear();
      setError('');
      state.pmrem = new THREE.PMREMGenerator(renderer);
      state.pmrem.compileEquirectangularShader();
      state.pmrem.compileCubemapShader();
      state.ktx2Loader.detectSupport(renderer);
      drainGlErrors();
      updateRuntimeBadges();
      loadActiveScene(null, { preserveCamera: true });
   });

   let lastCanvasW = 0, lastCanvasH = 0, lastDpr = 0;
   const resize = () => {
      const v = $('viewer');
      const w = Math.max(1, v.clientWidth);
      const h = Math.max(1, v.clientHeight);
      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      if (w === lastCanvasW && h === lastCanvasH && dpr === lastDpr) return;
      lastCanvasW = w;
      lastCanvasH = h;
      lastDpr = dpr;
      renderer.setPixelRatio(dpr);
      camera.aspect = w / h;
      camera.updateProjectionMatrix();
      renderer.setSize(w, h, false);
      if (!document.hidden && !state.contextLost && !state.restoringContext) {
         renderer.render(scene, camera);
      }
   };
   resize();
   window.addEventListener('resize', resize);
   if (typeof ResizeObserver === 'function') {
      state.resizeObserver = new ResizeObserver(resize);
      state.resizeObserver.observe($('viewer'));
   }

   window.addEventListener('pagehide', (e) => {
      if (e.persisted) return;
      if (state.customFileUrl) {
         URL.revokeObjectURL(state.customFileUrl);
         state.customFileUrl = null;
         state.customFileName = '';
         state.customFileBytes = 0;
      }
      if (state.customEnvUrl) { URL.revokeObjectURL(state.customEnvUrl); state.customEnvUrl = null; }
      if (state.resizeObserver) { state.resizeObserver.disconnect(); state.resizeObserver = null; }
      if (state.pmrem) { state.pmrem.dispose(); state.pmrem = null; }
      if (state.imageLoader) { state.imageLoader.dispose(); state.imageLoader = null; }
      if (state.ktx2Loader) { state.ktx2Loader.dispose(); state.ktx2Loader = null; }
   });

   // Render loop (pauses cleanly when hidden, context lost, or mid-restore before scene rebuild)
   let lastFrameTime = 0;
   const animate = (now) => {
      requestAnimationFrame(animate);
      if (document.hidden || state.contextLost || state.restoringContext) {
         lastFrameTime = 0;
         return;
      }
      const dt = lastFrameTime > 0 ? Math.min(Math.max((now - lastFrameTime) * 0.001, 0), 0.05) : 0;
      lastFrameTime = now;
      applyKeyboardCamera(dt);
      controls.update();
      renderer.render(scene, camera);
      checkGlErrors('render');
   };
   requestAnimationFrame(animate);
}

function updateSampleButtonLabels() {
   const isJpeg = state.texSourceMode === 'jpeg';
   for (const b of $('sample-btns').querySelectorAll('.sample-btn')) {
      const s = SAMPLES[b.dataset.sample];
      const sp = b.querySelector('span');
      if (s && sp) sp.textContent = (isJpeg && s.jpegSub) ? s.jpegSub : s.ktx2Sub;
   }
}

function wireUI() {
   // Compact HUD updates on pointer/viewport changes (keeps touch viewports uncluttered)
   updateStageHud();
   if (typeof MQ_COMPACT_HUD.addEventListener === 'function') {
      MQ_COMPACT_HUD.addEventListener('change', updateStageHud);
   }

   // Mobile/tablet stacked sidebar toggle (open by default so Samples & Inspector are immediately reachable by scrolling)
   const sidebar = $('sidebar');
   const sheetToggle = $('sheet-toggle');
   const updateBtn = () => {
      const open = !sidebar.classList.contains('collapsed');
      sheetToggle.setAttribute('aria-expanded', open ? 'true' : 'false');
      sheetToggle.textContent = open ? 'Hide Samples & Inspector ▾' : 'Samples & Inspector ▸';
   };
   const setSheetCollapsed = (collapsed, { scroll = false } = {}) => {
      sidebar.classList.toggle('collapsed', collapsed);
      updateBtn();
      if (scroll && MQ_STACKED_SCROLL.matches) {
         if (collapsed) {
            window.scrollTo({ top: 0, behavior: 'smooth' });
         } else {
            sidebar.scrollIntoView({ behavior: 'smooth', block: 'start' });
         }
      }
   };
   sidebar.classList.remove('collapsed');
   updateBtn();
   if (typeof MQ_STACKED_SCROLL.addEventListener === 'function') {
      MQ_STACKED_SCROLL.addEventListener('change', (e) => {
         if (!e.matches) {
            sidebar.classList.remove('collapsed');
            updateBtn();
         }
      });
   }
   sheetToggle.addEventListener('click', () => {
      const willCollapse = !sidebar.classList.contains('collapsed');
      setSheetCollapsed(willCollapse, { scroll: true });
   });

   // Sample switcher buttons
   $('sample-btns').addEventListener('click', (e) => {
      const btn = e.target.closest('.sample-btn');
      if (!btn) return;
      const sample = SAMPLES[btn.dataset.sample];
      if (!sample) return;
      state.envLoadGen++;
      state.envCommitGen++;
      if (state.customFileUrl) {
         URL.revokeObjectURL(state.customFileUrl);
         state.customFileUrl = null;
         state.customFileName = '';
         state.customFileBytes = 0;
      }
      if (state.customEnvUrl) { URL.revokeObjectURL(state.customEnvUrl); state.customEnvUrl = null; state.customEnvName = ''; }
      state.currentSample = sample;
      for (const b of $('sample-btns').querySelectorAll('.sample-btn')) b.classList.toggle('active', b === btn);
      state.exposureEV = 0;
      $('rng-exposure').value = '0';
      $('exposure-value').textContent = formatExposureLabel(0);
      if (MQ_STACKED_SCROLL.matches) {
         const v = $('viewer');
         if (v) v.scrollIntoView({ behavior: 'smooth', block: 'center' });
         else window.scrollTo({ top: 0, behavior: 'smooth' });
      }
      loadActiveScene();
   });

   // File picker & drag-and-drop
   $('btn-open').addEventListener('click', () => { const fi = $('file-input'); fi.value = ''; fi.click(); });
   $('file-input').addEventListener('change', (e) => {
      if (e.target.files && e.target.files[0]) handleUserFile(e.target.files[0]);
      e.target.value = '';
   });
   const dropOv = $('drop-overlay');
   let depth = 0;
   const resetDrop = () => { depth = 0; dropOv.hidden = true; };
   window.addEventListener('dragenter', (e) => { if (e.dataTransfer && Array.from(e.dataTransfer.types).includes('Files')) { depth++; dropOv.hidden = false; } });
   window.addEventListener('dragover', (e) => { if (e.dataTransfer && Array.from(e.dataTransfer.types).includes('Files')) { e.preventDefault(); e.dataTransfer.dropEffect = 'copy'; } });
   window.addEventListener('dragleave', () => { depth = Math.max(0, depth - 1); if (depth === 0) dropOv.hidden = true; });
   window.addEventListener('dragend', resetDrop);
   window.addEventListener('blur', resetDrop);
   window.addEventListener('drop', (e) => {
      e.preventDefault();
      resetDrop();
      if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]) handleUserFile(e.dataTransfer.files[0]);
   });

   // Texture source pull-down (KTX2 vs JPEG -> WASM GPU)
   $('sel-tex-source').addEventListener('change', (e) => {
      state.texSourceMode = (e.target.value === 'jpeg') ? 'jpeg' : 'ktx2';
      updateSampleButtonLabels();
      const wasCustom = !!state.customFileUrl;
      const prevCustomName = state.customFileName;
      if (state.customFileUrl) {
         URL.revokeObjectURL(state.customFileUrl);
         state.customFileUrl = null;
         state.customFileName = '';
         state.customFileBytes = 0;
         for (const b of $('sample-btns').querySelectorAll('.sample-btn')) {
            b.classList.toggle('active', b.dataset.sample === state.currentSample.id);
         }
         appendLog('info', 'Switched to built-in sample "' + state.currentSample.title + '" (' + state.texSourceMode.toUpperCase() + ' mode), replacing custom GLB "' + prevCustomName + '".');
      }
      updateModeControls();
      loadActiveScene(null, { preserveCamera: !wasCustom });
   });

   // Transcoder options trigger clean scene re-transcode (preserving camera for easy A/B comparison)
   for (const id of ['sel-ldr-target', 'sel-hdr-target', 'sel-deblock', 'chk-etc1s-hq', 'chk-hq']) {
      $(id).addEventListener('change', (e) => {
         if (e.target && e.target.disabled) return;
         loadActiveScene(null, { preserveCamera: true });
      });
   }
   $('btn-reload').addEventListener('click', () => loadActiveScene(null, { preserveCamera: true }));

   // Scene toolbar controls
   $('chk-autorotate').addEventListener('change', (e) => { state.controls.autoRotate = e.target.checked; });
   $('chk-wireframe').addEventListener('change', (e) => {
      state.wireframe = e.target.checked;
      applyWireframe(state.currentModel, state.wireframe);
   });
   $('chk-skybox').addEventListener('change', (e) => {
      state.showSkybox = e.target.checked;
      applyLightingAndBackground();
   });
   $('rng-exposure').addEventListener('input', (e) => {
      state.exposureEV = parseFloat(e.target.value) || 0;
      $('exposure-value').textContent = formatExposureLabel(state.exposureEV);
      applyLightingAndBackground();
   });
   $('btn-reset-cam').addEventListener('click', resetCamera);

   // Keyboard camera controls (screen-space pan/elevation, dolly, reset)
   window.addEventListener('keydown', (e) => {
      if (e.ctrlKey || e.metaKey) {
         clearHeldKeys();
         return;
      }
      if (isKeyboardNavBlocked(e.target)) return;

      state.keyMods.shift = e.shiftKey;
      state.keyMods.alt = e.altKey;

      const code = normalizeKeyCode(e);
      if (CAM_MOVE_CODES.has(code)) {
         e.preventDefault();
         state.keysDown.add(code);
         return;
      }
      if ((code === 'Space' || code === 'KeyR' || code === 'Home') && !e.altKey) {
         // Let Space activate focused buttons/summaries/links cleanly without hijacking keyboard accessibility.
         if (code === 'Space') {
            const ae = document.activeElement;
            const tag = ae && ae.nodeType === 1 ? ae.tagName : '';
            if (tag === 'BUTTON' || tag === 'SUMMARY' || tag === 'A') return;
         }
         e.preventDefault();
         if (!e.repeat) resetCamera();
      }
   });
   window.addEventListener('keyup', (e) => {
      state.keyMods.shift = e.shiftKey;
      state.keyMods.alt = e.altKey;
      const code = normalizeKeyCode(e);
      if (code) state.keysDown.delete(code);
   });
   window.addEventListener('blur', clearHeldKeys);
   document.addEventListener('visibilitychange', () => {
      if (document.hidden) clearHeldKeys();
   });

   // Log pane
   const setLog = (open) => {
      state.logOpen = open;
      $('log-wrap').hidden = !open;
      $('btn-toggle-log').classList.toggle('active', open);
   };
   $('btn-toggle-log').addEventListener('click', () => setLog(!state.logOpen));
   $('btn-log-hide').addEventListener('click', () => setLog(false));
   $('btn-log-clear').addEventListener('click', () => {
      state.logs = [];
      $('log-panel').textContent = '';
      $('log-count').textContent = '(0)';
   });

   // Help dialog
   const dlg = $('help-dialog');
   $('btn-help').addEventListener('click', async () => {
      clearHeldKeys();
      if (typeof dlg.showModal === 'function') { if (!dlg.open) dlg.showModal(); } else dlg.setAttribute('open', '');
      const helpHost = $('help-url-options');
      const ri = state.ktx2Loader && state.ktx2Loader.runtimeInfo;
      if (typeof window.fillUrlOptionsHelp === 'function' && ri && ri.features) {
         await window.fillUrlOptionsHelp(helpHost, {
            options: ['wasm64', 'nothreads', 'nosimd', 'debugmodule'],
            combos: [['wasm64', 'nosimd'], ['nothreads', 'nosimd']],
            pick: async (names) => {
               const set = new Set(names);
               const cands = chooseWasmCandidates(ri.features, { noThreads: set.has('nothreads'), noSimd: set.has('nosimd'), wasm64: set.has('wasm64') });
               return (set.has('debugmodule') ? 'build_debug/' : 'build/') + cands[0].file;
            },
            loaded: (ri.debugModule ? 'build_debug/' : 'build/') + ri.file,
            why: ri.why || 'auto-selected',
         });
      } else if (helpHost && !helpHost.childElementCount) {
         helpHost.textContent = 'WASM module URL flags: ?wasm64, ?nothreads, ?nosimd, ?debugmodule (initializing…).';
      }
   });
   const closeDlg = () => { if (typeof dlg.close === 'function') dlg.close(); else dlg.removeAttribute('open'); };
   dlg.addEventListener('click', (e) => { if (e.target === dlg) closeDlg(); });
   $('btn-help-close').addEventListener('click', closeDlg);

   // Licenses dialog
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
}

async function boot() {
   window.addEventListener('error', (e) => appendLog('err', 'Uncaught: ' + (e.message || e.error)));
   window.addEventListener('unhandledrejection', (e) => appendLog('err', 'Unhandled rejection: ' + (e.reason && e.reason.message ? e.reason.message : String(e.reason))));

   try {
      setupScene();
      wireUI();

      if (OPT.source) {
         if (OPT.source === 'jpeg' || OPT.source === 'ktx2') {
            state.texSourceMode = OPT.source;
         } else {
            appendLog('warn', 'Unknown ?source=' + OPT.source + '; defaulting to ktx2.');
            state.texSourceMode = 'ktx2';
         }
      }
      $('sel-tex-source').value = state.texSourceMode;
      updateSampleButtonLabels();
      updateModeControls();

      if (OPT.sample) {
         if (SAMPLES[OPT.sample]) {
            state.currentSample = SAMPLES[OPT.sample];
            for (const b of $('sample-btns').querySelectorAll('.sample-btn')) {
               b.classList.toggle('active', b.dataset.sample === OPT.sample);
            }
         } else {
            appendLog('warn', 'Unknown ?sample=' + OPT.sample + '; defaulting to boombox.');
         }
      }

      await state.ktx2Loader.init();
      updateRuntimeBadges();
      await loadActiveScene();
   } catch (e) {
      const msg = 'Failed to initialize glTF viewer: ' + (e.message || e);
      $('build-info').textContent = 'Initialization failed';
      const rb = $('badge-runtime');
      if (rb) rb.textContent = 'Init error';
      $('banner').textContent = msg;
      $('banner').className = 'banner error';
      $('banner').hidden = false;
      appendLog('err', msg);
   }
}

boot();
