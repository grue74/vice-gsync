import { spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';

const pacing = spawnSync(process.execPath, ['--test', 'tests/pacing.mjs'], {
  cwd: import.meta.dirname,
  env: { ...process.env, VICE_WASM_PACING_MUTANT: '1' },
  encoding: 'utf8',
});
if (pacing.error) throw pacing.error;
if (pacing.status !== 1 || !pacing.stdout.includes('automatic doubling repeats each frame when the display has capacity')) {
  throw Error(`Automatic-doubling mutant escaped or failed outside its oracle:\n${pacing.stdout}\n${pacing.stderr}`);
}
console.log('Disabled automatic-doubling mutant killed by controlled callbacks.');

for (const [mutant, assertion, spec = 'emulator.spec.js'] of [
  ['reference', 'frame 0 maximum byte error', 'crt-reference.spec.js'],
  ['1', 'scanline parameter changes pixels'],
  ['audio', 'nonzero PCM reaches the live WebAudio output'],
  ['disconnect', 'nonzero PCM reaches the live WebAudio output'],
  ['tap-dest', 'nonzero PCM reaches the live WebAudio output'],
  ['glow', 'normalized glow preserves uniform-region brightness'],
]) {
  const build = spawnSync(process.execPath, ['build.mjs', '--shell'], { cwd: import.meta.dirname, stdio: 'inherit' });
  if (build.error) throw build.error;
  if (build.status !== 0) throw Error('Cannot rebuild dist before mutant');
  const result = spawnSync(process.execPath, ['node_modules/@playwright/test/cli.js', 'test', spec, '--reporter=json'], {
    cwd: import.meta.dirname,
    env: { ...process.env, VICE_WASM_MUTANT: mutant, VICE_WASM_EMULATOR: 'x64' },
    encoding: 'utf8',
    maxBuffer: 8 * 1024 * 1024,
  });
  mkdirSync(new URL('.build', import.meta.url), { recursive: true });
  writeFileSync(new URL(`.build/mutant-${mutant}.json`, import.meta.url), result.stdout);
  if (result.error) throw result.error;
  if (result.status !== 1) throw Error(`Mutant must fail the acceptance suite: exit ${result.status}\n${result.stderr}`);
  const report = JSON.parse(result.stdout);
  const specs = [];
  const visit = suite => { specs.push(...suite.specs); suite.suites?.forEach(visit); };
  report.suites.forEach(visit);
  if (specs.length !== 1 || specs.some(spec => !spec.tests.some(test => test.results.some(result =>
    result.status === 'failed' && result.errors.some(error => error.message.includes(assertion)))))) {
    throw Error(`Mutant failed outside '${assertion}'; inspect .build/mutant-${mutant}.json`);
  }
  console.log(`Mutant ${mutant} killed at '${assertion}'.`);
}
