// gl.js - the WebGL side of the Basis Universal Transcoder Image API Test (webgl/basisu_image).
// Modeled on KTX2 Studio's renderer.js (same approach: WebGL1-style GLSL, one full-screen quad, view modes as shader uniforms,
// NEAREST + CLAMP_TO_EDGE textures, canvas backbuffer at image size with CSS zoom), written fresh for this app.
// The context is WebGL2 where available (RGB9E5 needs it), else WebGL1 (app.js initGL()); the same code runs on both.
// Everything here reports only what the WebGL context reports: no inference about the GPU or the browser.

'use strict';

// GL enums of the compressed formats we display (numeric values as in the WebGL extension specs).
const GLC = {
   // WEBGL_compressed_texture_s3tc
   COMPRESSED_RGB_S3TC_DXT1_EXT: 0x83F0,
   COMPRESSED_RGBA_S3TC_DXT5_EXT: 0x83F3,
   // EXT_texture_compression_rgtc
   COMPRESSED_RED_RGTC1_EXT: 0x8DBB,
   COMPRESSED_RED_GREEN_RGTC2_EXT: 0x8DBD,
   // EXT_texture_compression_bptc
   COMPRESSED_RGBA_BPTC_UNORM_EXT: 0x8E8C,
   COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT: 0x8E8F,
   // WEBGL_compressed_texture_etc1
   COMPRESSED_RGB_ETC1_WEBGL: 0x8D64,
   // WEBGL_compressed_texture_etc
   COMPRESSED_R11_EAC: 0x9270,
   COMPRESSED_RG11_EAC: 0x9272,
   COMPRESSED_RGB8_ETC2: 0x9274,
   COMPRESSED_RGBA8_ETC2_EAC: 0x9278,
   // WEBGL_compressed_texture_astc
   COMPRESSED_RGBA_ASTC_4x4_KHR: 0x93B0,
   // WEBGL_compressed_texture_pvrtc (and the WEBKIT_ prefixed name)
   COMPRESSED_RGB_PVRTC_4BPPV1_IMG: 0x8C00,
   COMPRESSED_RGBA_PVRTC_4BPPV1_IMG: 0x8C02,
};

