/**
 * WebGL2 / WebGL1 texture video renderer for Basis Universal video_test.
 * Supports compressed GPU formats (ASTC, BC1/3/4/5/7, ETC2, ETC1, PVRTC1)
 * and uncompressed fallbacks (RGBA32, RGB565) with 3 display modes:
 *   0 = RGBA (Alpha Blend over neutral checkerboard)
 *   1 = RGB (opaque)
 *   2 = Alpha (grayscale)
 */
'use strict';

var Renderer = function (gl) {
   this.gl_ = gl;
   this.valid_ = false;
   this.program_ = null;
   this.deblockProgram_ = null;
   this.vertexShader_ = null;
   this.fragmentShader_ = null;
   this.deblockFragmentShader_ = null;
   this.quadVertexBuffer_ = null;
   this.uniformLocations_ = {};
   this.attribLocations_ = {};
   this.deblockUniformLocations_ = {};
   this.deblockAttribLocations_ = {};
   this.rgb565Scratch_ = null;
   this.lastGlError_ = 0;
   this.subImageCheckedTex_ = null;

   if (!this.isContextOk_()) {
      return;
   }

   this.vertexShader_ = this.compileShader_(Renderer.vertexShaderSource_, gl.VERTEX_SHADER);
   if (!this.vertexShader_) {
      return;
   }

   this.fragmentShader_ = this.compileShader_(Renderer.fragmentShaderSource_, gl.FRAGMENT_SHADER);
   if (!this.fragmentShader_) {
      this.cleanupProgram_();
      return;
   }

   this.program_ = this.linkProgram_(this.vertexShader_, this.fragmentShader_, this.uniformLocations_, this.attribLocations_);
   if (!this.program_) {
      this.cleanupProgram_();
      return;
   }

   this.deblockFragmentShader_ = this.compileShader_(Renderer.deblockFragmentShaderSource_, gl.FRAGMENT_SHADER);
   if (!this.deblockFragmentShader_) {
      this.cleanupProgram_();
      return;
   }

   this.deblockProgram_ = this.linkProgram_(this.vertexShader_, this.deblockFragmentShader_, this.deblockUniformLocations_, this.deblockAttribLocations_);
   if (!this.deblockProgram_) {
      this.cleanupProgram_();
      return;
   }

   this.quadVertexBuffer_ = gl.createBuffer();
   if (!this.quadVertexBuffer_) {
      console.error('Renderer: gl.createBuffer() returned null');
      this.cleanupProgram_();
      return;
   }

   gl.bindBuffer(gl.ARRAY_BUFFER, this.quadVertexBuffer_);
   var vertices = new Float32Array([
      -1.0, -1.0, 0.0, 1.0,
      +1.0, -1.0, 1.0, 1.0,
      -1.0, +1.0, 0.0, 0.0,
      +1.0, +1.0, 1.0, 0.0
   ]);
   gl.bufferData(gl.ARRAY_BUFFER, vertices, gl.STATIC_DRAW);

   gl.useProgram(this.program_);
   gl.disable(gl.DEPTH_TEST);
   gl.disable(gl.CULL_FACE);
   gl.disable(gl.BLEND);

   this.valid_ = true;
};

Renderer.prototype.linkProgram_ = function (vs, fs, uniformOut, attribOut) {
   var gl = this.gl_;
   var prog = gl.createProgram();
   if (!prog) {
      console.error('Renderer: gl.createProgram() returned null');
      return null;
   }
   gl.attachShader(prog, vs);
   gl.attachShader(prog, fs);
   gl.bindAttribLocation(prog, 0, 'vert');
   gl.linkProgram(prog);

   if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
      console.error('Renderer: program link failed:', gl.getProgramInfoLog(prog));
      gl.deleteProgram(prog);
      return null;
   }

   var i, count, info;
   count = gl.getProgramParameter(prog, gl.ACTIVE_UNIFORMS);
   for (i = 0; i < count; i++) {
      info = gl.getActiveUniform(prog, i);
      if (info) {
         uniformOut[info.name] = gl.getUniformLocation(prog, info.name);
      }
   }

   count = gl.getProgramParameter(prog, gl.ACTIVE_ATTRIBUTES);
   for (i = 0; i < count; i++) {
      info = gl.getActiveAttrib(prog, i);
      if (info) {
         attribOut[info.name] = gl.getAttribLocation(prog, info.name);
      }
   }

   return prog;
};

