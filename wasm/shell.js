import { CRTRenderer } from './renderer.js';

const query = new URLSearchParams(location.search);
const target = query.get('emulator') || 'x64';
if (!['x64sc', 'x64'].includes(target)) throw Error('Unknown emulator');
const element = id => document.getElementById(id);
element('emulator').value = target;
element('warp').checked = query.get('warp') === '1';
element('emulator').onchange = event => { location.search = `?emulator=${event.target.value}`; };
const response = await fetch('shaders.json');
if (!response.ok) throw Error('Cannot load CRT shaders');
const renderer = new CRTRenderer(document.querySelector('canvas'), await response.json());
const script = document.createElement('script');
script.src = `${target}.js`;
await new Promise((resolve, reject) => { script.onload = resolve; script.onerror = reject; document.head.append(script); });

const controls = [
  ['Curved', 'Curved screen', [0, 1]], ['Curvature', 'Curvature'], ['Corner', 'Rounded corners'],
  ['Scanlines', 'Scanlines'], ['BeamWidth', 'Beam thickness'], ['BeamGrow', 'Bright beam widening'],
  ['Afterglow', 'Afterglow (ms)'], ['AfterglowColour', 'Afterglow colour'],
  ['MaskType', 'Phosphor mask', [0, 1, 2, 3]], ['Mask', 'Mask strength'],
  ['MaskSize', 'Mask size', [0, 2, 3, 4, 6]], ['Bloom', 'Mask bloom'],
  ['Halation', 'Halation'], ['Vignette', 'Vignette'], ['Convergence', 'Convergence'],
  ['Monitor', 'Monitor (colour / white / green / amber)', [0, 1, 2, 3]],
  ['PALEmulation', 'PAL emulation', [0, 1]],
];
let module, latest, params, pending, resume, paused = false, initialized = false;
let deadline, nominal = 1000 / 50, lastPresent = -Infinity, repeats = 0;
let lastNewDue;
let previousRAF, displayPeriod = 1000 / 60;
let audioContext, audioTap, audioUntil = 0;
const stats = { frames: 0, warpFrames: 0, presents: [], displayIntervals: [], audioSamples: 0, audioEnergy: 0, audioScheduled: 0 };
const boundPush = (array, value) => { array.push(value); if (array.length > 1024) array.shift(); };

function refreshParams() {
  module._wasm_crt_params(renderer.canvas.height, nominal);
}

function setParam(name, value) {
  if (module.ccall('wasm_resource', 'number', ['string', 'number'], [`VICIICRTShader${name}`, value]) < 0) {
    throw Error(`Invalid CRT parameter ${name}=${value}`);
  }
  const control = element(`param-${name}`);
  control.value = value;
  control.nextElementSibling.value = value;
  refreshParams();
  if (latest) renderer.update(...latest, params);
  renderer.draw();
}

for (const [name, title, values] of controls) {
  const label = document.createElement('label');
  label.append(document.createTextNode(title));
  const input = document.createElement(values ? 'select' : 'input');
  input.id = `param-${name}`;
  if (values) {
    for (const value of values) input.add(new Option(String(value), value));
  } else {
    input.type = 'range'; input.min = 0; input.max = 100; input.step = 1;
  }
  const output = document.createElement('output');
  input.oninput = () => setParam(name, Number(input.value));
  label.append(input, output);
  element('params').append(label);
}

function initializeControls() {
  for (const [name] of controls) {
    const value = module.ccall('wasm_get_resource', 'number', ['string'], [`VICIICRTShader${name}`]);
    if (value < 0) throw Error(`Missing CRT resource ${name}`);
    element(`param-${name}`).value = value;
    element(`param-${name}`).nextElementSibling.value = value;
  }
  for (const id of ['params', 'pause', 'file']) element(id).disabled = false;
  initialized = true;
}

function present(time, repeat) {
  renderer.draw();
  boundPush(stats.presents, { time, frame: stats.frames, repeat });
  lastPresent = time;
}

function animate(time) {
  requestAnimationFrame(animate);
  if (previousRAF !== undefined) {
    const interval = time - previousRAF;
    if (interval > 0 && interval < 100) {
      boundPush(stats.displayIntervals, interval);
      const sorted = [...stats.displayIntervals].slice(-60).sort((a, b) => a - b);
      displayPeriod = sorted[Math.floor(sorted.length / 2)];
    }
  }
  previousRAF = time;
  if (paused) return;
  if (initialized && element('warp').checked) {
    if (latest && time - lastPresent >= nominal) {
      refreshParams();
      renderer.update(...latest, params);
      renderer.draw();
      lastPresent = time;
    }
    return;
  }
  if (!element('pacing').checked) return;
  if (pending && time >= pending.due) {
    lastNewDue = pending.due;
    renderer.update(...latest, params);
    stats.frames++;
    repeats = 0;
    present(time, false);
    const resolve = pending.resolve;
    pending = undefined;
    resolve();
  } else {
    const mode = Number(element('doubling').value);
    const double = mode === 2 || (mode === 1 && nominal / displayPeriod >= 2.2);
    if (double && repeats === 0 && lastNewDue !== undefined && time >= lastNewDue + nominal / 2) {
      repeats++;
      present(time, true);
    }
  }
}
requestAnimationFrame(animate);