// Queries the context. Returns { ext: {...extension objects}, has: {...per-format flags}, info: {...raw strings} }.
// A format is "GPU" only if the context exposes its extension (and, where one extension covers several formats, its enum).
function glQueryCaps(gl)
{
   const caps = { ext: {}, has: {}, info: {} };
   const get = (name) => { const e = gl.getExtension(name); if (e) caps.ext[name] = e; return e; };

   const s3tc = get('WEBGL_compressed_texture_s3tc');
   const rgtc = get('EXT_texture_compression_rgtc');
   const bptc = get('EXT_texture_compression_bptc');
   const etc1 = get('WEBGL_compressed_texture_etc1');
   const etc = get('WEBGL_compressed_texture_etc');
   const astc = get('WEBGL_compressed_texture_astc');
   const pvrtc = get('WEBGL_compressed_texture_pvrtc') || get('WEBKIT_WEBGL_compressed_texture_pvrtc');

   caps.has.bc1 = !!s3tc;
   caps.has.bc3 = !!s3tc;
   caps.has.bc4 = !!rgtc;
   caps.has.bc5 = !!rgtc;
   caps.has.bc7 = !!(bptc && bptc.COMPRESSED_RGBA_BPTC_UNORM_EXT);
   caps.has.etc2rgb = !!(etc && etc.COMPRESSED_RGB8_ETC2);
   caps.has.etc2rgba = !!(etc && etc.COMPRESSED_RGBA8_ETC2_EAC);
   caps.has.r11 = !!(etc && etc.COMPRESSED_R11_EAC);
   caps.has.rg11 = !!(etc && etc.COMPRESSED_RG11_EAC);
   // ETC1 data is valid ETC2 RGB8 data, so ETC1 also displays through the ETC2 RGB8 enum when only WEBGL_compressed_texture_etc exists.
   caps.has.etc1 = !!etc1 || caps.has.etc2rgb;
   caps.etc1ViaEtc2 = !etc1 && caps.has.etc2rgb;
   caps.has.astc4x4 = !!astc;
   caps.has.pvrtc = !!pvrtc;
   caps.astcProfiles = (astc && astc.getSupportedProfiles) ? astc.getSupportedProfiles() : [];

   // HDR formats. Half-float textures: core in WebGL2, an extension in WebGL1 (halfFloatType: the texImage2D type, 0 = unsupported).
   caps.webgl2 = (typeof WebGL2RenderingContext !== 'undefined') && (gl instanceof WebGL2RenderingContext);
   const oesHalf = caps.webgl2 ? null : get('OES_texture_half_float');
   caps.halfFloatType = caps.webgl2 ? gl.HALF_FLOAT : (oesHalf ? oesHalf.HALF_FLOAT_OES : 0);
   caps.has.half = !!caps.halfFloatType;
   caps.has.rgb9e5 = caps.webgl2;
   caps.has.bc6h = !!(bptc && bptc.COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT);
   caps.has.astchdr = caps.astcProfiles.includes('hdr');

   // Raw driver/browser strings, shown verbatim.
   caps.info.version = String(gl.getParameter(gl.VERSION));
   caps.info.glsl = String(gl.getParameter(gl.SHADING_LANGUAGE_VERSION));
   caps.info.vendor = String(gl.getParameter(gl.VENDOR));
   caps.info.renderer = String(gl.getParameter(gl.RENDERER));
   // The unmasked strings need WEBGL_debug_renderer_info only where RENDERER is the generic "WebKit WebGL" (Chromium).
   // Firefox already reports the real renderer in RENDERER and warns that the extension is deprecated, so don't ask there.
   const dri = (caps.info.renderer === 'WebKit WebGL') ? gl.getExtension('WEBGL_debug_renderer_info') : null;
   caps.info.unmaskedVendor = dri ? String(gl.getParameter(dri.UNMASKED_VENDOR_WEBGL)) : null;
   caps.info.unmaskedRenderer = dri ? String(gl.getParameter(dri.UNMASKED_RENDERER_WEBGL)) : null;
   caps.info.maxTextureSize = gl.getParameter(gl.MAX_TEXTURE_SIZE);
   caps.info.maxRenderbufferSize = gl.getParameter(gl.MAX_RENDERBUFFER_SIZE);
   const vd = gl.getParameter(gl.MAX_VIEWPORT_DIMS);
   caps.info.maxViewportDims = vd ? [vd[0], vd[1]] : [0, 0];
   caps.info.highpFloat = (() => { const p = gl.getShaderPrecisionFormat(gl.FRAGMENT_SHADER, gl.HIGH_FLOAT); return !!(p && p.precision > 0); })();
   caps.info.extensions = gl.getSupportedExtensions() || [];
   caps.info.contextAttributes = gl.getContextAttributes();
   return caps;
}

// The display program (view modes) and a raw program for the PSNR readback.
const GL_VS = `
attribute vec4 vert;
varying vec2 v_uv;
uniform vec2 uvScale;   // used by the raw readback program only (the display program addresses texels from gl_FragCoord)
void main() {
   gl_Position = vec4(vert.xy, 0.0, 1.0);
   v_uv = vert.zw * uvScale;
}`;

