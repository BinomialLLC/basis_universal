/**
 * Modern WebGL2 Renderer for Basis Universal texture_test.
 * Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0
 *
 * Supports two distinct rendering pipelines:
 *   1. 2D Texture Mode (KTX2 Studio style):
 *      - Single non-mipmapped GL level 0 (block-padded for non-ASTC + UV bounds clamp).
 *      - KTX2 Studio / video_test 2D single-level block-edge deblocking shader (falloff=1.0, K=2.0)
 *        with Point-mode texel-center snapping and explicit textureLod(..., 0.0).
 *   2. 3D Preview Mode (shader_deblocking style):
 *      - Real mipmapped TEXTURE_2D or TEXTURE_CUBE_MAP on 6 procedural meshes:
 *        Cube, Sphere, Torus, Teapot, Floor (Mip Sweep), and Quad.
 *      - Mipmap-aware GPU deblocking shader (dFdx/dFdy LOD recovery, falloff=1.5, taps hoisted
 *        outside non-uniform control flow) when rendering TEXTURE_2D.
 *      - Graceful single-level padded upload (mipmaps disabled) when mip 0 is not divisible by 4
 *        for BC1-7 / ETC formats.
 *
 * Both pipelines support:
 *   - All WebGL2 compressed formats (ASTC LDR/HDR 4x4..12x12, BC1/3/4/5/7/6H, ETC1/ETC2/EAC, PVRTC1)
 *     and uncompressed formats (RGBA8, RGB565, BGR565, RGBA4444, RGBA16F, RGB16F, RGB9_E5).
 *   - High-precision HDR sampling (`precision highp sampler2D;` / `samplerCube`), EV exposure,
 *     tone mapping (Clamp / ACES / Reinhard), Linear->sRGB (for both LDR & HDR), channel views
 *     (RGBA w/ checkerboard or solid backdrop, RGB, R, G, B, A, Normal XY->XYZ).
 */
'use strict';

