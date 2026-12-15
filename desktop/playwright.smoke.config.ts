import { defineConfig } from '@playwright/test';

// tests/smoke: a short walk through the packaged app on every system.
export default defineConfig({
  testDir: 'tests/smoke',
  timeout: 150_000,
  expect: { timeout: 30_000 },
  workers: 1,
  fullyParallel: false,
  reporter: [['list']],
  outputDir: 'test-results/smoke',
});