const GL_FS_DISPLAY = `
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;   // as KTX2 Studio: mediump (fp16 on many mobile GPUs) can't address every texel of large images
#else
precision mediump float;
#endif
uniform sampler2D tex;      // the displayed texture (the transcode, or its uncompressed fallback)
uniform sampler2D srcTex;   // the decoder's exact source pixels (RGBA8)
uniform float viewMode;     // 0 RGBA (blended over a checkerboard), 1 RGB, 2 R, 3 G, 4 B, 5 A
uniform float visMode;      // 0 compressed, 1 source, 2 delta (biased, scaled), 3 error heat map
uniform float deltaScale;   // 2 or 4
uniform float heatMax;      // RGB error length (0-255 units) that maps to the top of the heat scale
uniform mat4 srcMap;        // which source channel each output channel is compared with (as the PSNR)
uniform vec4 chanMask;      // 1 for compared output channels, 0 for the rest (no error)
uniform float swapRB;       // BGR565 uploads as RGB565: swap R and B
uniform float bgChecker;    // RGBA view background: 1 checkerboard, 0 the solid bgColor
uniform vec3 bgColor;
uniform float premulAlpha;  // RGBA view: 1 the image's colors are premultiplied by alpha, 0 straight alpha
uniform vec2 imageSize;     // W x H: the image and the viewport
uniform vec2 texSize;       // both textures' size (block-aligned: may be larger than W x H; the source is padded to match)

// Inferno color map (polynomial fit): black (no error) -> purple -> orange -> pale yellow (largest). Monotonic in lightness.
vec3 inferno(float t) {
   const vec3 c0 = vec3(0.0002189403691192265, 0.001651004631001012, -0.01948089843709184);
   const vec3 c1 = vec3(0.1065134194856116, 0.5639564367884091, 3.932712388889277);
   const vec3 c2 = vec3(11.60249308247187, -3.972853965665698, -15.9423941062914);
   const vec3 c3 = vec3(-41.70399613139459, 17.43639888205313, 44.35414519872813);
   const vec3 c4 = vec3(77.162935699427, -33.40235894210092, -81.80730925738993);
   const vec3 c5 = vec3(-71.31942824499214, 32.62606426397723, 73.20951985803202);
   const vec3 c6 = vec3(25.13112622477341, -12.24266895238567, -23.07032500287172);
   return clamp(c0 + t * (c1 + t * (c2 + t * (c3 + t * (c4 + t * (c5 + t * c6))))), 0.0, 1.0);
}

void main() {
   // One integer texel per fragment (the viewport is exactly W x H): image texel (x, y), y = 0 the top row as uploaded.
   // Both textures have the same size and are read at the same coordinate (that texel's center, NEAREST), so they
   // always sample the same texel (x, y).
   vec2 texel = vec2(floor(gl_FragCoord.x), imageSize.y - 1.0 - floor(gl_FragCoord.y));
   vec2 uv = (texel + 0.5) / texSize;
   vec4 c = texture2D(tex, uv);
   if (swapRB > 0.5) c.rgb = c.bgr;
   if (visMode > 0.5) {
      vec4 s = texture2D(srcTex, uv);
      if (visMode < 1.5) {
         c = s;
      } else {
         // Here 'tex' is the GPU's 8-bit decode of the transcode (see _decodeTo8), so this is exactly what the PSNR compares.
         vec4 d = (c - srcMap * s) * chanMask;   // signed error, -1..1
         if (visMode > 2.5) {
            // The View selector picks the channels: RGBA all four, RGB, or one of R/G/B/A (its absolute error).
            vec4 sel = viewMode < 0.5 ? vec4(1.0) : viewMode < 1.5 ? vec4(1.0, 1.0, 1.0, 0.0) :
                       viewMode < 2.5 ? vec4(1.0, 0.0, 0.0, 0.0) : viewMode < 3.5 ? vec4(0.0, 1.0, 0.0, 0.0) :
                       viewMode < 4.5 ? vec4(0.0, 0.0, 1.0, 0.0) : vec4(0.0, 0.0, 0.0, 1.0);
            float e = length(d * sel) * 255.0;
            gl_FragColor = vec4(inferno(clamp(e / heatMax, 0.0, 1.0)), 1.0);
            return;
         }
         // Biased delta: 128 + scale * (compressed - source), clamped, on all channels; shown opaque.
         c = clamp(vec4(128.0 / 255.0) + d * deltaScale, 0.0, 1.0);
         if (viewMode < 0.5) { gl_FragColor = vec4(c.rgb, 1.0); return; }
      }
   }
   if (viewMode < 0.5) {
      vec2 p = floor(texel / 8.0);
      float k = mod(p.x + p.y, 2.0) > 0.5 ? 0.85 : 0.6;
      vec3 bg = bgChecker > 0.5 ? vec3(k) : bgColor;
      // Over the background: premultiplied colors add to bg * (1 - alpha); straight ones are mixed by alpha.
      c.rgb = premulAlpha > 0.5 ? clamp(c.rgb + bg * (1.0 - c.a), 0.0, 1.0) : mix(bg, c.rgb, c.a);
   }
   else if (viewMode < 1.5) { }
   else if (viewMode < 2.5) c.rgb = vec3(c.r);
   else if (viewMode < 3.5) c.rgb = vec3(c.g);
   else if (viewMode < 4.5) c.rgb = vec3(c.b);
   else c.rgb = vec3(c.a);
   gl_FragColor = vec4(c.rgb, 1.0);
}`;

