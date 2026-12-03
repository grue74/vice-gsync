import { readFileSync, writeFileSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

export function generateShaders() {
  const directory = new URL('../vice/data/Metal/', import.meta.url);
  const manifest = JSON.parse(readFileSync(new URL('generated/manifest.json', directory), 'utf8'));
  execFileSync('python3', [fileURLToPath(new URL('verify.py', directory))], { stdio: 'inherit' });
  const sources = {};
  for (const [pass, entry] of Object.entries({ vertex: 'vs_main', afterglow: 'ps_afterglow', glow_h: 'ps_glow_h', glow_v: 'ps_glow_v', screen: 'ps_screen' })) {
    const name = `${entry}.es.glsl`;
    if (!manifest.files[name]) throw Error(`Missing CRT shader manifest entry: ${name}`);
    sources[pass] = readFileSync(new URL(`generated/${name}`, directory), 'utf8');
  }
  writeFileSync(new URL('dist/shaders.json', import.meta.url), JSON.stringify(sources));
}
