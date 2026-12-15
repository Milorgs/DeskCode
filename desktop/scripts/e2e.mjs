#!/usr/bin/env node
// Runs the Playwright end-to-end tests inside a private headless Wayland
// compositor (weston), so no window opens on the desktop and the app never
// reaches the user's display, clipboard, input method or session bus.
// Everything else is isolated too: HOME and XDG directories live in a
// temporary root, and the model is tools/fake_model.py (no network, no keys).
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const desktop = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-e2e-'));
const runtime = path.join(root, 'runtime');
fs.mkdirSync(runtime, { mode: 0o700 });
const socket = 'wayland-deskcode-e2e';
const keep = process.env.DESK_E2E_KEEP === '1';

const westonLog = fs.openSync(path.join(root, 'weston.log'), 'w');
const weston = spawn(
  'weston',
  ['--backend=headless', '--renderer=pixman', `--socket=${socket}`, '--width=1440', '--height=960', '--idle-time=0', '--shell=kiosk', '--no-config'],
  {
    env: { PATH: process.env.PATH ?? '/usr/bin:/bin', HOME: root, XDG_RUNTIME_DIR: runtime },
    stdio: ['ignore', westonLog, westonLog],
  },
);

function cleanup(code) {
  weston.kill('SIGTERM');
  if (keep) console.log(`kept ${root}`);
  else fs.rmSync(root, { recursive: true, force: true });
  process.exit(code);
}

weston.on('error', (error) => {
  console.error(`weston could not start (${error.message}); install weston to run the end-to-end tests.`);
  cleanup(1);
});

const deadline = Date.now() + 10_000;
while (!fs.existsSync(path.join(runtime, socket))) {
  if (Date.now() > deadline || weston.exitCode !== null) {
    console.error('weston did not start:');
    console.error(fs.readFileSync(path.join(root, 'weston.log'), 'utf8'));
    cleanup(1);
  }
  await new Promise((resolve) => setTimeout(resolve, 50));
}

const args = ['playwright', 'test', ...process.argv.slice(2)];
const result = spawnSync('npx', args, {
  cwd: desktop,
  stdio: 'inherit',
  env: { ...process.env, DESK_E2E_ROOT: root, DESK_E2E_RUNTIME: runtime, DESK_E2E_WAYLAND: socket },
});
cleanup(result.status ?? 1);