// Raw readback: texel (x, y) of the W x H image lands at pixel (x, y) of the FBO. No blending, no view mode, NEAREST.
const GL_FS_RAW = `
precision highp float;
uniform sampler2D tex;
uniform vec2 texSize;     // the uploaded (possibly block-aligned) texture size
uniform float swapRB;
void main() {
   vec4 c = texture2D(tex, gl_FragCoord.xy / texSize);
   if (swapRB > 0.5) c.rgb = c.bgr;
   gl_FragColor = c;
}`;

// HDR images: linear light x exposure, then the sRGB transfer function, clamped to 0-1 (as KTX2 Studio; no tone mapping).
const GL_FS_HDR = `
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
precision highp sampler2D;   // the default is lowp: a GPU may clamp HDR texels to +-2
#else
precision mediump float;
precision mediump sampler2D;
#endif
uniform sampler2D tex;
uniform float viewMode;   // 1 RGB, 2 R, 3 G, 4 B
uniform float exposure;
uniform vec2 imageSize;   // W x H: the image and the viewport
uniform vec2 texSize;     // the texture's size (block-aligned: may be larger than W x H)
void main() {
   vec2 texel = vec2(floor(gl_FragCoord.x), imageSize.y - 1.0 - floor(gl_FragCoord.y));   // as GL_FS_DISPLAY
   vec3 c = clamp(texture2D(tex, (texel + 0.5) / texSize).rgb * exposure, 0.0, 1.0);
   if (viewMode > 3.5) c = vec3(c.b);
   else if (viewMode > 2.5) c = vec3(c.g);
   else if (viewMode > 1.5) c = vec3(c.r);
   c = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
   gl_FragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}`;

// Pads RGBA8 pixels (w x h) to uw x uh like the encoder pads partial blocks: replicate the last column, then the last row.
// Returns a new Uint8Array (or the input when no padding is needed), or null when out of memory.
function glPadRGBA(rgba, w, h, uw, uh)
{
   if (uw === w && uh === h) return rgba;
   let data;
   try { data = new Uint8Array(uw * uh * 4); } catch (e) { return null; }
   const u32 = new Uint32Array(data.buffer), s32 = new Uint32Array(rgba.buffer, rgba.byteOffset, w * h);
   for (let y = 0; y < h; y++)
   {
      const row = y * uw;
      u32.set(s32.subarray(y * w, (y + 1) * w), row);
      u32.fill(s32[y * w + w - 1], row + w, row + uw);
   }
   for (let y = h; y < uh; y++) u32.copyWithin(y * uw, (h - 1) * uw, h * uw);
   return data;
}

const GL_IDENTITY4 = new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);

function glCompile(gl, type, src)
{
   const s = gl.createShader(type);
   gl.shaderSource(s, src);
   gl.compileShader(s);
   if (!gl.getShaderParameter(s, gl.COMPILE_STATUS))
      throw new Error('shader compile failed: ' + gl.getShaderInfoLog(s));
   return s;
}

function glProgram(gl, fs)
{
   const p = gl.createProgram();
   gl.attachShader(p, glCompile(gl, gl.VERTEX_SHADER, GL_VS));
   gl.attachShader(p, glCompile(gl, gl.FRAGMENT_SHADER, fs));
   gl.bindAttribLocation(p, 0, 'vert');
   gl.linkProgram(p);
   if (!gl.getProgramParameter(p, gl.LINK_STATUS))
      throw new Error('program link failed: ' + gl.getProgramInfoLog(p));
   const u = {};
   const n = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS);
   for (let i = 0; i < n; i++) { const a = gl.getActiveUniform(p, i); u[a.name] = gl.getUniformLocation(p, a.name); }
   return { p, u };
}