Renderer.prototype.isContextOk_ = function () {
   var gl = this.gl_;
   if (!gl) {
      return false;
   }
   if (typeof gl.isContextLost === 'function' && gl.isContextLost()) {
      return false;
   }
   return true;
};

Renderer.prototype.cleanupProgram_ = function () {
   var gl = this.gl_;
   if (!gl) {
      return;
   }
   if (this.program_) {
      gl.deleteProgram(this.program_);
      this.program_ = null;
   }
   if (this.deblockProgram_) {
      gl.deleteProgram(this.deblockProgram_);
      this.deblockProgram_ = null;
   }
   if (this.vertexShader_) {
      gl.deleteShader(this.vertexShader_);
      this.vertexShader_ = null;
   }
   if (this.fragmentShader_) {
      gl.deleteShader(this.fragmentShader_);
      this.fragmentShader_ = null;
   }
   if (this.deblockFragmentShader_) {
      gl.deleteShader(this.deblockFragmentShader_);
      this.deblockFragmentShader_ = null;
   }
   if (this.quadVertexBuffer_) {
      gl.deleteBuffer(this.quadVertexBuffer_);
      this.quadVertexBuffer_ = null;
   }
};

Renderer.prototype.isValid = function () {
   return this.valid_ && this.isContextOk_();
};

Renderer.prototype.getLastError = function () {
   return this.lastGlError_;
};

Renderer.prototype.deleteTexture = function (tex) {
   if (tex && tex === this.subImageCheckedTex_) {
      this.subImageCheckedTex_ = null;
   }
   if (!tex || !this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   gl.bindTexture(gl.TEXTURE_2D, null);
   gl.deleteTexture(tex);
};

// WebGL1 NPOT safety: large ASTC footprints pad textures to non-power-of-two multiples
// (e.g., 256x256 ASTC 12x12 -> 264x264), which are legal in WebGL1 only with CLAMP_TO_EDGE
// and non-mipmapped MIN_FILTER (GL_NEAREST or GL_LINEAR).
Renderer.prototype.setTextureParams_ = function (linearFilter) {
   var gl = this.gl_;
   var filter = linearFilter ? gl.LINEAR : gl.NEAREST;
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
};

Renderer.prototype.toRgb565View_ = function (data, pixelCount) {
   if (data instanceof Uint16Array) {
      return (data.length === pixelCount) ? data : data.subarray(0, pixelCount);
   }
   if ((data.byteOffset & 1) === 0 && data.byteLength >= pixelCount * 2) {
      return new Uint16Array(data.buffer, data.byteOffset, pixelCount);
   }
   if (!this.rgb565Scratch_ || this.rgb565Scratch_.length < pixelCount) {
      this.rgb565Scratch_ = new Uint16Array(pixelCount);
   }
   var dst = (this.rgb565Scratch_.length === pixelCount)
      ? this.rgb565Scratch_
      : this.rgb565Scratch_.subarray(0, pixelCount);
   for (var i = 0; i < pixelCount; i++) {
      dst[i] = data[2 * i] | (data[2 * i + 1] << 8);
   }
   return dst;
};

Renderer.prototype.createCompressedTexture = function (data, width, height, format, linearFilter) {
   if (!this.isContextOk_()) {
      return null;
   }
   var gl = this.gl_;
   this.lastGlError_ = 0;
   for (var ei = 0; ei < 16 && gl.getError() !== gl.NO_ERROR; ei++) {}
   var tex = gl.createTexture();
   if (!tex) {
      return null;
   }
   gl.bindTexture(gl.TEXTURE_2D, tex);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   gl.compressedTexImage2D(gl.TEXTURE_2D, 0, format, width, height, 0, data);
   var err = gl.getError();
   if (err !== gl.NO_ERROR) {
      this.lastGlError_ = err;
      console.error('Renderer: compressedTexImage2D failed (err=0x' + err.toString(16) + ', fmt=0x' + format.toString(16) + ', ' + width + 'x' + height + ', bytes=' + data.byteLength + ')');
      gl.bindTexture(gl.TEXTURE_2D, null);
      gl.deleteTexture(tex);
      return null;
   }
   this.setTextureParams_(linearFilter);
   gl.bindTexture(gl.TEXTURE_2D, null);
   this.subImageCheckedTex_ = null;
   return tex;
};

/**
 * Updates an existing compressed texture.
 * Pass useSubImage === true for ASTC, BC1/BC3/BC4/BC5/BC7, ETC2.
 * Pass useSubImage === false for ETC1 and PVRTC1 (spec forbids compressedTexSubImage2D).
 * Verifies gl.getError() once on the first update of each texture (zero steady-state overhead).
 * @return {boolean} true on success, false on WebGL upload error.
 */
Renderer.prototype.updateCompressedTexture = function (texture, data, width, height, format, useSubImage) {
   if (!texture || !this.isContextOk_()) {
      return false;
   }
   var gl = this.gl_;
   var checkErr = (this.subImageCheckedTex_ !== texture);
   if (checkErr) {
      this.lastGlError_ = 0;
      for (var ei = 0; ei < 16 && gl.getError() !== gl.NO_ERROR; ei++) {}
   }
   gl.bindTexture(gl.TEXTURE_2D, texture);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   if (useSubImage === true) {
      gl.compressedTexSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, format, data);
   } else {
      gl.compressedTexImage2D(gl.TEXTURE_2D, 0, format, width, height, 0, data);
   }
   gl.bindTexture(gl.TEXTURE_2D, null);
   if (checkErr) {
      var err = gl.getError();
      if (err !== gl.NO_ERROR) {
         this.lastGlError_ = err;
         console.error('Renderer: ' + (useSubImage === true ? 'compressedTexSubImage2D' : 'compressedTexImage2D') +
            ' update failed (err=0x' + err.toString(16) + ', fmt=0x' + format.toString(16) + ', ' + width + 'x' + height + ', bytes=' + data.byteLength + ')');
         return false;
      }
      this.subImageCheckedTex_ = texture;
   }
   return true;
};

