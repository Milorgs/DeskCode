// The same short walk on Linux, macOS and Windows, with the packaged app and
// the engine inside it: first run, the guide, a reply, an approved edit, a
// discussion, the terminal. The full suite (tests/e2e) runs on Linux, where a
// private compositor keeps it off the desktop.
//
//   DESK_E2E_APP=<the app's executable> npx playwright test -c playwright.smoke.config.ts
import { _electron as electron, expect, test, type ElectronApplication, type Page } from '@playwright/test';
import { spawn, type ChildProcess } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

const desktop = path.resolve(__dirname, '..', '..');
const repo = path.resolve(desktop, '..');
const root = fs.realpathSync.native(fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-smoke-')));
const shots = process.env.DESK_E2E_SHOTS ?? path.join(root, 'shots');
const executable = process.env.DESK_E2E_APP;
const windows = process.platform === 'win32';
const mac = process.platform === 'darwin';
const command = mac ? 'Meta' : 'Control';
const work = path.join(root, 'my project');

let model: ChildProcess;
let modelUrl = '';
let app: ElectronApplication;
let page: Page;

const get = (id: string) => page.getByTestId(id);

async function shot(name: string): Promise<void> {
  await page.screenshot({ path: path.join(shots, `${process.platform}-${name}.png`), animations: 'disabled' }).catch((error: Error) => console.warn(`no picture of ${name}: ${error.message.split('\n')[0]}`));
}

function environment(): Record<string, string> {
  const env: Record<string, string> = {};
  // Windows programs do not start without SystemRoot and friends.
  for (const [key, value] of Object.entries(process.env)) if (value !== undefined && !/^(DESK_|GITHUB_|ACTIONS_|RUNNER_|npm_)/i.test(key)) env[key] = value;
  const home = path.join(root, 'home');
  return {
    ...env,
    HOME: home,
    USERPROFILE: home,
    APPDATA: path.join(home, 'AppData', 'Roaming'),
    LOCALAPPDATA: path.join(home, 'AppData', 'Local'),
    XDG_CONFIG_HOME: path.join(home, '.config'),
    XDG_STATE_HOME: path.join(home, '.state'),
    XDG_CACHE_HOME: path.join(home, '.cache'),
    XDG_DATA_HOME: path.join(home, '.local', 'share'),
    DESK_DESKTOP_E2E: '1',
  };
}

/** The app's own settings. Told on the command line: macOS and Windows ask the system for this folder, not the environment. */
const data = path.join(root, 'user data');

test.describe.configure({ mode: 'serial' });

test.beforeAll(async () => {
  for (const dir of [shots, work, data, path.join(root, 'home', 'AppData', 'Local')]) fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(path.join(work, 'README.md'), '# Demo\n\ngreet() helper\n');
  fs.writeFileSync(path.join(data, 'settings.json'), JSON.stringify({ workspaces: [work], lastWorkspace: work, language: 'zh', theme: 'light' }));
  const portFile = path.join(root, 'model.port');
  model = spawn(windows ? 'python' : 'python3', ['-I', path.join(repo, 'tools', 'fake_model.py'), portFile], { stdio: 'inherit' });
  await expect.poll(() => fs.existsSync(portFile) && fs.readFileSync(portFile, 'utf8').trim(), { timeout: 60_000 }).toBeTruthy();
  modelUrl = `http://127.0.0.1:${fs.readFileSync(portFile, 'utf8').trim()}/v1`;
  app = await electron.launch({
    ...(executable ? { executablePath: executable } : {}),
    args: [...(executable ? [] : [desktop]), '--lang=zh-CN', `--user-data-dir=${data}`, ...(process.env.DESK_E2E_WAYLAND ? ['--ozone-platform=wayland', ...(fs.existsSync('/dev/dri') ? [] : ['--disable-gpu'])] : [])],
    env: { ...environment(), ...(process.env.DESK_E2E_WAYLAND ? { XDG_RUNTIME_DIR: process.env.DESK_E2E_RUNTIME ?? '', WAYLAND_DISPLAY: process.env.DESK_E2E_WAYLAND } : {}) },
    timeout: 90_000,
    colorScheme: null,
  });
  app.process().stderr?.on('data', (chunk: Buffer) => fs.appendFileSync(path.join(shots, `${process.platform}-electron.log`), chunk));
  page = await app.firstWindow();
  await page.setViewportSize({ width: 1280, height: 800 }).catch(() => undefined);
});

test.afterEach(async ({}, info) => {
  if (info.status !== info.expectedStatus) await page?.screenshot({ path: path.join(shots, `${process.platform}-failed.png`) }).catch(() => undefined);
});

test.afterAll(async () => {
  await app?.close().catch(() => undefined);
  model?.kill();
  fs.rmSync(root, { recursive: true, force: true, maxRetries: 5 });
});

test('starts with the engine it ships and sets up a model', async () => {
  await expect(get('daemon-dot')).toHaveAttribute('data-state', 'ready', { timeout: 60_000 });
  if (executable) {
    const status = await page.evaluate(() => (globalThis as unknown as { desk: { daemonStatus(): Promise<{ source?: string }> } }).desk.daemonStatus());
    expect(status.source).toBe('bundled');
  }
  const form = get('onboarding').getByTestId('provider-form');
  await form.getByTestId('form-name').fill('fake');
  await form.getByTestId('form-base-url').fill(modelUrl);
  await form.getByTestId('form-api-key').fill('smoke-not-a-real-key');
  await form.getByTestId('form-model').fill('fake-model');
  await form.getByTestId('form-save').click();
  await expect(get('draft')).toBeVisible();
  await expect(get('start-prompt')).toContainText('my project');
});

test('points out the first steps once', async () => {
  const tour = get('tour');
  for (const step of ['composer', 'discuss', 'mode', 'members', 'account']) {
    await expect(tour).toHaveAttribute('data-step', step);
    // Let the pointer arrive before the picture.
    await page.waitForTimeout(650);
    await shot(`tour-${step}`);
    await page.keyboard.press('Enter');
  }
  await expect(tour).toHaveCount(0);
  await expect.poll(() => JSON.parse(fs.readFileSync(path.join(data, 'settings.json'), 'utf8')).tourSeen).toBe(true);
});

test('answers, edits after asking, and knows the files', async () => {
  const input = get('composer-input');
  await input.fill('markdown 介绍一下项目');
  await input.press('Enter');
  await expect(get('assistant-message').last()).toContainText('make -j8');
  await expect(get('turn-footer')).toHaveCount(1);
  await input.fill('edit 写一个 demo.py');
  await input.press('Enter');
  await expect(get('approval')).toBeVisible();
  await shot('approval');
  await get('approve-allow').click();
  await expect(get('turn-footer')).toHaveCount(2);
  expect(fs.readFileSync(path.join(work, 'demo.py'), 'utf8')).toContain('def greet');
  await expect(get('turn-changes')).toContainText('1 个文件');
  await page.keyboard.press(`${command}+Shift+G`);
  await expect(get('change-row')).toHaveCount(1);
  await get('drawer-close').click();
});

test('lets several AIs discuss', async () => {
  await get('discuss').click();
  for (const name of ['架构师', '产品']) await page.locator(`[data-testid="seat-candidate"][data-member="${name}"]`).click();
  await expect(get('table').getByTestId('seat')).toHaveCount(3);
  await get('composer-input').fill('下一步先做什么？');
  await get('composer-input').press('Enter');
  await expect(get('discussion')).toHaveAttribute('data-status', 'done', { timeout: 60_000 });
  await expect(get('discussion').getByTestId('statement')).toHaveCount(6);
  // One folder is one workspace, however the system writes its path.
  await expect(get('workspace')).toHaveCount(1);
  await shot('discussion');
});

test('runs a shell in the project', async () => {
  await get('open-terminal').click();
  await expect(get('terminal-panel')).toHaveAttribute('data-state', 'running', { timeout: 30_000 });
  // The conversation keeps showing its end beside the panel.
  await expect(get('scroll-bottom')).toHaveCount(0);
  await get('terminal').click();
  await page.keyboard.type(`echo deskcode-${'smoke'}`);
  await page.keyboard.press('Enter');
  await expect(get('terminal').locator('.xterm-rows')).toContainText('deskcode-smoke', { timeout: 30_000 });
  await shot('terminal');
  await get('drawer-close').click();
});

test('shows its shortcuts the way this system writes them', async () => {
  await get('account').click();
  await expect(get('account-quit')).toContainText(mac ? '⌘Q' : 'Ctrl+Q');
  await shot('menu');
  await page.keyboard.press('Escape');
  await page.keyboard.press(`${command}+K`);
  await expect(get('palette')).toBeVisible();
  await page.keyboard.press('Escape');
});
