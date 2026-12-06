export class CRTRenderer {
  constructor(canvas, sources) {
    this.canvas = canvas;
    const gl = this.gl = canvas.getContext('webgl2', { antialias: false, preserveDrawingBuffer: true });
    if (!gl || !gl.getExtension('EXT_color_buffer_float')) throw Error('WebGL2 with EXT_color_buffer_float required');
    this.programs = {};
    this.blocks = {};
    const compile = (type, source) => {
      const shader = gl.createShader(type);
      gl.shaderSource(shader, source);
      gl.compileShader(shader);
      if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader));
      return shader;
    };
    const vertex = compile(gl.VERTEX_SHADER, sources.vertex);
    sources.off = `#version 300 es
precision highp float;
uniform sampler2D frame0;
uniform vec2 size;
out vec4 output_color;
void main() {
  vec2 uv = vec2(gl_FragCoord.x, size.y - gl_FragCoord.y) / size;
  output_color = vec4(texture(frame0, uv).rgb, 1.0);
}`;
    for (const name of ['afterglow', 'glow_h', 'glow_v', 'screen', 'off']) {
      const program = gl.createProgram();
      const fragment = compile(gl.FRAGMENT_SHADER, sources[name]);
      gl.attachShader(program, vertex);
      gl.attachShader(program, fragment);
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program));
      gl.deleteShader(fragment);
      this.programs[name] = program;
      if (name !== 'off') {
        const index = gl.getUniformBlockIndex(program, 'params');
        const indices = gl.getActiveUniformBlockParameter(program, index, gl.UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES);
        const offsets = gl.getActiveUniforms(program, indices, gl.UNIFORM_OFFSET);
        const fields = Object.fromEntries(Array.from(indices, (uniform, i) => [gl.getActiveUniform(program, uniform).name.split('.').pop(), offsets[i] / 4]));
        const data = new Float32Array(gl.getActiveUniformBlockParameter(program, index, gl.UNIFORM_BLOCK_DATA_SIZE) / 4);
        this.blocks[name] = { buffer: gl.createBuffer(), data, fields };
        gl.uniformBlockBinding(program, index, 0);
      }
    }
    gl.deleteShader(vertex);
    gl.bindVertexArray(gl.createVertexArray());
    this.fbo = gl.createFramebuffer();
    this.textures = Array.from({ length: 5 }, () => gl.createTexture());
    this.history = 1;
    this.enabled = true;
  }

  uniform(program, name, ...values) {
    this.gl[`uniform${values.length}f`](this.gl.getUniformLocation(program, name), ...values);
  }

  pass(name, target, textures, uniforms, width, height) {
    const gl = this.gl;
    const program = this.programs[name];
    gl.useProgram(program);
    gl.bindFramebuffer(gl.FRAMEBUFFER, target ? this.fbo : null);
    if (target) {
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, target, 0);
      if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) throw Error(`Incomplete ${name} framebuffer`);
    }
    gl.viewport(0, 0, width, height);
    Object.entries(textures).forEach(([key, texture], unit) => {
      gl.activeTexture(gl.TEXTURE0 + unit);
      gl.bindTexture(gl.TEXTURE_2D, texture);
      const sampler = name === 'off' ? key : `SPIRV_Cross_Combined${key}SPIRV_Cross_DummySampler`;
      gl.uniform1i(gl.getUniformLocation(program, sampler), unit);
    });
    if (name === 'off') {
      for (const [key, values] of Object.entries(uniforms)) this.uniform(program, key, ...values);
    } else {
      const { buffer, data, fields } = this.blocks[name];
      data.fill(0);
      for (const [key, values] of Object.entries(uniforms)) {
        if (fields[key] !== undefined) data.set(values, fields[key]);
      }
      gl.bindBuffer(gl.UNIFORM_BUFFER, buffer);
      gl.bufferData(gl.UNIFORM_BUFFER, data, gl.DYNAMIC_DRAW);
      gl.bindBufferBase(gl.UNIFORM_BUFFER, 0, buffer);
    }
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    if (gl.getError() !== gl.NO_ERROR) throw Error(`WebGL error in ${name}`);
  }

  update(bytes, width, height, params) {
    const gl = this.gl;
    if (width !== this.width || height !== this.height) {
      this.width = width;
      this.height = height;
      this.history = 1;
      this.textures.forEach((texture, i) => {
        gl.bindTexture(gl.TEXTURE_2D, texture);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.texImage2D(gl.TEXTURE_2D, 0, i ? gl.RGBA16F : gl.RGBA8, width, height, 0, gl.RGBA, i ? gl.HALF_FLOAT : gl.UNSIGNED_BYTE, null);
      });
    }
    this.params = params;
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.textures[0]);
    gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, bytes);
    const next = this.history === 1 ? 2 : 1;
    this.pass('afterglow', this.textures[next], {
      frame0: this.textures[0], frame1: this.textures[0], history: this.textures[this.history],
    }, { gamma: [2.2], interlaced: [0], mono: [params[19]], decay: [params[16]], decay_g: [params[17]], decay_b: [params[18]] }, width, height);
    this.history = next;
    if (params[10] > 0) {
      for (let i = 0; i < 2; i++) {
        this.pass(i ? 'glow_v' : 'glow_h', this.textures[3 + i], { [i ? 'glow' : 'history']: this.textures[i ? 3 : this.history] }, {
          frame: [width, height],
        }, width, height);
      }
    }
  }

  draw() {
    if (!this.width) return;
    const { width, height } = this.canvas;
    if (!this.enabled) {
      this.pass('off', null, { frame0: this.textures[0] }, { size: [width, height] }, width, height);
      return;
    }
    const p = this.params;
    const uniforms = {
      rect: [0, 0, width, height], bg: [0, 0, 0, 1], frame: [this.width, this.height],
      flip: [0, 0], view_height: [height], gamma: [2.2], sharpness: [Math.max(1, width / this.width * 0.5)],
      tint: p.slice(13, 16),
    };
    ['curvature', 'corner', 'scanlines', 'beam_dark', 'beam_bright', 'mask_type', 'mask_size',
      'mask_dark', 'mask_light', 'mask_spill', 'halation', 'vignette', 'convergence']
      .forEach((name, i) => { uniforms[name] = [p[i]]; });
    this.pass('screen', null, { history: this.textures[this.history], glow: this.textures[4] }, uniforms, width, height);
  }

  pixels() {
    this.draw();
    const bytes = new Uint8Array(this.canvas.width * this.canvas.height * 4);
    this.gl.readPixels(0, 0, this.canvas.width, this.canvas.height, this.gl.RGBA, this.gl.UNSIGNED_BYTE, bytes);
    return bytes;
  }
}
