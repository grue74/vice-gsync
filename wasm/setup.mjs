import { existsSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { resolve } from 'node:path';

process.chdir(import.meta.dirname);
if (process.version !== 'v26.14.0') throw Error('Run make setup with the pinned local Node');
if (!existsSync('.tools/emsdk/emsdk')) {
  execFileSync('git', ['clone', '--depth', '1', '--branch', '7.0.1', 'https://github.com/emscripten-core/emsdk.git', '.tools/emsdk'], { stdio: 'inherit' });
}
const sdk = resolve('.tools/emsdk');
const env = { ...process.env, EMSDK: sdk, EMSDK_PYTHON: 'python3', EM_CACHE: resolve('.tools/em-cache') };
execFileSync('git', ['fetch', '--depth', '1', 'origin', 'tag', '7.0.1'], { cwd: sdk, stdio: 'inherit' });
execFileSync('git', ['checkout', '--detach', '7.0.1'], { cwd: sdk, stdio: 'inherit' });
execFileSync(`${sdk}/emsdk`, ['install', '7.0.1'], { env, stdio: 'inherit' });
execFileSync(`${sdk}/emsdk`, ['activate', '7.0.1', '--embedded'], { env, stdio: 'inherit' });