Renderer.prototype.createRgba32Texture = function (data, width, height, linearFilter) {
   if (!this.isContextOk_()) {
      return null;
   }
   this.lastGlError_ = 0;
   var gl = this.gl_;
   var tex = gl.createTexture();
   if (!tex) {
      return null;
   }
   gl.bindTexture(gl.TEXTURE_2D, tex);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
   this.setTextureParams_(linearFilter);
   gl.bindTexture(gl.TEXTURE_2D, null);
   return tex;
};

Renderer.prototype.updateRgba32Texture = function (texture, data, width, height) {
   if (!texture || !this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   gl.bindTexture(gl.TEXTURE_2D, texture);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, data);
   gl.bindTexture(gl.TEXTURE_2D, null);
};

Renderer.prototype.createRgb565Texture = function (data, width, height, linearFilter) {
   if (!this.isContextOk_()) {
      return null;
   }
   this.lastGlError_ = 0;
   var gl = this.gl_;
   var tex = gl.createTexture();
   if (!tex) {
      return null;
   }
   var u16 = this.toRgb565View_(data, width * height);
   gl.bindTexture(gl.TEXTURE_2D, tex);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
   gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, width, height, 0, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, u16);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   this.setTextureParams_(linearFilter);
   gl.bindTexture(gl.TEXTURE_2D, null);
   return tex;
};

Renderer.prototype.updateRgb565Texture = function (texture, data, width, height) {
   if (!texture || !this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   var u16 = this.toRgb565View_(data, width * height);
   gl.bindTexture(gl.TEXTURE_2D, texture);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 2);
   gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGB, gl.UNSIGNED_SHORT_5_6_5, u16);
   gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
   gl.bindTexture(gl.TEXTURE_2D, null);
};

