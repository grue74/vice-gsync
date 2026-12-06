import { defineConfig } from '@playwright/test';
import { resolve } from 'node:path';

const evidence = process.env.VICE_WASM_EVIDENCE;
const baseURL = `http://127.0.0.1:${process.env.VICE_WASM_PORT || 8765}`;

export default defineConfig({
  testDir: './tests',
  outputDir: evidence || './test-results',
  reporter: [['list'], ['json', { outputFile: resolve(evidence || '.build', 'acceptance.json') }]],
  timeout: 90000,
  workers: 1,
  use: { headless: true, baseURL },
  webServer: {
    command: `${process.execPath} server.mjs`,
    url: baseURL,
    reuseExistingServer: false,
  },
});