(function (global) {

// ---------------------------------------------------------------------------
// Shared GLSL ES 3.00 color / channel / tone-mapping helpers
// ---------------------------------------------------------------------------
const GLSL_COLOR_HELPERS = `
vec3 linearToSRGB(vec3 c) {
   c = clamp(c, 0.0, 1.0);
   vec3 lo = c * 12.92;
   // Clamp pow base away from 0.0 so Mali/Adreno GPUs never propagate NaN through mix().
   vec3 hi = 1.055 * pow(max(c, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055;
   return mix(lo, hi, step(vec3(0.0031308), c));
}

vec3 applyToneMap(vec3 c, int tm) {
   c = max(c, vec3(0.0));
   if (tm == 1) {
      // ACES Filmic (Narkowicz approximation)
      return clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
   } else if (tm == 2) {
      // Reinhard
      return c / (vec3(1.0) + c);
   }
   return clamp(c, 0.0, 1.0);
}

vec3 evalBackdrop(vec2 fragCoord, int bgMode, vec3 bgColor) {
   if (bgMode == 0) {
      vec2 tile = floor(fragCoord / 8.0);
      float chk = mod(tile.x + tile.y, 2.0);
      return mix(vec3(0.28), vec3(0.42), chk);
   }
   return bgColor;
}

vec3 finalizeColor(vec4 s, vec2 fragCoord, float exposure, int toneMap, int lin2srgb, int swapRB, int channel, int bgMode, vec3 bgColor) {
   if (swapRB != 0) s = s.bgra;

   vec3 rgb = s.rgb * exposure;
   if (toneMap > 0) {
      rgb = applyToneMap(rgb, toneMap);
   } else {
      rgb = clamp(rgb, 0.0, 1.0);
   }
   if (lin2srgb != 0) {
      rgb = linearToSRGB(rgb);
   }

   float a = clamp(s.a, 0.0, 1.0);
   if (channel == 0) {
      vec3 bg = evalBackdrop(fragCoord, bgMode, bgColor);
      return mix(bg, rgb, a);
   } else if (channel == 1) {
      return rgb;
   } else if (channel == 2) {
      return vec3(rgb.r);
   } else if (channel == 3) {
      return vec3(rgb.g);
   } else if (channel == 4) {
      return vec3(rgb.b);
   } else if (channel == 5) {
      return vec3(a);
   } else {
      // Channel 6: Normal map XY -> XYZ (from raw UNORM [0,1] rg)
      vec2 xy = s.rg * 2.0 - 1.0;
      float z = sqrt(max(0.0, 1.0 - dot(xy, xy)));
      vec3 n = normalize(vec3(xy, z));
      return n * 0.5 + 0.5;
   }
}
`;

// ---------------------------------------------------------------------------
// 1. 2D Single-Slice Shader (exact KTX2 Studio / video_test 2D deblocking)
// ---------------------------------------------------------------------------
const VS_2D = `#version 300 es
layout(location = 0) in vec4 aVert; // xy = NDC, zw = UV [0..1]
uniform vec2 uUvScale;
out vec2 vUV;
void main() {
   gl_Position = vec4(aVert.xy, 0.0, 1.0);
   vUV = aVert.zw * uUvScale;
}
`;

const FS_2D = `#version 300 es
precision highp float;
precision highp sampler2D;

uniform sampler2D uTex;
uniform vec4 uUvBounds;     // minU, minV, maxU, maxV (half-texel clamped inside origW x origH)
uniform vec4 uTexInfo;      // xy = allocated texW, texH; zw = source blockW, blockH
uniform vec4 uDeblock;      // x = enable (0/1), y = visMode (0=normal,1=edges,2=delta*8,3=split), z = pointMode (0/1)
uniform float uSplitX;      // framebuffer-pixel X divider for split compare (visMode == 3)
uniform float uExposure;
uniform int uToneMap;
uniform int uLin2Srgb;
uniform int uSwapRB;
uniform int uChannel;
uniform int uBgMode;
uniform vec3 uBgColor;

in vec2 vUV;
out vec4 fragColor;
` + GLSL_COLOR_HELPERS + `
void main() {
   vec2 uv = clamp(vUV, uUvBounds.xy, uUvBounds.zw);
   vec2 texDim = max(uTexInfo.xy, vec2(1.0));
   vec2 blockSize = max(uTexInfo.zw, vec2(1.0));
   vec2 texelStep = 1.0 / texDim;
   vec2 texelPos = uv * texDim;

   if (uDeblock.z > 0.5) {
      // Point filtering: snap to texel center so magnified pixels have uniform deblock weights.
      texelPos = floor(texelPos) + 0.5;
      uv = clamp(texelPos * texelStep, uUvBounds.xy, uUvBounds.zw);
   }

   vec4 c = textureLod(uTex, uv, 0.0);
   vec4 rawC = c;

   if (uDeblock.x > 0.5) {
      vec2 blockPos = mod(texelPos, blockSize);

      // Exact KTX2 Studio / video_test 2D deblocking parameters: falloff=1.0, K=2.0 weight scale.
      const float falloff = 1.0;
      const float K = 2.0;

      float leftProx   = 1.0 - clamp(blockPos.x / falloff, 0.0, 1.0);
      float rightProx  = 1.0 - clamp((blockSize.x - blockPos.x) / falloff, 0.0, 1.0);
      float topProx    = 1.0 - clamp(blockPos.y / falloff, 0.0, 1.0);
      float bottomProx = 1.0 - clamp((blockSize.y - blockPos.y) / falloff, 0.0, 1.0);

      float horizWeight = min(1.0, K * max(leftProx, rightProx));
      float vertWeight  = min(1.0, K * max(topProx, bottomProx));
      float edgeWeight  = max(horizWeight, vertWeight);

      // Explicit LOD 0 fetches (100% defined under GLSL ES 3.00 regardless of control flow).
      vec4 l1 = textureLod(uTex, clamp(uv - vec2(texelStep.x, 0.0), uUvBounds.xy, uUvBounds.zw), 0.0);
      vec4 r1 = textureLod(uTex, clamp(uv + vec2(texelStep.x, 0.0), uUvBounds.xy, uUvBounds.zw), 0.0);
      vec4 u1 = textureLod(uTex, clamp(uv - vec2(0.0, texelStep.y), uUvBounds.xy, uUvBounds.zw), 0.0);
      vec4 d1 = textureLod(uTex, clamp(uv + vec2(0.0, texelStep.y), uUvBounds.xy, uUvBounds.zw), 0.0);

      if (edgeWeight > 0.0) {
         vec4 filteredH = (l1 + c + r1) * (1.0 / 3.0);
         vec4 filteredV = (u1 + c + d1) * (1.0 / 3.0);

         vec4 horizColor = mix(c, filteredH, horizWeight);
         vec4 vertColor  = mix(c, filteredV, vertWeight);

         float totalW = horizWeight + vertWeight;
         if (totalW > 0.0) {
            c = (horizColor * horizWeight + vertColor * vertWeight) / totalW;
         }
      }

      int vis = int(floor(uDeblock.y + 0.5));
      if (vis == 1) {
         fragColor = vec4(vec3(edgeWeight), 1.0);
         return;
      } else if (vis == 2) {
         vec4 dc = (uSwapRB != 0) ? abs(c.bgra - rawC.bgra) : abs(c - rawC);
         vec3 dv = (uChannel == 5) ? vec3(dc.a)
                 : (uChannel == 2) ? vec3(dc.r)
                 : (uChannel == 3) ? vec3(dc.g)
                 : (uChannel == 4) ? vec3(dc.b)
                 : (uChannel == 6) ? vec3(dc.rg, 0.0)
                 : dc.rgb;
         fragColor = vec4(clamp(dv * 8.0, 0.0, 1.0), 1.0);
         return;
      } else if (vis == 3) {
         // Left side = raw (deblocking OFF), Right side = deblocked (ON); DOM hairline draws divider without obscuring texels.
         if (gl_FragCoord.x < uSplitX) c = rawC;
      }
   }

   vec3 outRGB = finalizeColor(c, gl_FragCoord.xy, uExposure, uToneMap, uLin2Srgb, uSwapRB, uChannel, uBgMode, uBgColor);
   fragColor = vec4(outRGB, 1.0);
}
`;

// ---------------------------------------------------------------------------
// 2. 3D Mipmapped TEXTURE_2D Shader (shader_deblocking mipmap-aware dFdx/dFdy)
// ---------------------------------------------------------------------------
const VS_3D_2D = `#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec3 aDir;

uniform mat4 uMVP;
uniform vec2 uUvRepeat;

out vec2 vUV;
out vec3 vDir;

void main() {
   vUV = aUV * uUvRepeat;
   vDir = aDir;
   gl_Position = uMVP * vec4(aPos, 1.0);
}
`;

const FS_3D_2D = `#version 300 es
precision highp float;
precision highp sampler2D;

uniform sampler2D uTex;
uniform vec2 uUvScale;      // origW/uploadW, origH/uploadH ((1,1) when unpadded)
uniform vec4 uTexSize;      // xy = base mip (mip 0) allocated tex dims, zw = source deblock block size
uniform vec4 uUvBounds;     // minU, minV, maxU, maxV (used when single-level padded; [0,0,1,1] when full mips)
uniform float uMaxLod;      // uploaded mip levels - 1
uniform float uMaxAniso;    // 0.0 = exact shader_deblocking isotropic path; >=1.0 = aniso-aware Jacobian + textureGrad() path
uniform vec4 uDeblock;      // x = enable (0/1), y = visMode (0=normal,1=edges,2=delta*8,3=split), z = clampPaddedUv (0/1), w = repeatUv (0/1)
uniform float uSplitX;      // framebuffer-pixel X divider for split compare (visMode == 3)
uniform float uExposure;
uniform int uToneMap;
uniform int uLin2Srgb;
uniform int uSwapRB;
uniform int uChannel;
uniform int uBgMode;
uniform vec3 uBgColor;

in vec2 vUV;
in vec3 vDir;
out vec4 fragColor;
` + GLSL_COLOR_HELPERS + `
void main() {
   bool clampPad = (uDeblock.z > 0.5);
   bool repeatUv = (uDeblock.w > 0.5);
   // Compute continuous screen-space derivatives BEFORE any fract() or clamp() so tile seams never glitch.
   vec2 dUVdx = dFdx(vUV) * uUvScale;
   vec2 dUVdy = dFdy(vUV) * uUvScale;
   vec2 tileUv = repeatUv ? fract(vUV) : vUV;
   vec2 uv = clampPad ? clamp(tileUv * uUvScale, uUvBounds.xy, uUvBounds.zw) : vUV;
   // Use textureGrad() on center tap too in Accurate mode or padded repeat so all 5 taps evaluate identical LOD/aniso.
   vec4 c = (uMaxAniso > 0.5 || (clampPad && repeatUv)) ? textureGrad(uTex, uv, dUVdx, dUVdy) : texture(uTex, uv);
   vec4 rawC = c;

   // uDeblock.x is uniform across the draw call, so branching on it skips 4 extra taps when off
   // while keeping all neighbor texture calls outside non-uniform if (edgeWeight > 0.0) flow.
   if (uDeblock.x > 0.5) {
      vec2 texDim = max(uTexSize.xy, vec2(1.0));
      vec2 blockSize = max(uTexSize.zw, vec2(1.0));

      // Recover effective hardware mip level from screen-space UV derivatives:
      //   uMaxAniso > 0.5: aniso-aware path (exact 2x2 Jacobian singular values when uMaxAniso > 1.0,
      //                    exact GL mip dims max(1, floor(texDim/mipScale)), textureGrad() taps).
      //   uMaxAniso <= 0.5: exact shader_deblocking sample formula (isotropic max(|du|,|dv|), texture() taps).
      vec2 du = dUVdx * texDim;
      vec2 dv = dUVdy * texDim;
      float rho;
      if (uMaxAniso > 1.0) {
         float a = dot(du, du);
         float b = dot(du, dv);
         float c2 = dot(dv, dv);
         float disc = sqrt(max((a - c2) * (a - c2) + 4.0 * b * b, 0.0));
         float pMax = sqrt(max(0.5 * (a + c2 + disc), 0.0));
         float pMin = sqrt(max(0.5 * (a + c2 - disc), 0.0));
         rho = max(pMin, pMax / uMaxAniso);
      } else {
         rho = max(length(du), length(dv));
      }
      float lod = clamp(log2(max(rho, 1e-8)), 0.0, max(uMaxLod, 0.0));
      float mipScale = exp2(floor(lod + 0.5)); // 1=mip0, 2=mip1, 4=mip2, ...

      vec2 scaledTileUv = tileUv * uUvScale;
      vec2 texelStep;
      vec2 texelPos;
      if (uMaxAniso > 0.5) {
         vec2 mipDim = max(floor(texDim / mipScale), vec2(1.0));
         texelStep = 1.0 / mipDim;
         texelPos = scaledTileUv * mipDim;
      } else {
         texelStep = mipScale / texDim;
         texelPos = (scaledTileUv * texDim) / mipScale;
      }
      vec2 blockPos = mod(texelPos, blockSize);

      vec2 uvL, uvR, uvU, uvD;
      if (clampPad && repeatUv) {
         // Padded non-div-4 texture on repeating mesh (Floor/Torus/Teapot): wrap cleanly in image space
         // so the padded tail row/column is never sampled at tile seams.
         vec2 stepImg = 1.0 / max(texDim * uUvScale, vec2(1.0));
         uvL = clamp(fract(tileUv - vec2(stepImg.x, 0.0)) * uUvScale, uUvBounds.xy, uUvBounds.zw);
         uvR = clamp(fract(tileUv + vec2(stepImg.x, 0.0)) * uUvScale, uUvBounds.xy, uUvBounds.zw);
         uvU = clamp(fract(tileUv - vec2(0.0, stepImg.y)) * uUvScale, uUvBounds.xy, uUvBounds.zw);
         uvD = clamp(fract(tileUv + vec2(0.0, stepImg.y)) * uUvScale, uUvBounds.xy, uUvBounds.zw);
      } else if (clampPad) {
         uvL = clamp(uv - vec2(texelStep.x, 0.0), uUvBounds.xy, uUvBounds.zw);
         uvR = clamp(uv + vec2(texelStep.x, 0.0), uUvBounds.xy, uUvBounds.zw);
         uvU = clamp(uv - vec2(0.0, texelStep.y), uUvBounds.xy, uUvBounds.zw);
         uvD = clamp(uv + vec2(0.0, texelStep.y), uUvBounds.xy, uUvBounds.zw);
      } else {
         uvL = uv - vec2(texelStep.x, 0.0);
         uvR = uv + vec2(texelStep.x, 0.0);
         uvU = uv - vec2(0.0, texelStep.y);
         uvD = uv + vec2(0.0, texelStep.y);
      }
      vec4 l1, r1, u1, d1;
      if (uMaxAniso > 0.5 || (clampPad && repeatUv)) {
         l1 = textureGrad(uTex, uvL, dUVdx, dUVdy);
         r1 = textureGrad(uTex, uvR, dUVdx, dUVdy);
         u1 = textureGrad(uTex, uvU, dUVdx, dUVdy);
         d1 = textureGrad(uTex, uvD, dUVdx, dUVdy);
      } else {
         l1 = texture(uTex, uvL);
         r1 = texture(uTex, uvR);
         u1 = texture(uTex, uvU);
         d1 = texture(uTex, uvD);
      }

      const float falloff = 1.5;

      float leftProx   = 1.0 - clamp(blockPos.x / falloff, 0.0, 1.0);
      float rightProx  = 1.0 - clamp((blockSize.x - blockPos.x) / falloff, 0.0, 1.0);
      float topProx    = 1.0 - clamp(blockPos.y / falloff, 0.0, 1.0);
      float bottomProx = 1.0 - clamp((blockSize.y - blockPos.y) / falloff, 0.0, 1.0);

      float horizWeight = max(leftProx, rightProx);
      float vertWeight  = max(topProx, bottomProx);
      float edgeWeight  = max(horizWeight, vertWeight);

      if (edgeWeight > 0.0) {
         vec4 c0 = c;
         vec4 filteredH = (l1 + c0 + r1) * (1.0 / 3.0);
         vec4 filteredV = (u1 + c0 + d1) * (1.0 / 3.0);

         vec4 horizColor = mix(c0, filteredH, horizWeight);
         vec4 vertColor  = mix(c0, filteredV, vertWeight);

         float totalW = horizWeight + vertWeight;
         if (totalW > 0.0) {
            c = (horizColor * horizWeight + vertColor * vertWeight) / totalW;
         }
      }

      int vis = int(floor(uDeblock.y + 0.5));
      if (vis == 1) {
         fragColor = vec4(vec3(edgeWeight), 1.0);
         return;
      } else if (vis == 2) {
         vec4 dc = (uSwapRB != 0) ? abs(c.bgra - rawC.bgra) : abs(c - rawC);
         vec3 dv = (uChannel == 5) ? vec3(dc.a)
                 : (uChannel == 2) ? vec3(dc.r)
                 : (uChannel == 3) ? vec3(dc.g)
                 : (uChannel == 4) ? vec3(dc.b)
                 : (uChannel == 6) ? vec3(dc.rg, 0.0)
                 : dc.rgb;
         fragColor = vec4(clamp(dv * 8.0, 0.0, 1.0), 1.0);
         return;
      } else if (vis == 3) {
         if (gl_FragCoord.x < uSplitX) c = rawC;
      }
   }

   vec3 outRGB = finalizeColor(c, gl_FragCoord.xy, uExposure, uToneMap, uLin2Srgb, uSwapRB, uChannel, uBgMode, uBgColor);
   fragColor = vec4(outRGB, 1.0);
}
`;

// ---------------------------------------------------------------------------
// 3. 3D Mipmapped TEXTURE_CUBE_MAP Shader (Cube / Sphere / Torus)
// ---------------------------------------------------------------------------
const FS_3D_CUBE = `#version 300 es
precision highp float;
precision highp samplerCube;

uniform samplerCube uCubeTex;
uniform float uExposure;
uniform int uToneMap;
uniform int uLin2Srgb;
uniform int uSwapRB;
uniform int uChannel;
uniform int uBgMode;
uniform vec3 uBgColor;

in vec2 vUV;
in vec3 vDir;
out vec4 fragColor;
` + GLSL_COLOR_HELPERS + `
void main() {
   vec3 dir = normalize(vDir);
   vec4 c = texture(uCubeTex, dir);
   vec3 outRGB = finalizeColor(c, gl_FragCoord.xy, uExposure, uToneMap, uLin2Srgb, uSwapRB, uChannel, uBgMode, uBgColor);
   fragColor = vec4(outRGB, 1.0);
}
`;

// ---------------------------------------------------------------------------
// Minimal column-major 4x4 matrix math (scratch buffers -> zero GC churn)
// ---------------------------------------------------------------------------
function mat4Identity(o) {
   o.fill(0);
   o[0] = o[5] = o[10] = o[15] = 1;
   return o;
}
function mat4Multiply(a, b, o) {
   for (let c = 0; c < 4; c++) {
      for (let r = 0; r < 4; r++) {
         o[c * 4 + r] =
            a[0 * 4 + r] * b[c * 4 + 0] +
            a[1 * 4 + r] * b[c * 4 + 1] +
            a[2 * 4 + r] * b[c * 4 + 2] +
            a[3 * 4 + r] * b[c * 4 + 3];
      }
   }
   return o;
}
function mat4Perspective(fovDeg, aspect, near, far, o) {
   const f = 1.0 / Math.tan((fovDeg * Math.PI / 180.0) * 0.5);
   o.fill(0);
   o[0] = f / Math.max(aspect, 1e-4);
   o[5] = f;
   o[10] = (far + near) / (near - far);
   o[11] = -1.0;
   o[14] = (2.0 * far * near) / (near - far);
   return o;
}
function mat4Translate(x, y, z, o) {
   mat4Identity(o);
   o[12] = x; o[13] = y; o[14] = z;
   return o;
}
function mat4RotX(deg, o) {
   const r = deg * Math.PI / 180.0, c = Math.cos(r), s = Math.sin(r);
   mat4Identity(o);
   o[5] = c; o[6] = s; o[9] = -s; o[10] = c;
   return o;
}
function mat4RotY(deg, o) {
   const r = deg * Math.PI / 180.0, c = Math.cos(r), s = Math.sin(r);
   mat4Identity(o);
   o[0] = c; o[2] = -s; o[8] = s; o[10] = c;
   return o;
}

// ---------------------------------------------------------------------------
// TextureRenderer Class
// ---------------------------------------------------------------------------
class TextureRenderer {
   constructor(canvas, forceNoWebGL) {
      this.canvas = canvas;
      this.gl = null;
      this.valid = false;
      this.caps = null;
      this.lastGlError = 0;

      this.prog2D = null;
      this.prog3D2D = null;
      this.prog3DCube = null;
      this.quad2D = null;
      this.meshCube = null;
      this.meshSphere = null;
      this.meshTorus = null;
      this.meshTeapot = null;
      this.meshFloor = null;
      this.meshQuad3D = null;

      this._u16Scratch = null;
      this._u32Scratch = null;
      this._proj = new Float32Array(16);
      this._trans = new Float32Array(16);
      this._rotY = new Float32Array(16);
      this._rotX = new Float32Array(16);
      this._rot = new Float32Array(16);
      this._model = new Float32Array(16);
      this._mvp = new Float32Array(16);

      if (forceNoWebGL) {
         this.initError = 'WebGL2 disabled via ?nowebgl URL option.';
         return;
      }

      const attrs = {
         alpha: false,
         antialias: (window.devicePixelRatio || 1) < 2, // Save tile bandwidth on high-DPR phones/tablets
         depth: true,
         stencil: false,
         premultipliedAlpha: false,
         preserveDrawingBuffer: false,
      };
      const gl = canvas.getContext('webgl2', attrs);
      if (!gl) {
         this.initError = 'WebGL2 context could not be created on this browser/device.';
         return;
      }
      this.gl = gl;
      this.initResources();
   }

   initResources() {
      const gl = this.gl;
      if (!gl || gl.isContextLost()) {
         this.valid = false;
         return false;
      }
      // Clear stale handles if recovering from a lost context.
      this.prog2D = this.prog3D2D = this.prog3DCube = null;
      this.quad2D = this.meshCube = this.meshSphere = this.meshTorus = this.meshTeapot = this.meshFloor = this.meshQuad3D = null;
      this.caps = this.detectCaps_();
      try {
         this.prog2D = this.buildProgram_(VS_2D, FS_2D);
         this.prog3D2D = this.buildProgram_(VS_3D_2D, FS_3D_2D);
         this.prog3DCube = this.buildProgram_(VS_3D_2D, FS_3D_CUBE);
         this.quad2D = this.createFullscreenQuad_();
         this.meshCube = this.createCubeMesh_();
         this.meshSphere = this.createSphereMesh_(48, 32);
         this.meshTorus = this.createTorusMesh_(64, 32, 0.46, 0.21);
         this.meshTeapot = this.createTeapotMesh_();
         this.meshFloor = this.createFloorMesh_();
         this.meshQuad3D = this.createQuad3DMesh_(1.0);
         this.valid = true;
         this.initError = null;
         return true;
      } catch (e) {
         this.dispose();
         this.initError = e.message || String(e);
         return false;
      }
   }

   isValid() {
      return this.valid && this.gl && !this.gl.isContextLost();
   }

   detectCaps_() {
      const gl = this.gl;
      const astcExt = gl.getExtension('WEBGL_compressed_texture_astc');
      const bptcExt = gl.getExtension('EXT_texture_compression_bptc');
      const s3tcExt = gl.getExtension('WEBGL_compressed_texture_s3tc');
      const rgtcExt = gl.getExtension('EXT_texture_compression_rgtc');
      const etcExt  = gl.getExtension('WEBGL_compressed_texture_etc');
      const etc1Ext = gl.getExtension('WEBGL_compressed_texture_etc1');
      const pvrtcExt = gl.getExtension('WEBGL_compressed_texture_pvrtc') ||
                       gl.getExtension('WEBKIT_WEBGL_compressed_texture_pvrtc');
      const anisoExt = gl.getExtension('EXT_texture_filter_anisotropic') ||
                       gl.getExtension('WEBKIT_EXT_texture_filter_anisotropic');

      // Avoid Firefox deprecation warnings on WEBGL_debug_renderer_info unless WebKit masks RENDERER.
      const baseRenderer = String(gl.getParameter(gl.RENDERER) || 'WebGL2');
      const dbgExt = (baseRenderer === 'WebKit WebGL') ? gl.getExtension('WEBGL_debug_renderer_info') : null;
      const renderer = dbgExt ? String(gl.getParameter(dbgExt.UNMASKED_RENDERER_WEBGL) || baseRenderer) : baseRenderer;
      const vendor = dbgExt ? String(gl.getParameter(dbgExt.UNMASKED_VENDOR_WEBGL) || '') : String(gl.getParameter(gl.VENDOR) || '');

      let astcHdr = false;
      let astcProfiles = [];
      if (astcExt && typeof astcExt.getSupportedProfiles === 'function') {
         try {
            astcProfiles = astcExt.getSupportedProfiles() || [];
            astcHdr = astcProfiles.includes('hdr');
         } catch (_) {}
      }

      const maxViewport = gl.getParameter(gl.MAX_VIEWPORT_DIMS) || [4096, 4096];
      return {
         webglVersion: 2,
         renderer,
         vendor,
         version: String(gl.getParameter(gl.VERSION) || ''),
         shadingLang: String(gl.getParameter(gl.SHADING_LANGUAGE_VERSION) || ''),
         maxTextureSize: gl.getParameter(gl.MAX_TEXTURE_SIZE) || 4096,
         maxCubeMapSize: gl.getParameter(gl.MAX_CUBE_MAP_TEXTURE_SIZE) || 4096,
         maxRenderbufferSize: Math.min(gl.getParameter(gl.MAX_RENDERBUFFER_SIZE) || 4096, maxViewport[0] || 4096, maxViewport[1] || 4096),
         maxAnisotropy: anisoExt ? gl.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) : 1,
         anisoExt,
         astcLdr: !!astcExt,
         astcHdr,
         astcProfiles,
         bc7: !!bptcExt,
         bc6h: !!bptcExt,
         s3tc: !!s3tcExt,
         rgtc: !!rgtcExt,
         etc2: !!etcExt,
         etc1: !!etc1Ext,
         pvrtc: !!pvrtcExt,
         halfFloat: true,        // WebGL2 core (RGBA16F, RGB16F, HALF_FLOAT + linear filtering)
         rgb9e5: true,           // WebGL2 core (RGB9_E5, UNSIGNED_INT_5_9_9_9_REV)
      };
   }

   compileShader_(src, type) {
      const gl = this.gl;
      const sh = gl.createShader(type);
      gl.shaderSource(sh, src);
      gl.compileShader(sh);
      if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
         const info = gl.getShaderInfoLog(sh) || 'Unknown shader error';
         gl.deleteShader(sh);
         throw new Error((type === gl.VERTEX_SHADER ? 'Vertex' : 'Fragment') + ' shader error: ' + info);
      }
      return sh;
   }

   buildProgram_(vsSrc, fsSrc) {
      const gl = this.gl;
      const vs = this.compileShader_(vsSrc, gl.VERTEX_SHADER);
      const fs = this.compileShader_(fsSrc, gl.FRAGMENT_SHADER);
      const program = gl.createProgram();
      gl.attachShader(program, vs);
      gl.attachShader(program, fs);
      gl.linkProgram(program);
      gl.deleteShader(vs);
      gl.deleteShader(fs);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
         const info = gl.getProgramInfoLog(program) || 'Program link failed';
         gl.deleteProgram(program);
         throw new Error('Program link error: ' + info);
      }
      const uniforms = {};
      const n = gl.getProgramParameter(program, gl.ACTIVE_UNIFORMS);
      for (let i = 0; i < n; i++) {
         const u = gl.getActiveUniform(program, i);
         if (u) uniforms[u.name] = gl.getUniformLocation(program, u.name);
      }
      return { program, uniforms };
   }

   createFullscreenQuad_() {
      const gl = this.gl;
      const vao = gl.createVertexArray();
      gl.bindVertexArray(vao);
      const vbo = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
      const verts = new Float32Array([
         -1, -1, 0, 1,
         +1, -1, 1, 1,
         -1, +1, 0, 0,
         +1, +1, 1, 0,
      ]);
      gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 4, gl.FLOAT, false, 0, 0);
      gl.bindVertexArray(null);
      return { vao, vbo, ebo: null, count: 4 };
   }

   // Interleaved [pos.xyz (3), uv.xy (2), dir.xyz (3)] = 8 floats / vertex
   makeMesh3D_(verts, indices) {
      const gl = this.gl;
      const vao = gl.createVertexArray();
      gl.bindVertexArray(vao);
      const vbo = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
      gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
      const ebo = gl.createBuffer();
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, ebo);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, indices, gl.STATIC_DRAW);
      const stride = 8 * 4;
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 3, gl.FLOAT, false, stride, 0);
      gl.enableVertexAttribArray(1);
      gl.vertexAttribPointer(1, 2, gl.FLOAT, false, stride, 3 * 4);
      gl.enableVertexAttribArray(2);
      gl.vertexAttribPointer(2, 3, gl.FLOAT, false, stride, 5 * 4);
      gl.bindVertexArray(null);
      return { vao, vbo, ebo, count: indices.length };
   }

   freeMesh_(m) {
      if (!m || !this.gl) return;
      if (m.vao) this.gl.deleteVertexArray(m.vao);
      if (m.vbo) this.gl.deleteBuffer(m.vbo);
      if (m.ebo) this.gl.deleteBuffer(m.ebo);
   }

   createQuad3DMesh_(aspect) {
      let hw, hh;
      if (aspect >= 1.0) { hw = 0.85; hh = 0.85 / aspect; }
      else { hw = 0.85 * aspect; hh = 0.85; }
      const v = new Float32Array([
         -hw, -hh, 0,  0, 1,  -hw, -hh, 1,
          hw, -hh, 0,  1, 1,   hw, -hh, 1,
          hw,  hh, 0,  1, 0,   hw,  hh, 1,
         -hw,  hh, 0,  0, 0,  -hw,  hh, 1,
      ]);
      const idx = new Uint16Array([0, 1, 2, 0, 2, 3]);
      return this.makeMesh3D_(v, idx);
   }

   updateQuad3DAspect(aspect) {
      if (!this.isValid()) return;
      this.freeMesh_(this.meshQuad3D);
      this.meshQuad3D = this.createQuad3DMesh_(Math.max(0.05, Math.min(20.0, aspect || 1.0)));
   }

   createCubeMesh_() {
      const h = 0.52;
      const faces = [
         [-h, -h,  h, 0, 1], [ h, -h,  h, 1, 1], [ h,  h,  h, 1, 0], [-h,  h,  h, 0, 0], // +Z
         [ h, -h, -h, 0, 1], [-h, -h, -h, 1, 1], [-h,  h, -h, 1, 0], [ h,  h, -h, 0, 0], // -Z
         [ h, -h,  h, 0, 1], [ h, -h, -h, 1, 1], [ h,  h, -h, 1, 0], [ h,  h,  h, 0, 0], // +X
         [-h, -h, -h, 0, 1], [-h, -h,  h, 1, 1], [-h,  h,  h, 1, 0], [-h,  h, -h, 0, 0], // -X
         [-h,  h,  h, 0, 1], [ h,  h,  h, 1, 1], [ h,  h, -h, 1, 0], [-h,  h, -h, 0, 0], // +Y
         [-h, -h, -h, 0, 1], [ h, -h, -h, 1, 1], [ h, -h,  h, 1, 0], [-h, -h,  h, 0, 0], // -Y
      ];
      const v = new Float32Array(24 * 8);
      for (let i = 0; i < 24; i++) {
         const f = faces[i], o = i * 8;
         v[o] = f[0]; v[o + 1] = f[1]; v[o + 2] = f[2];
         v[o + 3] = f[3]; v[o + 4] = f[4];
         v[o + 5] = f[0]; v[o + 6] = f[1]; v[o + 7] = f[2];
      }
      const idx = new Uint16Array(36);
      for (let f = 0; f < 6; f++) {
         const b = f * 4, o = f * 6;
         idx[o] = b; idx[o + 1] = b + 1; idx[o + 2] = b + 2;
         idx[o + 3] = b; idx[o + 4] = b + 2; idx[o + 5] = b + 3;
      }
      return this.makeMesh3D_(v, idx);
   }

   createSphereMesh_(segU, segV) {
      const r = 0.64;
      const verts = [];
      const indices = [];
      for (let y = 0; y <= segV; y++) {
         const v = y / segV;
         const phi = v * Math.PI;
         const sinPhi = Math.sin(phi), cosPhi = Math.cos(phi);
         for (let x = 0; x <= segU; x++) {
            const u = x / segU;
            const theta = u * Math.PI * 2.0 - Math.PI * 0.5;
            const nx = Math.cos(theta) * sinPhi;
            const ny = cosPhi;
            const nz = Math.sin(theta) * sinPhi;
            verts.push(nx * r, ny * r, nz * r, u, v, nx, ny, nz);
         }
      }
      const stride = segU + 1;
      for (let y = 0; y < segV; y++) {
         for (let x = 0; x < segU; x++) {
            const a = y * stride + x, b = a + stride;
            indices.push(a, b, a + 1, a + 1, b, b + 1);
         }
      }
      return this.makeMesh3D_(new Float32Array(verts), new Uint16Array(indices));
   }

   /**
    * Procedural Torus (pole-free curved grazing-angle stress test for mipmaps, anisotropy, and cubemaps).
    */
   createTorusMesh_(segU, segV, majorR, minorR) {
      const verts = [];
      const indices = [];
      for (let j = 0; j <= segV; j++) {
         const v = j / segV;
         const phi = v * Math.PI * 2.0;
         const cosP = Math.cos(phi), sinP = Math.sin(phi);
         for (let i = 0; i <= segU; i++) {
            const u = i / segU;
            const theta = u * Math.PI * 2.0;
            const cosT = Math.cos(theta), sinT = Math.sin(theta);
            const ring = majorR + minorR * cosP;
            const px = ring * cosT;
            const py = minorR * sinP;
            const pz = ring * sinT;
            // Smooth unit surface normal (also used as cubemap sample direction)
            const nx = cosP * cosT;
            const ny = sinP;
            const nz = cosP * sinT;
            verts.push(px, py, pz, u, v, nx, ny, nz);
         }
      }
      const stride = segU + 1;
      for (let j = 0; j < segV; j++) {
         for (let i = 0; i < segU; i++) {
            const a = j * stride + i, b = a + stride;
            indices.push(a, b, a + 1, a + 1, b, b + 1);
         }
      }
      return this.makeMesh3D_(new Float32Array(verts), new Uint16Array(indices));
   }

   /**
    * Original procedural classic Teapot mesh (body + rim + lid/knob via cubic Bezier surfaces of
    * revolution, plus swept elliptical-tube handle and tapering S-curve spout) with continuous UVs
    * and analytical outward unit normals for 2D mipmap/deblocking and 3D cubemap inspection.
    */
   createTeapotMesh_() {
      const verts = [];
      const indices = [];

      const evalCubic1D = (p0, p1, p2, p3, t) => {
         const u = 1 - t;
         return u * u * u * p0 + 3 * u * u * t * p1 + 3 * u * t * t * p2 + t * t * t * p3;
      };
      const evalCubicDeriv1D = (p0, p1, p2, p3, t) => {
         const u = 1 - t;
         return 3 * u * u * (p1 - p0) + 6 * u * t * (p2 - p1) + 3 * t * t * (p3 - p2);
      };

      // Surface of revolution around Y axis from piecewise cubic Bezier profile segments [[r0,y0],...,[r3,y3]]
      const addLathe = (segments, segU, segV, vMin, vMax) => {
         const baseV = verts.length / 8;
         const rows = segments.length * segV;
         for (let s = 0; s < segments.length; s++) {
            const p = segments[s];
            const jStart = (s === 0) ? 0 : 1;
            for (let j = jStart; j <= segV; j++) {
               const t = j / segV;
               const r = Math.max(0.0, evalCubic1D(p[0][0], p[1][0], p[2][0], p[3][0], t));
               const y = evalCubic1D(p[0][1], p[1][1], p[2][1], p[3][1], t);
               const dr = evalCubicDeriv1D(p[0][0], p[1][0], p[2][0], p[3][0], t);
               const dy = evalCubicDeriv1D(p[0][1], p[1][1], p[2][1], p[3][1], t);
               // Outward normal in (r, y) plane is (dy, -dr)
               let nr = dy, ny = -dr;
               const nl = Math.hypot(nr, ny) || 1.0;
               nr /= nl; ny /= nl;
               const vFrac = (s * segV + j) / rows;
               const vCoord = vMin + (vMax - vMin) * (1.0 - vFrac);
               for (let i = 0; i <= segU; i++) {
                  const u = i / segU;
                  const ang = u * Math.PI * 2.0;
                  const ca = Math.cos(ang), sa = Math.sin(ang);
                  verts.push(r * ca, y, r * sa, u, vCoord, nr * ca, ny, nr * sa);
               }
            }
         }
         const stride = segU + 1;
         for (let r = 0; r < rows; r++) {
            for (let i = 0; i < segU; i++) {
               const a = baseV + r * stride + i;
               const b = a + stride;
               indices.push(a, a + 1, b, a + 1, b + 1, b);
            }
         }
      };

      // Swept elliptical tube along a 2D cubic Bezier centerline in the XY plane (z = 0)
      const addTube = (spine, rxFn, rzFn, segT, segRing, uScale) => {
         const baseV = verts.length / 8;
         for (let j = 0; j <= segT; j++) {
            const t = j / segT;
            const cx = evalCubic1D(spine[0][0], spine[1][0], spine[2][0], spine[3][0], t);
            const cy = evalCubic1D(spine[0][1], spine[1][1], spine[2][1], spine[3][1], t);
            let tx = evalCubicDeriv1D(spine[0][0], spine[1][0], spine[2][0], spine[3][0], t);
            let ty = evalCubicDeriv1D(spine[0][1], spine[1][1], spine[2][1], spine[3][1], t);
            const tl = Math.hypot(tx, ty) || 1.0;
            tx /= tl; ty /= tl;
            // In-plane normal perpendicular to tangent; binormal is +Z
            const px = -ty, py = tx;
            const rx = rxFn(t), rz = rzFn(t);
            for (let i = 0; i <= segRing; i++) {
               const a = (i / segRing) * Math.PI * 2.0;
               const ca = Math.cos(a), sa = Math.sin(a);
               const x = cx + px * (rx * ca);
               const y = cy + py * (rx * ca);
               const z = rz * sa;
               let nx = px * (ca / Math.max(rx, 1e-4));
               let ny = py * (ca / Math.max(rx, 1e-4));
               let nz = sa / Math.max(rz, 1e-4);
               const nl = Math.hypot(nx, ny, nz) || 1.0;
               verts.push(x, y, z, (i / segRing) * uScale, t, nx / nl, ny / nl, nz / nl);
            }
         }
         const stride = segRing + 1;
         for (let j = 0; j < segT; j++) {
            for (let i = 0; i < segRing; i++) {
               const a = baseV + j * stride + i;
               const b = a + stride;
               indices.push(a, b, a + 1, a + 1, b, b + 1);
            }
         }
      };

      // Classic teapot proportions centered vertically around y=0 (height ~0.95, width ~1.48)
      // 1) Base + rounded belly + tapered shoulder + flared rim
      addLathe([
         [[0.00, -0.42], [0.14, -0.42], [0.28, -0.42], [0.36, -0.40]],
         [[0.36, -0.40], [0.54, -0.34], [0.60, -0.14], [0.56,  0.04]],
         [[0.56,  0.04], [0.52,  0.20], [0.38,  0.26], [0.39,  0.32]],
         [[0.39,  0.32], [0.41,  0.35], [0.37,  0.36], [0.35,  0.33]],
      ], 44, 10, 0.0, 1.0);

      // 2) Domed lid + pinched neck + round finial knob
      addLathe([
         [[0.36,  0.32], [0.34,  0.36], [0.20,  0.40], [0.06,  0.42]],
         [[0.06,  0.42], [0.03,  0.45], [0.11,  0.49], [0.09,  0.53]],
         [[0.09,  0.53], [0.07,  0.57], [0.03,  0.57], [0.00,  0.57]],
      ], 36, 8, 0.0, 0.5);

      // 3) Graceful S-curved tapering pouring spout (+X side)
      addTube(
         [[0.46, -0.18], [0.80, -0.18], [0.70, 0.24], [0.95, 0.30]],
         (t) => 0.14 * (1.0 - t) + 0.042 * t,
         (t) => 0.13 * (1.0 - t) + 0.048 * t,
         22, 18, 0.5
      );

      // 4) Curved oval loop handle (-X side)
      addTube(
         [[-0.42, 0.22], [-0.94, 0.26], [-0.92, -0.24], [-0.48, -0.26]],
         (t) => 0.055 + 0.015 * Math.sin(t * Math.PI),
         (t) => 0.040 + 0.010 * Math.sin(t * Math.PI),
         24, 14, 0.5
      );

      return this.makeMesh3D_(new Float32Array(verts), new Uint16Array(indices));
   }

   /**
    * Procedural Perspective Ground Plane (Mip Sweep): stretches from foreground to horizon so
    * Mip 0 -> Mip 1 -> Mip 2 -> Mip 3+ and the dFdx/dFdy deblocking lattice are visible in one frame.
    */
   createFloorMesh_() {
      const y = -0.45;
      const hw = 4.5;
      const zNear = 1.6;
      const zFar = -14.4;
      const v = new Float32Array([
         -hw, y, zNear,  0, 1,  -hw, y, zNear,
          hw, y, zNear,  1, 1,   hw, y, zNear,
          hw, y, zFar,   1, 0,   hw, y, zFar,
         -hw, y, zFar,   0, 0,  -hw, y, zFar,
      ]);
      const idx = new Uint16Array([0, 1, 2, 0, 2, 3]);
      return this.makeMesh3D_(v, idx);
   }

   deleteTexture(tex) {
      if (tex && this.gl && !this.gl.isContextLost()) {
         this.gl.deleteTexture(tex);
      }
   }

   clearGlErrors_() {
      const gl = this.gl;
      for (let i = 0; i < 16 && gl.getError() !== gl.NO_ERROR; i++) {}
   }

   formatGlError(err) {
      const names = {
         0x0500: 'GL_INVALID_ENUM',
         0x0501: 'GL_INVALID_VALUE',
         0x0502: 'GL_INVALID_OPERATION',
         0x0505: 'GL_OUT_OF_MEMORY',
         0x0506: 'GL_INVALID_FRAMEBUFFER_OPERATION',
         0x9242: 'GL_CONTEXT_LOST_WEBGL',
      };
      const hex = '0x' + (err >>> 0).toString(16);
      return names[err] ? (names[err] + ' (' + hex + ')') : ('GL error ' + hex);
   }

   checkGlError(contextLabel) {
      if (!this.gl || this.gl.isContextLost()) return '';
      const errs = [];
      for (let i = 0; i < 8; i++) {
         const e = this.gl.getError();
         if (e === this.gl.NO_ERROR) break;
         errs.push(this.formatGlError(e));
      }
      if (!errs.length) return '';
      this.lastGlError = 0;
      return 'WebGL2 error during ' + contextLabel + ': ' + errs.join(', ');
   }

   // Alignment-safe TypedArray view helpers (prevent RangeError if a caller passes an unaligned subarray).
   toUint16View_(data) {
      if (data instanceof Uint16Array) return data;
      const count = data.byteLength >>> 1;
      if ((data.byteOffset & 1) === 0) {
         return new Uint16Array(data.buffer, data.byteOffset, count);
      }
      if (!this._u16Scratch || this._u16Scratch.length < count) {
         this._u16Scratch = new Uint16Array(count);
      }
      const dst = (this._u16Scratch.length === count) ? this._u16Scratch : this._u16Scratch.subarray(0, count);
      for (let i = 0; i < count; i++) dst[i] = data[2 * i] | (data[2 * i + 1] << 8);
      return dst;
   }

   toUint32View_(data) {
      if (data instanceof Uint32Array) return data;
      const count = data.byteLength >>> 2;
      if ((data.byteOffset & 3) === 0) {
         return new Uint32Array(data.buffer, data.byteOffset, count);
      }
      if (!this._u32Scratch || this._u32Scratch.length < count) {
         this._u32Scratch = new Uint32Array(count);
      }
      const dst = (this._u32Scratch.length === count) ? this._u32Scratch : this._u32Scratch.subarray(0, count);
      new Uint8Array(dst.buffer, 0, count * 4).set(data.subarray(0, count * 4));
      return dst;
   }

   uploadLevelData_(glTarget, level, width, height, data, targetSpec) {
      const gl = this.gl;
      gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
      gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
      gl.pixelStorei(gl.UNPACK_COLORSPACE_CONVERSION_WEBGL, gl.NONE);
      if (targetSpec.compressed) {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
         gl.compressedTexImage2D(glTarget, level, targetSpec.glInternalFormat, width, height, 0, data);
         return;
      }
      const kind = targetSpec.uncompressedKind;
      if (kind === 'rgba8') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
         gl.texImage2D(glTarget, level, gl.RGBA8, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
      } else if (kind === 'rgb565' || kind === 'bgr565') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
         gl.texImage2D(glTarget, level, gl.RGB565, width, height, 0, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, this.toUint16View_(data));
      } else if (kind === 'rgba4444') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
         gl.texImage2D(glTarget, level, gl.RGBA4, width, height, 0, gl.RGBA, gl.UNSIGNED_SHORT_4_4_4_4, this.toUint16View_(data));
      } else if (kind === 'rgba16f') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
         gl.texImage2D(glTarget, level, gl.RGBA16F, width, height, 0, gl.RGBA, gl.HALF_FLOAT, this.toUint16View_(data));
      } else if (kind === 'rgb16f') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
         gl.texImage2D(glTarget, level, gl.RGB16F, width, height, 0, gl.RGB, gl.HALF_FLOAT, this.toUint16View_(data));
      } else if (kind === 'rgb9e5') {
         gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
         gl.texImage2D(glTarget, level, gl.RGB9_E5, width, height, 0, gl.RGB, gl.UNSIGNED_INT_5_9_9_9_REV, this.toUint32View_(data));
      } else {
         throw new Error('Unknown uncompressed upload kind: ' + kind);
      }
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   }

   upload2DSingleSlice(data, uploadW, uploadH, targetSpec) {
      if (!this.isValid()) return null;
      const gl = this.gl;
      this.clearGlErrors_();
      const tex = gl.createTexture();
      if (!tex) return null;
      gl.bindTexture(gl.TEXTURE_2D, tex);
      this.uploadLevelData_(gl.TEXTURE_2D, 0, uploadW, uploadH, data, targetSpec);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_BASE_LEVEL, 0);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAX_LEVEL, 0);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      const err = gl.getError();
      gl.bindTexture(gl.TEXTURE_2D, null);
      if (err !== gl.NO_ERROR) {
         this.lastGlError = err;
         gl.deleteTexture(tex);
         return null;
      }
      this.lastGlError = 0;
      return tex;
   }

   upload3DTexture2D(levelsData, targetSpec) {
      if (!this.isValid() || !levelsData.length) return null;
      const gl = this.gl;
      this.clearGlErrors_();
      const tex = gl.createTexture();
      if (!tex) return null;
      gl.bindTexture(gl.TEXTURE_2D, tex);
      for (let i = 0; i < levelsData.length; i++) {
         const L = levelsData[i];
         this.uploadLevelData_(gl.TEXTURE_2D, L.level, L.width, L.height, L.data, targetSpec);
      }
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_BASE_LEVEL, 0);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAX_LEVEL, levelsData.length - 1);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      const err = gl.getError();
      gl.bindTexture(gl.TEXTURE_2D, null);
      if (err !== gl.NO_ERROR) {
         this.lastGlError = err;
         gl.deleteTexture(tex);
         return null;
      }
      this.lastGlError = 0;
      return tex;
   }

   upload3DCubemap(faceLevels, targetSpec) {
      if (!this.isValid() || faceLevels.length !== 6) return null;
      const gl = this.gl;
      this.clearGlErrors_();
      const tex = gl.createTexture();
      if (!tex) return null;
      gl.bindTexture(gl.TEXTURE_CUBE_MAP, tex);
      const numLevels = faceLevels[0].length;
      for (let face = 0; face < 6; face++) {
         const glFace = gl.TEXTURE_CUBE_MAP_POSITIVE_X + face;
         const levels = faceLevels[face];
         for (let i = 0; i < levels.length; i++) {
            const L = levels[i];
            this.uploadLevelData_(glFace, L.level, L.width, L.height, L.data, targetSpec);
         }
      }
      gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_BASE_LEVEL, 0);
      gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAX_LEVEL, numLevels - 1);
      gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      const err = gl.getError();
      gl.bindTexture(gl.TEXTURE_CUBE_MAP, null);
      if (err !== gl.NO_ERROR) {
         this.lastGlError = err;
         gl.deleteTexture(tex);
         return null;
      }
      this.lastGlError = 0;
      return tex;
   }

   applyFilter_(glTarget, filterMode, hasMips, repeatWrap, forceMip0) {
      const gl = this.gl;
      let minF, magF;
      let aniso = 1;
      if (filterMode === 'point') {
         minF = hasMips ? gl.NEAREST_MIPMAP_NEAREST : gl.NEAREST;
         magF = gl.NEAREST;
      } else if ((filterMode === 'trilinear' || filterMode === 'aniso') && hasMips) {
         minF = gl.LINEAR_MIPMAP_LINEAR;
         magF = gl.LINEAR;
         if (filterMode === 'aniso' && this.caps && this.caps.anisoExt) {
            aniso = Math.max(1, Math.min(8, this.caps.maxAnisotropy || 1));
         }
      } else {
         minF = hasMips ? gl.LINEAR_MIPMAP_NEAREST : gl.LINEAR;
         magF = gl.LINEAR;
      }
      gl.texParameteri(glTarget, gl.TEXTURE_MIN_FILTER, minF);
      gl.texParameteri(glTarget, gl.TEXTURE_MAG_FILTER, magF);
      gl.texParameterf(glTarget, gl.TEXTURE_MAX_LOD, forceMip0 ? 0.0 : 1000.0);
      if (glTarget === gl.TEXTURE_2D) {
         const wrap = repeatWrap ? gl.REPEAT : gl.CLAMP_TO_EDGE;
         gl.texParameteri(glTarget, gl.TEXTURE_WRAP_S, wrap);
         gl.texParameteri(glTarget, gl.TEXTURE_WRAP_T, wrap);
      }
      if (this.caps && this.caps.anisoExt) {
         gl.texParameterf(glTarget, this.caps.anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, aniso);
      }
      return aniso;
   }

   clear() {
      if (!this.isValid()) return;
      const gl = this.gl;
      gl.viewport(0, 0, this.canvas.width, this.canvas.height);
      gl.clearColor(0.08, 0.09, 0.11, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
   }

   draw2D(opts) {
      if (!this.isValid() || !opts.tex) return;
      const gl = this.gl;
      const u = this.prog2D.uniforms;

      gl.viewport(0, 0, this.canvas.width, this.canvas.height);
      gl.disable(gl.DEPTH_TEST);
      gl.disable(gl.CULL_FACE);
      gl.clearColor(0.08, 0.09, 0.11, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT);

      gl.useProgram(this.prog2D.program);
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, opts.tex);
      const isPoint = (opts.filterMode === 'point');
      this.applyFilter_(gl.TEXTURE_2D, isPoint ? 'point' : 'bilinear', false, false);

      const tw = Math.max(1, opts.uploadW);
      const th = Math.max(1, opts.uploadH);
      const ow = Math.max(1, opts.origW);
      const oh = Math.max(1, opts.origH);
      const minU = 0.5 / tw;
      const minV = 0.5 / th;
      const maxU = Math.max(minU, (ow - 0.5) / tw);
      const maxV = Math.max(minV, (oh - 0.5) / th);

      gl.uniform1i(u.uTex, 0);
      gl.uniform2f(u.uUvScale, ow / tw, oh / th);
      gl.uniform4f(u.uUvBounds, minU, minV, maxU, maxV);
      gl.uniform4f(u.uTexInfo, tw, th, opts.srcBlockW || 4, opts.srcBlockH || 4);
      gl.uniform4f(u.uDeblock, opts.gpuDeblock ? 1.0 : 0.0, opts.deblockVis || 0, isPoint ? 1.0 : 0.0, 0.0);
      gl.uniform1f(u.uSplitX, this.canvas.width * (typeof opts.splitPos === 'number' ? opts.splitPos : 0.5));
      gl.uniform1f(u.uExposure, opts.exposure);
      gl.uniform1i(u.uToneMap, opts.toneMap | 0);
      gl.uniform1i(u.uLin2Srgb, opts.lin2srgb ? 1 : 0);
      gl.uniform1i(u.uSwapRB, opts.swapRB ? 1 : 0);
      gl.uniform1i(u.uChannel, opts.channel | 0);
      gl.uniform1i(u.uBgMode, opts.bgMode === 'color' ? 1 : 0);
      gl.uniform3f(u.uBgColor, opts.bgRgb[0], opts.bgRgb[1], opts.bgRgb[2]);

      gl.bindVertexArray(this.quad2D.vao);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.bindVertexArray(null);
      gl.bindTexture(gl.TEXTURE_2D, null);
   }

   draw3D(opts) {
      if (!this.isValid() || !opts.tex) return;
      const gl = this.gl;

      gl.viewport(0, 0, this.canvas.width, this.canvas.height);
      gl.enable(gl.DEPTH_TEST);
      gl.disable(gl.CULL_FACE);
      gl.clearColor(0.11, 0.13, 0.16, 1.0);
      gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

      const aspect = this.canvas.width / Math.max(1, this.canvas.height);
      mat4Perspective(55.0, aspect, 0.01, 80.0, this._proj);
      mat4Translate(opts.cam.x, opts.cam.y, opts.cam.z, this._trans);
      mat4RotY(opts.cam.yaw, this._rotY);
      mat4RotX(opts.cam.pitch, this._rotX);
      mat4Multiply(this._rotY, this._rotX, this._rot);
      mat4Multiply(this._trans, this._rot, this._model);
      mat4Multiply(this._proj, this._model, this._mvp);

      let mesh = this.meshCube;
      let uvRepX = 1.0, uvRepY = 1.0;
      if (opts.mesh === 'sphere') {
         mesh = this.meshSphere;
      } else if (opts.mesh === 'torus') {
         mesh = this.meshTorus;
         uvRepX = 2.0; uvRepY = 1.0;
      } else if (opts.mesh === 'teapot') {
         mesh = this.meshTeapot;
         uvRepX = 2.0; uvRepY = 1.0;
      } else if (opts.mesh === 'floor' && !opts.isCubemap) {
         mesh = this.meshFloor;
         uvRepX = 6.0; uvRepY = 10.0;
      } else if (opts.mesh === 'quad' && !opts.isCubemap) {
         mesh = this.meshQuad3D;
      }

      const hasMips = (opts.uploadedLevels || 1) > 1;
      const unpadded = (opts.origW === opts.uploadW && opts.origH === opts.uploadH);
      const wantRepeat = !opts.isCubemap && (uvRepX > 1.0 || uvRepY > 1.0);
      // Use hardware GL_REPEAT when unpadded; for padded non-div-4 single-level textures,
      // keep CLAMP_TO_EDGE on the sampler and tile cleanly in FS_3D_2D via fract(vUV) * uUvScale.
      const glRepeat = wantRepeat && unpadded;

      gl.activeTexture(gl.TEXTURE0);

      if (opts.isCubemap) {
         const u = this.prog3DCube.uniforms;
         gl.useProgram(this.prog3DCube.program);
         gl.bindTexture(gl.TEXTURE_CUBE_MAP, opts.tex);
         this.applyFilter_(gl.TEXTURE_CUBE_MAP, opts.filterMode, hasMips, false, !!opts.forceMip0);

         gl.uniformMatrix4fv(u.uMVP, false, this._mvp);
         gl.uniform2f(u.uUvRepeat, 1.0, 1.0);
         gl.uniform1i(u.uCubeTex, 0);
         gl.uniform1f(u.uExposure, opts.exposure);
         gl.uniform1i(u.uToneMap, opts.toneMap | 0);
         gl.uniform1i(u.uLin2Srgb, opts.lin2srgb ? 1 : 0);
         gl.uniform1i(u.uSwapRB, opts.swapRB ? 1 : 0);
         gl.uniform1i(u.uChannel, opts.channel | 0);
         gl.uniform1i(u.uBgMode, opts.bgMode === 'color' ? 1 : 0);
         gl.uniform3f(u.uBgColor, opts.bgRgb[0], opts.bgRgb[1], opts.bgRgb[2]);
      } else {
         const u = this.prog3D2D.uniforms;
         gl.useProgram(this.prog3D2D.program);
         gl.bindTexture(gl.TEXTURE_2D, opts.tex);
         const activeAniso = this.applyFilter_(gl.TEXTURE_2D, opts.filterMode, hasMips, glRepeat, !!opts.forceMip0);

         const tw = Math.max(1, opts.uploadW);
         const th = Math.max(1, opts.uploadH);
         const ow = Math.max(1, opts.origW);
         const oh = Math.max(1, opts.origH);
         const uvScaleX = unpadded ? 1.0 : (ow / tw);
         const uvScaleY = unpadded ? 1.0 : (oh / th);
         const minU = unpadded ? 0.0 : (0.5 / tw);
         const minV = unpadded ? 0.0 : (0.5 / th);
         const maxU = unpadded ? 1.0 : Math.max(minU, (ow - 0.5) / tw);
         const maxV = unpadded ? 1.0 : Math.max(minV, (oh - 0.5) / th);

         gl.uniformMatrix4fv(u.uMVP, false, this._mvp);
         gl.uniform2f(u.uUvScale, uvScaleX, uvScaleY);
         gl.uniform2f(u.uUvRepeat, uvRepX, uvRepY);
         gl.uniform1i(u.uTex, 0);
         gl.uniform4f(u.uTexSize, tw, th, opts.srcBlockW || 4, opts.srcBlockH || 4);
         gl.uniform4f(u.uUvBounds, minU, minV, maxU, maxV);
         gl.uniform1f(u.uMaxLod, opts.forceMip0 ? 0.0 : Math.max(0, (opts.uploadedLevels || 1) - 1));
         gl.uniform1f(u.uMaxAniso, (opts.anisoDeblockLod !== false) ? activeAniso : 0.0);
         gl.uniform4f(u.uDeblock, opts.gpuDeblock ? 1.0 : 0.0, opts.deblockVis || 0, unpadded ? 0.0 : 1.0, wantRepeat ? 1.0 : 0.0);
         gl.uniform1f(u.uSplitX, this.canvas.width * (typeof opts.splitPos === 'number' ? opts.splitPos : 0.5));
         gl.uniform1f(u.uExposure, opts.exposure);
         gl.uniform1i(u.uToneMap, opts.toneMap | 0);
         gl.uniform1i(u.uLin2Srgb, opts.lin2srgb ? 1 : 0);
         gl.uniform1i(u.uSwapRB, opts.swapRB ? 1 : 0);
         gl.uniform1i(u.uChannel, opts.channel | 0);
         gl.uniform1i(u.uBgMode, opts.bgMode === 'color' ? 1 : 0);
         gl.uniform3f(u.uBgColor, opts.bgRgb[0], opts.bgRgb[1], opts.bgRgb[2]);
      }

      gl.bindVertexArray(mesh.vao);
      gl.drawElements(gl.TRIANGLES, mesh.count, gl.UNSIGNED_SHORT, 0);
      gl.bindVertexArray(null);
      gl.bindTexture(opts.isCubemap ? gl.TEXTURE_CUBE_MAP : gl.TEXTURE_2D, null);
   }

   dispose() {
      const gl = this.gl;
      if (!gl) return;
      if (this.prog2D) { gl.deleteProgram(this.prog2D.program); this.prog2D = null; }
      if (this.prog3D2D) { gl.deleteProgram(this.prog3D2D.program); this.prog3D2D = null; }
      if (this.prog3DCube) { gl.deleteProgram(this.prog3DCube.program); this.prog3DCube = null; }
      this.freeMesh_(this.quad2D); this.quad2D = null;
      this.freeMesh_(this.meshCube); this.meshCube = null;
      this.freeMesh_(this.meshSphere); this.meshSphere = null;
      this.freeMesh_(this.meshTorus); this.meshTorus = null;
      this.freeMesh_(this.meshTeapot); this.meshTeapot = null;
      this.freeMesh_(this.meshFloor); this.meshFloor = null;
      this.freeMesh_(this.meshQuad3D); this.meshQuad3D = null;
      this.valid = false;
   }
}

global.TextureRenderer = TextureRenderer;

})(window);