Renderer.prototype.drawTexture = function (texture, viewportW, viewportH, mode, uvScaleX, uvScaleY, useLinearFiltering, origW, origH, texW, texH) {
   if (!this.valid_ || !texture || !this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   var sx = (typeof uvScaleX === 'number' && uvScaleX > 0.0) ? uvScaleX : 1.0;
   var sy = (typeof uvScaleY === 'number' && uvScaleY > 0.0) ? uvScaleY : 1.0;
   var tw = Math.max(1, (texW || origW || viewportW) | 0);
   var th = Math.max(1, (texH || origH || viewportH) | 0);
   var ow = Math.max(1, (origW || viewportW) | 0);
   var oh = Math.max(1, (origH || viewportH) | 0);
   var filter = useLinearFiltering ? gl.LINEAR : gl.NEAREST;

   gl.viewport(0, 0, viewportW, viewportH);
   gl.clearColor(0.0, 0.0, 0.0, 1.0);
   gl.clear(gl.COLOR_BUFFER_BIT);

   gl.useProgram(this.program_);
   gl.activeTexture(gl.TEXTURE0);
   gl.bindTexture(gl.TEXTURE_2D, texture);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
   gl.uniform1i(this.uniformLocations_.texSampler, 0);
   gl.uniform2f(this.uniformLocations_.u_uvScale, sx, sy);

   // Clamp sampled UVs inside active unpadded texel centers so GL_LINEAR never bleeds padded edges.
   var minU = 0.5 / tw;
   var minV = 0.5 / th;
   var maxU = Math.max(minU, (ow - 0.5) / tw);
   var maxV = Math.max(minV, (oh - 0.5) / th);
   gl.uniform4f(this.uniformLocations_.uvBounds, minU, minV, maxU, maxV);

   var x = (mode === 1) ? 1.0 : 0.0;
   var y = (mode === 2) ? 1.0 : 0.0;
   gl.uniform4f(this.uniformLocations_.control, x, y, 0.0, 0.0);

   var vertLoc = this.attribLocations_.vert;
   gl.enableVertexAttribArray(vertLoc);
   gl.bindBuffer(gl.ARRAY_BUFFER, this.quadVertexBuffer_);
   gl.vertexAttribPointer(vertLoc, 4, gl.FLOAT, false, 0, 0);
   gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
};

/**
 * Draws the texture with KTX2 Studio's 2D GPU block-edge deblocking shader (RGBA, falloff=1.0, K=2.0).
 * Always pass the viewport dimensions (viewportW, viewportH), unpadded source image dimensions
 * (origW, origH), allocated GPU texture dimensions (texWidth, texHeight), and the SOURCE codec's
 * block dimensions (srcBlockWidth, srcBlockHeight) — never the transcoded target's block size.
 * Sampled UVs and neighbor taps are clamped inside [0.5/texW, (origW-0.5)/texW] so padded compressed
 * edges never bleed into the displayed image even under GL_LINEAR + zoom.
 */
Renderer.prototype.drawTextureDeblocked = function (texture, viewportW, viewportH, mode, uvScaleX, uvScaleY, origW, origH, texWidth, texHeight, srcBlockWidth, srcBlockHeight, showEdgeWeights, useLinearFiltering) {
   if (!this.valid_ || !this.deblockProgram_ || !texture || !this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   var sx = (typeof uvScaleX === 'number' && uvScaleX > 0.0) ? uvScaleX : 1.0;
   var sy = (typeof uvScaleY === 'number' && uvScaleY > 0.0) ? uvScaleY : 1.0;
   var ow = Math.max(1, (origW || viewportW) | 0);
   var oh = Math.max(1, (origH || viewportH) | 0);
   var tw = Math.max(1, texWidth | 0);
   var th = Math.max(1, texHeight | 0);
   var bw = Math.max(4, srcBlockWidth | 0);
   var bh = Math.max(4, srcBlockHeight | 0);
   var filter = useLinearFiltering ? gl.LINEAR : gl.NEAREST;

   gl.viewport(0, 0, viewportW, viewportH);
   gl.clearColor(0.0, 0.0, 0.0, 1.0);
   gl.clear(gl.COLOR_BUFFER_BIT);

   gl.useProgram(this.deblockProgram_);
   gl.activeTexture(gl.TEXTURE0);
   gl.bindTexture(gl.TEXTURE_2D, texture);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
   gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);

   var u = this.deblockUniformLocations_;
   gl.uniform1i(u.texSampler, 0);
   gl.uniform2f(u.u_uvScale, sx, sy);

   var x = (mode === 1) ? 1.0 : 0.0;
   var y = (mode === 2) ? 1.0 : 0.0;
   gl.uniform4f(u.control, x, y, 0.0, 0.0);

   // texSize: xy = allocated GPU texture dims, zw = source codec block dims.
   gl.uniform4f(u.texSize, tw, th, bw, bh);

   // uvBounds: xy = min texel center, zw = max active (unpadded) texel center.
   var minU = 0.5 / tw;
   var minV = 0.5 / th;
   var maxU = Math.max(minU, (ow - 0.5) / tw);
   var maxV = Math.max(minV, (oh - 0.5) / th);
   gl.uniform4f(u.uvBounds, minU, minV, maxU, maxV);

   // const0.x = master deblock enable, const0.y = show edge weights, const0.z = bilinear mode.
   gl.uniform4f(u.const0, 1.0, showEdgeWeights ? 1.0 : 0.0, useLinearFiltering ? 1.0 : 0.0, 0.0);

   var vertLoc = this.deblockAttribLocations_.vert;
   gl.enableVertexAttribArray(vertLoc);
   gl.bindBuffer(gl.ARRAY_BUFFER, this.quadVertexBuffer_);
   gl.vertexAttribPointer(vertLoc, 4, gl.FLOAT, false, 0, 0);
   gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
};

Renderer.prototype.clearCanvas = function (width, height) {
   if (!this.isContextOk_()) {
      return;
   }
   var gl = this.gl_;
   gl.viewport(0, 0, Math.max(1, width | 0), Math.max(1, height | 0));
   gl.clearColor(0.08, 0.09, 0.11, 1.0);
   gl.clear(gl.COLOR_BUFFER_BIT);
};

Renderer.prototype.compileShader_ = function (shaderSource, type) {
   var gl = this.gl_;
   var shader = gl.createShader(type);
   if (!shader) {
      console.error('Renderer: gl.createShader() returned null');
      return null;
   }
   gl.shaderSource(shader, shaderSource);
   gl.compileShader(shader);
   if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      console.error('Renderer: shader compile failed:', gl.getShaderInfoLog(shader));
      gl.deleteShader(shader);
      return null;
   }
   return shader;
};

