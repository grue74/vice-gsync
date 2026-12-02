import { readFileSync, writeFileSync } from 'node:fs';

export function generateShaders() {
  const renderer = readFileSync(new URL('../vice/src/arch/gtk3/opengl_renderer.c', import.meta.url), 'utf8');
  const sources = {};
  for (const pass of ['vertex', 'afterglow', 'glow', 'screen']) {
    const body = renderer.match(new RegExp(`static const char crt_${pass}_source\\[\\] =([\\s\\S]*?);\n`))?.[1];
    if (!body) throw Error(`Missing native CRT ${pass} shader`);
    sources[pass] = [...body.replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/"(?:\\.|[^"\\])*"/g)]
      .map(match => JSON.parse(match[0])).join('')
      .replace('#version 150\n', '#version 300 es\nprecision highp float;\nprecision highp int;\n');
  }
  writeFileSync(new URL('dist/shaders.json', import.meta.url), JSON.stringify(sources));
}
