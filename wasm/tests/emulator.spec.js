import { test, expect } from '@playwright/test';

const target = process.env.VICE_WASM_EMULATOR || 'x64';
if (!['x64', 'x64sc'].includes(target)) throw Error('Unknown test emulator');
test(`${target}: ROM boot, CRT pixels, pacing, PRG and WebAudio`, async ({ page }, testInfo) => {
    await page.addInitScript(() => {
      const edges = new Map();
      window.audioGraph = { destinationConnected: false };
      const connect = AudioNode.prototype.connect;
      AudioNode.prototype.connect = function (target, ...args) {
        const result = connect.call(this, target, ...args);
        if (!edges.has(this)) edges.set(this, new Set());
        edges.get(this).add(target);
        return result;
      };
      const disconnect = AudioNode.prototype.disconnect;
      AudioNode.prototype.disconnect = function (...args) {
        const result = disconnect.apply(this, args);
        if (args.length === 0 || typeof args[0] === 'number') edges.delete(this);
        else edges.get(this)?.delete(args[0]);
        return result;
      };
      const read = AnalyserNode.prototype.getFloatTimeDomainData;
      AnalyserNode.prototype.getFloatTimeDomainData = function (...args) {
        const result = read.apply(this, args);
        window.audioGraph.destinationConnected = edges.get(this)?.has(this.context.destination) === true;
        return result;
      };
    });
    if (process.env.VICE_WASM_MUTANT === 'tap-dest') {
      await page.route('**/shell.js', async route => {
        const response = await route.fetch();
        const source = await response.text();
        const original = 'audioTap.connect(audioContext.destination);';
        expect(source).toContain(original);
        await route.fulfill({ response, body: source.replace(original, '') });
      });
    }
    if (process.env.VICE_WASM_MUTANT === 'disconnect') {
      await page.route('**/shell.js', async route => {
        const response = await route.fetch();
        const source = await response.text();
        expect(source).toContain('source.connect(');
        await route.fulfill({ response, body: source.replace(/source\.connect\([^)]*\);/, '$& source.disconnect();') });
      });
    }
    if (process.env.VICE_WASM_MUTANT === 'glow') {
      await page.route('**/renderer.js', async route => {
        const response = await route.fetch();
        const source = await response.text();
        const original = 'if (params[10] > 0)';
        expect(source).toContain(original);
        await route.fulfill({ response, body: source.replace(original, 'if (false)') });
      });
    }
    if (process.env.VICE_WASM_MUTANT === 'audio') {
      await page.route('**/shell.js', async route => {
        const response = await route.fetch();
        const source = await response.text();
        const original = 'data[i] = samples[i * channels + channel] / 32768;';
        expect(source).toContain(original);
        await route.fulfill({ response, body: source.replace(original, 'data[i] = 0;') });
      });
    }
    if (process.env.VICE_WASM_MUTANT === '1') {
      await page.route('**/renderer.js', async route => {
        const response = await route.fetch();
        const source = await response.text();
        const original = 'uniforms[name] = [p[i]];';
        expect(source).toContain(original);
        await route.fulfill({ response, body: source.replace(original, "uniforms[name] = [name === 'scanlines' ? 0.6 : p[i]];") });
      });
    }
    page.on('pageerror', error => console.error(error));
    page.on('console', message => { if (message.type() === 'error') console.error(message.text()); });
    await page.goto(`/?emulator=${target}&warp=1`);
    await Promise.race([
      expect.poll(() => page.evaluate(() => window.vice?.screenText()), { timeout: 80000 }).toContain('READY.'),
      page.waitForEvent('pageerror').then(error => { throw error; }),
    ]);
    await expect(page.locator('#warp')).toBeChecked();
    expect(await page.evaluate(() => vice.stats.warpFrames)).toBeGreaterThan(0);
    await page.locator('#warp').uncheck();
    await expect.poll(() => page.evaluate(() => vice.stats.frames)).toBeGreaterThan(0);
    await expect(page.locator('canvas')).toBeVisible();
    expect(await page.evaluate(() => !!document.querySelector('canvas').getContext('webgl2'))).toBe(true);
    await page.getByRole('button', { name: 'Pause', exact: true }).click();
    const crt = await page.evaluate(() => vice.capture());
    await testInfo.attach('crt-on', { body: await page.locator('canvas').screenshot(), contentType: 'image/png' });
    await page.locator('#shader').uncheck();
    const plain = await page.evaluate(() => vice.capture());
    await testInfo.attach('crt-off', { body: await page.locator('canvas').screenshot(), contentType: 'image/png' });
    const changed = (a, b) => a.reduce((count, value, i) => count + (Math.abs(value - b[i]) > 3), 0) / a.length;
    expect(changed(crt, plain)).toBeGreaterThan(0.03);
    await page.locator('#shader').check();
    await page.locator('details').evaluate(element => { element.open = true; });
    await page.locator('#param-Scanlines').fill('0');
    const noScanlines = await page.evaluate(() => vice.capture());
    await page.locator('#param-Scanlines').fill('100');
    const scanlines = await page.evaluate(() => vice.capture());
    expect(changed(noScanlines, scanlines), 'scanline parameter changes pixels').toBeGreaterThan(0.03);
    await page.locator('#param-Scanlines').fill('60');
    await page.locator('#param-Halation').fill('0');
    const noGlow = await page.evaluate(() => vice.capture());
    await page.locator('#param-Halation').fill('100');
    const glow = await page.evaluate(() => vice.capture());
    expect(changed(noGlow, glow), 'halation enables the glow passes').toBeGreaterThan(0.01);
    const size = await page.locator('canvas').evaluate(canvas => ({ width: canvas.width, height: canvas.height }));
    const uniformRegionBrightness = pixels => {
      let sum = 0;
      for (let y = Math.floor(size.height * 0.3); y < size.height * 0.6; y++) {
        for (let x = Math.floor(size.width * 0.3); x < size.width * 0.7; x++) {
          const offset = (y * size.width + x) * 4;
          sum += pixels[offset] + pixels[offset + 1] + pixels[offset + 2];
        }
      }
      return sum;
    };
    const glowBrightness = uniformRegionBrightness(glow) / uniformRegionBrightness(noGlow);
    console.log(JSON.stringify({ glowBrightness }));
    expect(glowBrightness, 'normalized glow preserves uniform-region brightness').toBeGreaterThan(0.9);
    await page.locator('#param-Halation').fill('0');
    await page.locator('details').evaluate(element => { element.open = false; });
    await page.locator('#doubling').selectOption('2');
    await page.getByRole('button', { name: 'Resume', exact: true }).click();
    await page.waitForTimeout(1000);
    await page.evaluate(() => { vice.stats.presents.length = 0; vice.stats.displayIntervals.length = 0; });
    await page.waitForTimeout(4000);
    const cadence = await page.evaluate(() => ({ presents: vice.stats.presents, display: vice.stats.displayIntervals }));
    const newFrames = cadence.presents.filter(present => !present.repeat);
    const intervals = newFrames.slice(1).map((present, i) => present.time - newFrames[i].time);
    const mean = intervals.reduce((a, b) => a + b, 0) / intervals.length;
    const display = [...cadence.display].sort((a, b) => a - b)[Math.floor(cadence.display.length / 2)];
    const p95Error = intervals.map(value => Math.abs(value - 1000 / 50.125)).sort((a, b) => a - b)[Math.floor(intervals.length * 0.95)];
    console.log(JSON.stringify({ target, mean, display, p95Error, callbacks: cadence.display.length, newFrames: newFrames.length, repeats: cadence.presents.length - newFrames.length }));
    await testInfo.attach('cadence', { body: JSON.stringify({ mean, display, p95Error, ...cadence }), contentType: 'application/json' });
    expect(newFrames.length).toBeGreaterThan(150);
    expect(Math.abs(mean / (1000 / 50.125) - 1)).toBeLessThan(0.1);
    expect(p95Error).toBeLessThan(display * 1.5);
    await page.locator('#doubling').selectOption('0');
    await page.evaluate(() => { vice.stats.presents.length = 0; });
    await page.waitForTimeout(300);
    expect(await page.evaluate(() => vice.stats.presents.some(present => present.repeat))).toBe(false);
    await page.locator('#pacing').uncheck();
    await page.getByRole('button', { name: 'Pause', exact: true }).click();
    await page.waitForTimeout(100);
    const pausedAt = await page.evaluate(() => vice.stats.frames);
    await page.waitForTimeout(200);
    expect(await page.evaluate(() => vice.stats.frames)).toBe(pausedAt);
    await page.getByRole('button', { name: 'Resume', exact: true }).click();
    await expect.poll(() => page.evaluate(() => vice.stats.frames)).toBeGreaterThan(pausedAt);
    await page.locator('#pacing').check();

    const prg = Buffer.from([
      0x01, 0x08, 0x0b, 0x08, 0x0a, 0x00, 0x9e, 0x32, 0x30, 0x36, 0x31, 0x00, 0x00, 0x00,
      0xa9, 0x0f, 0x8d, 0x18, 0xd4, 0xa9, 0x20, 0x8d, 0x01, 0xd4,
      0xa9, 0xf0, 0x8d, 0x06, 0xd4, 0xa9, 0x11, 0x8d, 0x04, 0xd4,
      0xa9, 0x17, 0x8d, 0x00, 0x04, 0xee, 0x00, 0xc0, 0x4c, 0x21, 0x08,
    ]);
    await page.locator('#warp').check();
    await page.locator('#file').setInputFiles({ name: 'wasm.prg', mimeType: 'application/octet-stream', buffer: prg });
    await expect.poll(() => page.evaluate(() => vice.peek(1024)), { timeout: 30000 }).toBe(23);
    await page.locator('#warp').uncheck();
    const counter = await page.evaluate(() => vice.peek(0xc000));
    await expect.poll(() => page.evaluate(() => vice.peek(0xc000))).not.toBe(counter);
    await page.getByRole('button', { name: 'Enable audio', exact: true }).click();
    const energy = await page.evaluate(() => vice.stats.audioEnergy);
    await expect.poll(() => page.evaluate(() => vice.stats.audioEnergy)).toBeGreaterThan(energy);
    expect(await page.evaluate(() => vice.audioState().state)).toBe('running');
    await expect.poll(() => page.evaluate(() => {
      audioGraph.destinationConnected = false;
      const samples = vice.audioOutput();
      return {
        destinationConnected: audioGraph.destinationConnected,
        audible: samples.reduce((energy, sample) => energy + sample * sample, 0) > 0,
      };
    }), {
      message: 'nonzero PCM reaches the live WebAudio output',
    }).toEqual({ destinationConnected: true, audible: true });
});
