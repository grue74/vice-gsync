import { readFileSync } from 'node:fs';
import { runInNewContext } from 'node:vm';
import { test } from 'node:test';
import assert from 'node:assert/strict';

const shell = readFileSync(new URL('../shell.js', import.meta.url), 'utf8');
const begin = shell.indexOf('function animate(time) {');
const end = shell.indexOf('\nrequestAnimationFrame(animate);', begin);
assert.ok(begin >= 0 && end > begin);
let animate = shell.slice(begin, end);
if (process.env.VICE_WASM_PACING_MUTANT === '1') {
  assert.ok(animate.includes('nominal / displayPeriod >= 2.2'));
  animate = animate.replace('nominal / displayPeriod >= 2.2', 'false');
}

function simulate(hz, mode) {
  const nominal = 1000 / 50.125;
  const state = {
    initialized: true, paused: false, previousRAF: undefined, displayPeriod: 1000 / 60,
    nominal, pending: { due: 0, resolve() {} }, repeats: 0, lastPresent: -Infinity,
    lastNewDue: undefined,
    stats: { frames: 0, presents: [], displayIntervals: [] }, latest: [], params: [],
    element: id => id === 'warp' ? { checked: false } : id === 'pacing' ? { checked: true } : { value: String(mode) },
    requestAnimationFrame() {}, renderer: { update() {}, draw() {} }, refreshParams() {},
    boundPush: (list, value) => list.push(value),
    present(time, repeat) {
      state.stats.presents.push({ time, repeat });
      state.lastPresent = time;
      if (!repeat) state.pending.resolve = () => {
        state.pending = { due: state.stats.frames * nominal, resolve() {} };
      };
    },
  };
  runInNewContext(`${animate}\nthis.step = animate;`, state);
  for (let tick = 0; tick < hz * 5; tick++) state.step(tick * 1000 / hz);
  return state.stats;
}

for (const hz of [60, 110, 120, 144]) {
  test(`automatic doubling at ${hz} Hz uses the measured callback budget`, () => {
    const stats = simulate(hz, 1);
    const repeats = stats.presents.filter(present => present.repeat).length;
    assert.ok(Math.abs(stats.frames - 5 * 50.125) < 2, 'new content retains PAL speed');
    if (hz >= 120) assert.ok(repeats > stats.frames * 0.9, 'automatic doubling repeats each frame when the display has capacity');
    else assert.equal(repeats, 0, 'automatic doubling stays off below the display-rate threshold');
  });
}

test('forced doubling uses spare callbacks without starving new content', () => {
  const stats = simulate(60, 2);
  assert.ok(stats.presents.some(present => present.repeat));
  assert.ok(Math.abs(stats.frames - 5 * 50.125) < 2);
});

test('forced doubling with no spare callbacks preserves new content', () => {
  const stats = simulate(50, 2);
  assert.equal(stats.frames, 250);
  assert.equal(stats.presents.filter(present => present.repeat).length, 0);
});

test('doubling off never repeats even with spare callbacks', () => {
  assert.equal(simulate(144, 0).presents.filter(present => present.repeat).length, 0);
});