module = await window.createVice({
  print: text => { console.log(text); element('status').textContent = text; },
  printErr: text => console.error(text),
  onCRTParams: values => { params = values; },
  onVideo: (bytes, width, height) => { latest = [new Uint8Array(bytes), width, height]; },
  onFrame: async (hz, warp) => {
    if (paused) await new Promise(resolve => { resume = resolve; });
    nominal = 1000 / hz;
    if (!initialized) initializeControls();
    element('warp').checked = !!warp;
    if (element('warp').checked) {
      stats.warpFrames++;
      deadline = undefined;
      await new Promise(resolve => setTimeout(resolve, 0));
      return;
    }
    refreshParams();
    const now = performance.now();
    deadline = deadline === undefined || deadline < now - 100 ? now : deadline + nominal;
    if (element('pacing').checked) {
      await new Promise(resolve => { pending = { resolve, due: deadline }; });
    } else {
      await new Promise(resolve => setTimeout(resolve, Math.max(0, deadline - now)));
      if (latest) renderer.update(...latest, params);
      stats.frames++;
      present(performance.now(), false);
    }
  },
  onAudio: (samples, rate, channels) => {
    stats.audioSamples += samples.length;
    for (const sample of samples) stats.audioEnergy += Math.abs(sample);
    if (!audioContext || audioContext.state !== 'running') return;
    const length = samples.length / channels;
    const buffer = audioContext.createBuffer(channels, length, rate);
    for (let channel = 0; channel < channels; channel++) {
      const data = buffer.getChannelData(channel);
      for (let i = 0; i < length; i++) data[i] = samples[i * channels + channel] / 32768;
    }
    const source = audioContext.createBufferSource();
    source.buffer = buffer;
    source.connect(audioTap);
    if (audioUntil < audioContext.currentTime || audioUntil > audioContext.currentTime + 0.2) audioUntil = audioContext.currentTime + 0.025;
    source.start(audioUntil);
    audioUntil += length / rate;
    stats.audioScheduled += length;
  },
});

element('shader').onchange = () => { renderer.enabled = element('shader').checked; renderer.draw(); };
element('warp').onchange = () => {
  module._wasm_warp(Number(element('warp').checked));
  deadline = undefined;
  if (pending) { const resolve = pending.resolve; pending = undefined; resolve(); }
};
element('pause').onclick = () => {
  paused = !paused;
  element('pause').textContent = paused ? 'Resume' : 'Pause';
  deadline = undefined;
  if (!paused && resume) { resume(); resume = undefined; }
};
element('pacing').onchange = () => {
  deadline = undefined;
  if (pending) { const resolve = pending.resolve; pending = undefined; resolve(); }
};
element('audio').onclick = async () => {
  if (!audioContext) {
    audioContext = new AudioContext();
    audioTap = audioContext.createAnalyser();
    audioTap.connect(audioContext.destination);
  }
  await audioContext.resume();
  element('audio').textContent = 'Audio enabled';
};
element('file').onchange = async () => {
  const file = element('file').files[0];
  if (!file) return;
  if (!/\.(prg|d64)$/i.test(file.name)) throw Error('Choose a PRG or D64');
  const path = `/upload.${file.name.split('.').pop().toLowerCase()}`;
  module.FS.writeFile(path, new Uint8Array(await file.arrayBuffer()));
  if (module.ccall('wasm_load', 'number', ['string'], [path]) < 0) throw Error(`Cannot autostart ${file.name}`);
  deadline = undefined;
};
renderer.canvas.onkeydown = event => {
  const key = { Enter: '\r', Backspace: '\x14' }[event.key] || (event.key.length === 1 ? event.key.toUpperCase() : '');
  if (key) { event.preventDefault(); module.ccall('wasm_type', null, ['string'], [key]); }
};
window.vice = {
  screenText: () => Array.from({ length: 1000 }, (_, i) => {
    const c = module._wasm_peek(1024 + i) & 127;
    return String.fromCharCode(c < 32 ? c + 64 : c);
  }).join(''),
  peek: address => module._wasm_peek(address),
  capture: () => Array.from(renderer.pixels()),
  stats,
  audioState: () => ({ state: audioContext?.state, time: audioContext?.currentTime }),
  audioOutput: () => {
    const samples = new Float32Array(audioTap.fftSize);
    audioTap.getFloatTimeDomainData(samples);
    return Array.from(samples);
  },
};
module.FS.mkdirTree('/home/web_user/.local/state/vice');
module.callMain(['-console', '-directory', '/vice', '-sounddev', 'webaudio', '-VICIIfilter', '3',
  ...(element('warp').checked ? ['-warp'] : [])]);