Renderer.vertexShaderSource_ = [
   'attribute vec4 vert;',
   'uniform vec2 u_uvScale;',
   'varying vec2 v_texCoord;',
   'void main() {',
   '  gl_Position = vec4(vert.xy, 0.0, 1.0);',
   '  v_texCoord = vert.zw * u_uvScale;',
   '}'
].join('\n');

Renderer.fragmentShaderSource_ = [
   '#ifdef GL_FRAGMENT_PRECISION_HIGH',
   'precision highp float;',
   '#else',
   'precision mediump float;',
   '#endif',
   'uniform sampler2D texSampler;',
   'uniform vec4 control;',
   'uniform vec4 uvBounds;',
   'varying vec2 v_texCoord;',
   'void main() {',
   '  vec2 uv = clamp(v_texCoord, uvBounds.xy, uvBounds.zw);',
   '  vec4 c = texture2D(texSampler, uv);',
   '  if (control.x > 0.5) {',
   '    gl_FragColor = vec4(c.rgb, 1.0);',
   '  } else if (control.y > 0.5) {',
   '    gl_FragColor = vec4(c.aaa, 1.0);',
   '  } else {',
   '    vec2 cell = floor(gl_FragCoord.xy / 8.0);',
   '    float checker = mod(cell.x + cell.y, 2.0) > 0.5 ? 0.78 : 0.62;',
   '    gl_FragColor = vec4(mix(vec3(checker), c.rgb, c.a), 1.0);',
   '  }',
   '}'
].join('\n');

