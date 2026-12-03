import { cpSync, mkdirSync, existsSync, readFileSync, writeFileSync, statSync, chmodSync, rmSync } from 'node:fs';
import { resolve, join, dirname } from 'node:path';
import { execFileSync } from 'node:child_process';
import { generateShaders } from './shaders.mjs';

process.chdir(import.meta.dirname);
if (process.argv.includes('--clean')) {
  for (const path of ['.build', 'dist']) rmSync(path, { recursive: true, force: true });
  process.exit(0);
}
mkdirSync('dist', { recursive: true });
cpSync('index.html', 'dist/index.html');
cpSync('shell.js', 'dist/shell.js');
cpSync('renderer.js', 'dist/renderer.js');
generateShaders();
if (process.argv.includes('--shell')) process.exit(0);
const source = resolve('.build/source');
const build = resolve('.build/obj');
const sdk = resolve('.tools/emsdk');
const em = join(sdk, 'upstream/emscripten');
const env = { ...process.env, PATH: `${em}:${resolve('.tools/node/bin')}:${process.env.PATH}`, EMSDK: sdk,
  CC: join(em, 'emcc'), CXX: join(em, 'em++'), AR: join(em, 'emar'), RANLIB: join(em, 'emranlib'),
  NM: join(sdk, 'upstream/bin/llvm-nm'), LD: join(em, 'emcc'),
  EM_CONFIG: join(sdk, '.emscripten'), EM_CACHE: resolve('.tools/em-cache'),
  CPPFLAGS: '', LDFLAGS: '-sUSE_ZLIB=1',
  PKG_CONFIG_LIBDIR: resolve('.tools/empty-pkgconfig') };
const run = (command, args, cwd) => execFileSync(command, args, { cwd, env, stdio: 'inherit' });
const stage = (name, bytes, mode = 0o644) => {
  const file = join(source, name);
  if (existsSync(file) && readFileSync(file).equals(Buffer.from(bytes))) {
    chmodSync(file, mode);
    return;
  }
  mkdirSync(dirname(file), { recursive: true });
  writeFileSync(file, bytes);
  chmodSync(file, mode);
};
mkdirSync('.build', { recursive: true });
const files = execFileSync('git', ['ls-files', '-z', 'vice'], { cwd: '..', encoding: 'utf8' }).split('\0').filter(Boolean);
for (const path of files) {
  const name = path.slice('vice/'.length);
  let bytes = readFileSync(join('..', path));
  if (name === 'src/arch/headless/video.c') bytes = readFileSync('video.c');
  if (name === 'src/arch/shared/sounddrv/sounddummy.c') bytes = readFileSync('audio.c');
  if (name === 'src/arch/headless/vsyncarch.c') {
    bytes = Buffer.from(bytes.toString().replace('void vsyncarch_postsync(void)\n{',
      'extern void wasm_end_frame(void);\nvoid vsyncarch_postsync(void)\n{\n    wasm_end_frame();'));
  }
  if (name === 'src/video/video-resources.c') {
    bytes = Buffer.from(bytes.toString()
      .replaceAll('defined(HAVE_HWSCALE)', 'defined(__EMSCRIPTEN__) || defined(HAVE_HWSCALE)')
      .replace('#include "ui.h"', '#include "ui.h"\n#include "ui-video.h"'));
  }
  if (/FilterModelConfig(6581|8580)\.cpp$/.test(name)) {
    bytes = Buffer.from(bytes.toString()
      .replace(/(?:sidThread|std::thread) \w+\((filter\w+)\);/g, '$1();')
      .replace(/^\s*\w+\.join\(\);/gm, ''));
  }
  if (name === 'src/sound.c') {
    bytes = Buffer.from(bytes.toString().replace('"dummy", "Dummy sound output (no sound)"', '"webaudio", "WebAudio output"'));
  }
  stage(name, bytes, statSync(join('..', path)).mode & 0o777);
}
stage('src/arch/headless/ui-video.h', readFileSync('ui-video.h'));
if (!existsSync(join(source, 'configure'))) run('sh', ['autogen.sh'], source);
mkdirSync(build, { recursive: true });
const preload = ['C64', 'DRIVES', 'PRINTER'].map(name => `--preload-file ${source}/data/${name}@/vice/${name}`).join(' ');
const flags = `-O2 -g0 -sUSE_ZLIB=1 -sASYNCIFY -sASYNCIFY_STACK_SIZE=1048576 -sSTACK_SIZE=2097152 -sALLOW_MEMORY_GROWTH=1 -sFORCE_FILESYSTEM=1 -sMODULARIZE=1 -sEXPORT_NAME=createVice -sEXPORTED_RUNTIME_METHODS=ccall,FS,callMain -sINVOKE_RUN=0 ${preload}`;
if (!existsSync(join(build, 'Makefile'))) {
  run(join(em, 'emconfigure'), [join(source, 'configure'), '--host=wasm32-unknown-emscripten',
    '--enable-headlessui', '--enable-x64', '--disable-arch', '--disable-realdevice', '--disable-rs232',
    '--disable-ipv6', '--disable-hardsid', '--disable-hardsidusb', '--disable-openmp',
    '--without-alsa', '--without-pulse', '--without-sun', '--without-png', '--without-libcurl',
    '--without-libusb', '--without-portaudio', '--disable-html-docs', '--without-resid',
    'CFLAGS=-O2 -std=gnu11 -sUSE_ZLIB=1', 'CXXFLAGS=-O2 -sUSE_ZLIB=1'], build);
}
run('make', ['-s', '-j4', '-C', 'src', `LDFLAGS=${flags}`], build);
for (const target of ['x64sc', 'x64']) {
  cpSync(join(build, 'src', target), resolve(`dist/${target}.js`));
  for (const suffix of ['wasm', 'data']) cpSync(join(build, 'src', `${target}.${suffix}`), resolve(`dist/${target}.${suffix}`));
}
