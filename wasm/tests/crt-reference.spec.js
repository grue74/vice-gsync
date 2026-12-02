import { test, expect } from '@playwright/test';
import { execFileSync } from 'node:child_process';

const revisions = { renderer: '730c15bfd1f71727dd441626e8ccdfb8c89093c3', native: '190f09653b0726135a6d6de583fd981bfa23fff5' };
const original = (revision, path) => execFileSync('git', ['show', `${revision}:${path}`], { encoding: 'utf8' });
const native = original(revisions.native, 'vice/src/arch/gtk3/opengl_renderer.c');
const sources = {};
for (const name of ['vertex', 'afterglow', 'glow', 'screen']) {
  const body = native.match(new RegExp(`static const char crt_${name}_source\\[\\] =([\\s\\S]*?);\n`))?.[1];
  if (!body) throw Error(`Missing reference ${name}`);
  sources[name] = [...body.replace(/\/\*[\s\S]*?\*\//g, '').matchAll(/"(?:\\.|[^"\\])*"/g)]
    .map(match => JSON.parse(match[0])).join('')
    .replace('#version 150\n', '#version 300 es\nprecision highp float;\nprecision highp int;\n');
}
const renderer = original(revisions.renderer, 'wasm/renderer.js');

test('generated CRT matches the pre-switch WASM fixed frames', async ({ page }, testInfo) => {
  if (process.env.VICE_WASM_MUTANT === 'reference') {
    await page.route('**/renderer.js', async route => {
      const response = await route.fetch();
      const source = await response.text();
      const original = "this.pass('screen',";
      expect(source).toContain(original);
      await route.fulfill({ response, body: source.replace(original, `uniforms.vignette = [0]; ${original}`) });
    });
  }
  await page.route('**/crt-reference.html', route => route.fulfill({ contentType: 'text/html', body: '<!doctype html><title>CRT comparison</title>' }));
  await page.goto('/crt-reference.html');
  const comparisons = await page.evaluate(async ({ renderer, sources }) => {
    const { CRTRenderer: Reference } = await import(URL.createObjectURL(new Blob([renderer], { type: 'text/javascript' })));
    const { CRTRenderer } = await import('/renderer.js');
    const generated = await (await fetch('/shaders.json')).json();
    const make = (Type, shaders) => {
      const canvas = document.createElement('canvas');
      canvas.width = 512; canvas.height = 384;
      return new Type(canvas, shaders);
    };
    const before = make(Reference, sources);
    const after = make(CRTRenderer, generated);
    const width = 64, height = 48;
    const bytes = new Uint8Array(width * height * 4);
    const results = [];
    for (let frame = 0; frame < 4; frame++) {
      for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
        const i = (y * width + x) * 4;
        bytes.set([(x * 7 + frame * 31) % 256, (y * 11 + frame * 17) % 256, ((x ^ y) * 13) % 256, 255], i);
      }
      const params = [0.08, 0.1, 0.6, 0.3, 0.65, frame, 3, 0.7, 1.3, 0.2, frame ? 0.25 : 0, 0.3, 0.4, 1, 0.9, 0.8, 0.3, 0.2, 0.1, frame === 3 ? 1 : 0];
      before.update(bytes, width, height, params);
      after.update(bytes, width, height, params);
      const a = before.pixels(), b = after.pixels();
      let max = 0, sum = 0, lit = 0;
      for (let i = 0; i < a.length; i++) if (i % 4 !== 3) {
        const delta = Math.abs(a[i] - b[i]);
        max = Math.max(max, delta); sum += delta; lit += a[i];
      }
      results.push({ frame, max, mean: sum / (a.length * 3 / 4), lit });
    }
    return results;
  }, { renderer, sources });
  console.log(JSON.stringify({ fixedFrames: comparisons }));
  await testInfo.attach('fixed-frame-comparison', { body: JSON.stringify({ revisions, maxTolerance: 3, meanTolerance: 0.25, comparisons }), contentType: 'application/json' });
  for (const result of comparisons) {
    expect(result.lit).toBeGreaterThan(0);
    expect(result.max, `frame ${result.frame} maximum byte error`).toBeLessThanOrEqual(3);
    expect(result.mean, `frame ${result.frame} mean byte error`).toBeLessThanOrEqual(0.25);
  }
});