// 2D RGBA block-edge deblocking shader ported from KTX2 Studio (webgl/ktx2_studio/renderer.js),
// extended with uvBounds clamping so padded compressed texture tails never bleed into active edges
// even under GL_LINEAR + zoom, and point-sampled texelPos snapping when bilinear is off.
Renderer.deblockFragmentShaderSource_ = [
   '#ifdef GL_FRAGMENT_PRECISION_HIGH',
   'precision highp float;',
   '#else',
   'precision mediump float;',
   '#endif',
   'uniform sampler2D texSampler;',
   'uniform vec4 control;',
   'uniform vec4 texSize;',   // xy = allocated tex dims, zw = source block dims
   'uniform vec4 uvBounds;',  // xy = min active texel center, zw = max active texel center
   'uniform vec4 const0;',    // x = deblock on, y = show edge weights, z = bilinear on
   'varying vec2 v_texCoord;',
   'void main() {',
   '  vec2 texDim    = texSize.xy;',
   '  vec2 blockSize = texSize.zw;',
   '  vec2 texelStep = 1.0 / texDim;',
   '  vec2 uv        = clamp(v_texCoord, uvBounds.xy, uvBounds.zw);',
   '  vec2 texelPos  = uv * texDim;',
   '  if (const0.z < 0.5) {',
   '    texelPos = floor(texelPos) + 0.5;',
   '    uv = clamp(texelPos * texelStep, uvBounds.xy, uvBounds.zw);',
   '  }',
   '  vec2 blockPos  = mod(texelPos, blockSize);',
   '  vec4 c  = texture2D(texSampler, uv);',
   '  vec4 l1 = texture2D(texSampler, vec2(max(uv.x - texelStep.x, uvBounds.x), uv.y));',
   '  vec4 r1 = texture2D(texSampler, vec2(min(uv.x + texelStep.x, uvBounds.z), uv.y));',
   '  vec4 u1 = texture2D(texSampler, vec2(uv.x, max(uv.y - texelStep.y, uvBounds.y)));',
   '  vec4 d1 = texture2D(texSampler, vec2(uv.x, min(uv.y + texelStep.y, uvBounds.w)));',
   '  if (const0.x > 0.5) {',
   '    const float falloff = 1.0;',
   '    float leftProx   = 1.0 - clamp(blockPos.x / falloff, 0.0, 1.0);',
   '    float rightProx  = 1.0 - clamp((blockSize.x - blockPos.x) / falloff, 0.0, 1.0);',
   '    float topProx    = 1.0 - clamp(blockPos.y / falloff, 0.0, 1.0);',
   '    float bottomProx = 1.0 - clamp((blockSize.y - blockPos.y) / falloff, 0.0, 1.0);',
   '    const float K = 2.0;',
   '    float horizWeight = min(1.0, K * max(leftProx, rightProx));',
   '    float vertWeight  = min(1.0, K * max(topProx, bottomProx));',
   '    float edgeWeight  = max(horizWeight, vertWeight);',
   '    if (edgeWeight > 0.0) {',
   '      vec4 c0 = c;',
   '      vec4 filteredH = (l1 + c0 + r1) * (1.0 / 3.0);',
   '      vec4 filteredV = (u1 + c0 + d1) * (1.0 / 3.0);',
   '      vec4 horizColor = mix(c0, filteredH, horizWeight);',
   '      vec4 vertColor  = mix(c0, filteredV, vertWeight);',
   '      float totalW = horizWeight + vertWeight;',
   '      if (totalW > 0.0) {',
   '        c = (horizColor * horizWeight + vertColor * vertWeight) / totalW;',
   '      }',
   '    }',
   '    if (const0.y > 0.5) {',
   '      gl_FragColor = vec4(edgeWeight, edgeWeight, edgeWeight, 1.0);',
   '      return;',
   '    }',
   '  }',
   '  if (control.x > 0.5) {',
   '    gl_FragColor = vec4(c.rgb, 1.0);',
   '  } else if (control.y > 0.5) {',
   '    gl_FragColor = vec4(c.aaa, 1.0);',
   '  } else {',
   '    vec2 cell = floor(gl_FragCoord.xy / 8.0);',
   '    float checker = mod(cell.x + cell.y, 2.0) > 0.5 ? 0.78 : 0.62;',
   '    gl_FragColor = vec4(mix(vec3(checker), c.rgb, c.a), 1.0);',
   '  }',
   '}'
].join('\n');