class GLView
{
   constructor(gl)
   {
      this.gl = gl;
      this.caps = glQueryCaps(gl);
      this.quad = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, this.quad);
      // xy position, uv (v flipped so uv (0,0) is the image's top-left row, as uploaded)
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0]), gl.STATIC_DRAW);
      this.display = glProgram(gl, GL_FS_DISPLAY);
      this.raw = null;
      if (this.caps.info.highpFloat)
      {
         try { this.raw = glProgram(gl, GL_FS_RAW); } catch (e) { this.raw = null; }
      }
      this.tex = null;
      this.texInfo = null;
      this.hdr = null;      // the HDR display program, made on first use
      this.srcTex = null;   // the source pixels, for the Source / delta / heat map displays
      this.dec8Tex = null;  // the GPU's decode of 'tex' rendered to RGBA8 (same size), for the delta / heat map displays
   }

   // Renders 'tex' (uploadW x uploadH) into an RGBA8 texture of the same size with the raw program: the same 8-bit
   // conversion the PSNR readback sees, so the delta / heat map displays compare exactly what the PSNR compares
   // (some GPUs decode BC4/BC5/EAC with more than 8 bits). Returns null on success, else an error string.
   _decodeTo8()
   {
      const gl = this.gl, t = this.texInfo;
      if (this.dec8Tex) { gl.deleteTexture(this.dec8Tex); this.dec8Tex = null; }
      if (!this.raw) return 'no highp fragment precision on this device';
      if (t.uploadW > this.caps.info.maxRenderbufferSize || t.uploadH > this.caps.info.maxRenderbufferSize ||
          t.uploadW > this.caps.info.maxViewportDims[0] || t.uploadH > this.caps.info.maxViewportDims[1])
         return 'too large to render on this device';
      while (gl.getError() !== gl.NO_ERROR) { }
      const out = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, out);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, t.uploadW, t.uploadH, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      const fb = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, fb);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, out, 0);
      let err = null;
      if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) err = 'framebuffer not complete on this device';
      else
      {
         // FBO pixel (x, y) = texel (x, y) of 'tex' (no flip), so dec8Tex has the same layout as 'tex' and srcTex.
         gl.viewport(0, 0, t.uploadW, t.uploadH);
         gl.disable(gl.BLEND);
         gl.disable(gl.DITHER);
         this._bindQuad(this.raw);
         const u = this.raw.u;
         gl.activeTexture(gl.TEXTURE0);
         gl.bindTexture(gl.TEXTURE_2D, this.tex);
         gl.uniform1i(u.tex, 0);
         gl.uniform2f(u.texSize, t.uploadW, t.uploadH);
         gl.uniform1f(u.swapRB, t.swapRB ? 1 : 0);
         gl.uniform2f(u.uvScale, 1, 1);
         gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
         gl.enable(gl.DITHER);
         const e = gl.getError();
         if (e !== gl.NO_ERROR) err = 'GL error 0x' + e.toString(16);
      }
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.deleteFramebuffer(fb);
      if (err) { gl.deleteTexture(out); return err; }
      this.dec8Tex = out;
      return null;
   }

   // Pixel-store state set before every upload (also after a context restore).
   _pixelStore(alignment)
   {
      const gl = this.gl;
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, alignment);
      gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
      gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
      gl.pixelStorei(gl.UNPACK_COLORSPACE_CONVERSION_WEBGL, gl.NONE);
   }

   // Uploads one mip level (level is always 0 today; a future mip selector would pick a single level, as KTX2 Studio does).
   // kind: 'compressed' (glFormat = GL enum, w/h = block-aligned upload size), 'rgba32', 'rgb565', 'rgba4444', or an HDR kind (see _texImageHDR()).
   // Returns null on success, else an error string (from gl.getError()).
   upload(kind, data, imageW, imageH, uploadW, uploadH, glFormat, swapRB)
   {
      const gl = this.gl;
      if (this.tex) { gl.deleteTexture(this.tex); this.tex = null; }
      this.dropSource();   // the source texture must match the new texture's size: re-upload it after this
      while (gl.getError() !== gl.NO_ERROR) { }

      const tex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, tex);
      if (kind === 'compressed')
      {
         this._pixelStore(4);
         gl.compressedTexImage2D(gl.TEXTURE_2D, 0, glFormat, uploadW, uploadH, 0, data);
      }
      else if (kind === 'rgba32')
      {
         this._pixelStore(4);
         gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, uploadW, uploadH, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
      }
      else if (kind === 'rgba16f' || kind === 'rgb16f' || kind === 'rgb9e5')
      {
         this._texImageHDR(kind, data, uploadW, uploadH);
      }
      else
      {
         // 16-bit formats need a Uint16Array view; rows are 2 * w bytes, so alignment 2 covers odd widths.
         this._pixelStore(2);
         const u16 = new Uint16Array(data.buffer, data.byteOffset, uploadW * uploadH);
         if (kind === 'rgb565')
            gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, uploadW, uploadH, 0, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, u16);
         else
            gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, uploadW, uploadH, 0, gl.RGBA, gl.UNSIGNED_SHORT_4_4_4_4, u16);
         this._pixelStore(4);
      }
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.bindTexture(gl.TEXTURE_2D, null);

      const err = gl.getError();
      if (err !== gl.NO_ERROR)
      {
         gl.deleteTexture(tex);
         return 'the WebGL driver rejected the upload (GL error 0x' + err.toString(16) + ')';
      }
      this.tex = tex;
      this.texInfo = { imageW, imageH, uploadW, uploadH, swapRB: !!swapRB };
      return null;
   }

   // texImage2D() of tight HDR texels (data: a Uint8Array, 4- or 2-byte aligned) into the bound texture: 'rgba16f', 'rgb16f' or 'rgb9e5' (WebGL2 only).
   _texImageHDR(kind, data, w, h)
   {
      const gl = this.gl, gl2 = this.caps.webgl2;
      if (kind === 'rgb9e5')
      {
         this._pixelStore(4);
         gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB9_E5, w, h, 0, gl.RGB, gl.UNSIGNED_INT_5_9_9_9_REV, new Uint32Array(data.buffer, data.byteOffset, w * h));
         return;
      }
      const rgba = kind === 'rgba16f', format = rgba ? gl.RGBA : gl.RGB;
      this._pixelStore(2);   // RGB16F rows are 6 bytes per texel
      gl.texImage2D(gl.TEXTURE_2D, 0, gl2 ? (rgba ? gl.RGBA16F : gl.RGB16F) : format, w, h, 0, format, this.caps.halfFloatType,
         new Uint16Array(data.buffer, data.byteOffset, w * h * (rgba ? 4 : 3)));
      this._pixelStore(4);
   }

   // HDR images: uploads the source (w x h) as the second texture. kind: 'rgba16f', or 'rgba32' (the 8-bit fallback without half-float textures).
   // Returns null on success, else an error string.
   uploadHDRSource(kind, data, w, h)
   {
      const gl = this.gl;
      this.dropSource();
      while (gl.getError() !== gl.NO_ERROR) { }
      const tex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, tex);
      if (kind === 'rgba16f') this._texImageHDR(kind, data, w, h);
      else
      {
         this._pixelStore(4);
         gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
      }
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.bindTexture(gl.TEXTURE_2D, null);
      const err = gl.getError();
      if (err !== gl.NO_ERROR) { gl.deleteTexture(tex); return 'the WebGL driver rejected the source upload (GL error 0x' + err.toString(16) + ')'; }
      this.srcTex = tex;
      return null;
   }

   // Draws an HDR image (w x h) into the canvas: the transcoded texture (upload()), or with source the uploadHDRSource() one. viewMode: 1 RGB, 2 R, 3 G, 4 B.
   drawHDR(source, viewMode, exposure, w, h)
   {
      const gl = this.gl, tex = source ? this.srcTex : this.tex;
      if (!tex) return;
      if (!this.hdr) this.hdr = glProgram(gl, GL_FS_HDR);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.viewport(0, 0, w, h);
      gl.disable(gl.BLEND);
      gl.disable(gl.DEPTH_TEST);
      this._bindQuad(this.hdr);
      const u = this.hdr.u;
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, tex);
      gl.uniform1i(u.tex, 0);
      gl.uniform1f(u.viewMode, viewMode);
      gl.uniform1f(u.exposure, exposure);
      gl.uniform2f(u.imageSize, w, h);
      gl.uniform2f(u.texSize, source ? w : this.texInfo.uploadW, source ? h : this.texInfo.uploadH);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
   }

   // Uploads the decoder's exact RGBA8 pixels (w x h) as the second texture, at the SAME size as the displayed texture
   // (upload()'s uploadW x uploadH, block-aligned; padding replicates the last column/row), so the shader reads both textures
   // at one identical coordinate. Call after upload(). Returns null on success, else an error string.
   uploadSource(rgba, w, h)
   {
      const gl = this.gl;
      if (!this.texInfo || this.texInfo.imageW !== w || this.texInfo.imageH !== h) return 'source size does not match the displayed texture';
      const uw = this.texInfo.uploadW, uh = this.texInfo.uploadH;
      let data = rgba;
      if (uw !== w || uh !== h)
      {
         data = glPadRGBA(rgba, w, h, uw, uh);
         if (!data) return 'out of memory';
      }
      if (this.srcTex) { gl.deleteTexture(this.srcTex); this.srcTex = null; }
      while (gl.getError() !== gl.NO_ERROR) { }
      const tex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, tex);
      this._pixelStore(4);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, uw, uh, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.bindTexture(gl.TEXTURE_2D, null);
      const err = gl.getError();
      if (err !== gl.NO_ERROR) { gl.deleteTexture(tex); return 'the WebGL driver rejected the source upload (GL error 0x' + err.toString(16) + ')'; }
      this.srcTex = tex;
      const e8 = this._decodeTo8();
      if (e8) { this.dropSource(); return 'error views unavailable: ' + e8; }
      return null;
   }

   dropSource()
   {
      if (this.srcTex) { this.gl.deleteTexture(this.srcTex); this.srcTex = null; }
      if (this.dec8Tex) { this.gl.deleteTexture(this.dec8Tex); this.dec8Tex = null; }
   }

   _bindQuad(prog)
   {
      const gl = this.gl;
      gl.bindBuffer(gl.ARRAY_BUFFER, this.quad);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 4, gl.FLOAT, false, 0, 0);
      gl.useProgram(prog.p);
   }

   // Draws the texture into the canvas (whose backbuffer is the image size; zoom is CSS, as in KTX2 Studio).
   // vis (optional): { mode: 0 compressed | 1 source | 2 delta | 3 heat map, deltaScale, heatMax, srcMap: Float32Array(16), mask: [4],
   //                   bg: { checker: bool, rgb: [r, g, b] 0..1 } (the RGBA view's background),
   //                   premultiplied: bool (the image's colors are premultiplied: the RGBA view blends them as such; display only) }.
   // Modes 1-3 need uploadSource(); without it the compressed texture is shown.
   draw(viewMode, vis)
   {
      const gl = this.gl;
      if (!this.tex) return;
      const t = this.texInfo;
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.viewport(0, 0, t.imageW, t.imageH);
      gl.disable(gl.BLEND);
      gl.disable(gl.DEPTH_TEST);
      gl.clearColor(0, 0, 0, 1);
      gl.clear(gl.COLOR_BUFFER_BIT);
      this._bindQuad(this.display);
      const u = this.display.u;
      gl.activeTexture(gl.TEXTURE0);
      gl.bindTexture(gl.TEXTURE_2D, this.tex);
      gl.uniform1i(u.tex, 0);
      gl.uniform1f(u.viewMode, viewMode);
      gl.uniform1f(u.swapRB, t.swapRB ? 1 : 0);
      gl.uniform2f(u.imageSize, t.imageW, t.imageH);
      gl.uniform2f(u.texSize, t.uploadW, t.uploadH);
      gl.uniform2f(u.uvScale, 1, 1);
      const mode = (vis && vis.mode && this.srcTex) ? vis.mode : 0;
      gl.uniform1f(u.visMode, mode);
      const bg = (vis && vis.bg) || { checker: true, rgb: [0, 0, 0] };
      gl.uniform1f(u.bgChecker, bg.checker ? 1 : 0);
      gl.uniform3f(u.bgColor, bg.rgb[0], bg.rgb[1], bg.rgb[2]);
      gl.uniform1f(u.premulAlpha, (vis && vis.premultiplied) ? 1 : 0);
      if (mode >= 2)
      {
         // Delta / heat map: compare the GPU's 8-bit decode (already swizzled for BGR565) with the source.
         gl.activeTexture(gl.TEXTURE0);
         gl.bindTexture(gl.TEXTURE_2D, this.dec8Tex);
         gl.uniform1f(u.swapRB, 0);
      }
      gl.activeTexture(gl.TEXTURE1);
      gl.bindTexture(gl.TEXTURE_2D, mode ? this.srcTex : this.tex);   // always a valid texture on unit 1
      gl.uniform1i(u.srcTex, 1);
      gl.uniform1f(u.deltaScale, (vis && vis.deltaScale) || 2);
      gl.uniform1f(u.heatMax, (vis && vis.heatMax) || 32);
      gl.uniformMatrix4fv(u.srcMap, false, (vis && vis.srcMap) || GL_IDENTITY4);
      gl.uniform4fv(u.chanMask, (vis && vis.mask) || [1, 1, 1, 1]);
      gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      gl.activeTexture(gl.TEXTURE0);
   }

   // Reads back the GPU's decode of the texture: W x H RGBA8, rows in image order (texel (x,y) -> pixel (x,y): no flip).
   // Returns { pixels } or { error }.
   // padded: read the whole block-aligned upload (uploadW x uploadH) instead of the W x H image (the PSNR uses it, as KTX2 Studio).
   readback(padded)
   {
      const gl = this.gl;
      if (!this.tex) return { error: 'nothing uploaded' };
      if (!this.raw) return { error: 'no highp fragment precision on this device' };
      const t = this.texInfo;
      const rw = padded ? t.uploadW : t.imageW, rh = padded ? t.uploadH : t.imageH;
      if ((rw > this.caps.info.maxRenderbufferSize) || (rh > this.caps.info.maxRenderbufferSize) ||
          (rw > this.caps.info.maxViewportDims[0]) || (rh > this.caps.info.maxViewportDims[1]))
         return { error: 'too large to read back on this device' };

      let pixels;
      try { pixels = new Uint8Array(rw * rh * 4); }
      catch (e) { return { error: 'out of memory' }; }

      const fbTex = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, fbTex);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, rw, rh, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      const fb = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, fb);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, fbTex, 0);
      let result;
      if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE)
         result = { error: 'framebuffer not complete on this device' };
      else
      {
         gl.viewport(0, 0, rw, rh);
         gl.disable(gl.BLEND);
         gl.disable(gl.DITHER);
         this._bindQuad(this.raw);
         const u = this.raw.u;
         gl.activeTexture(gl.TEXTURE0);
         gl.bindTexture(gl.TEXTURE_2D, this.tex);
         gl.uniform1i(u.tex, 0);
         gl.uniform2f(u.texSize, t.uploadW, t.uploadH);
         gl.uniform1f(u.swapRB, t.swapRB ? 1 : 0);
         gl.uniform2f(u.uvScale, 1, 1);
         gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
         gl.readPixels(0, 0, rw, rh, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
         const err = gl.getError();
         result = (err !== gl.NO_ERROR) ? { error: 'GL error 0x' + err.toString(16) + ' during readback' } : { pixels };
      }
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.deleteFramebuffer(fb);
      gl.deleteTexture(fbTex);
      gl.enable(gl.DITHER);
      if (gl.isContextLost()) return { error: 'context lost during readback' };
      return result;
   }
}
