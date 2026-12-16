// End to end: Electron + desk serve + tools/fake_model.py, inside the
// headless compositor that scripts/e2e.mjs starts. Run with `npm run e2e`.
import { _electron as electron, expect, test, type ElectronApplication, type Page } from '@playwright/test';
import { spawn, spawnSync, type ChildProcess } from 'node:child_process';
import fs from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';

const desktop = path.resolve(__dirname, '..', '..');
const repo = path.resolve(desktop, '..');
const root = process.env.DESK_E2E_ROOT ?? fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-e2e-'));
const dirs = {
  home: path.join(root, 'home'),
  config: path.join(root, 'config'),
  state: path.join(root, 'state'),
  cache: path.join(root, 'cache'),
  data: path.join(root, 'data'),
  work: path.join(root, 'work'),
  other: path.join(root, 'other'),
  shots: path.join(root, 'screens'),
};
const shotDir = process.env.DESK_E2E_SHOTS ?? dirs.shots;
/** An installed copy to test instead of this tree (scripts/install-local.sh output). */
const installed = process.env.DESK_E2E_APP;

let model: ChildProcess;
let modelUrl = '';
let app: ElectronApplication;
let page: Page;

async function startModel(): Promise<number> {
  const portFile = path.join(root, 'model.port');
  model = spawn('python3', ['-I', path.join(repo, 'tools', 'fake_model.py'), portFile], { stdio: 'ignore' });
  for (let i = 0; i < 100; i++) {
    if (fs.existsSync(portFile) && fs.readFileSync(portFile, 'utf8').trim()) return Number(fs.readFileSync(portFile, 'utf8'));
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  throw new Error('fake model did not start');
}

const KEY = 'e2e-not-a-real-key';
const deskSettings = () => path.join(dirs.config, 'desk-agent', 'settings.json');

function prepare(port: number): void {
  for (const dir of Object.values(dirs)) fs.mkdirSync(dir, { recursive: true });
  fs.mkdirSync(shotDir, { recursive: true });
  modelUrl = `http://127.0.0.1:${port}/v1`;
  // No model is configured: the first run sets one up in the app.
  fs.mkdirSync(path.join(dirs.config, 'DeskCode Desktop'), { recursive: true });
  fs.writeFileSync(
    path.join(dirs.config, 'DeskCode Desktop', 'settings.json'),
    JSON.stringify({ workspaces: [dirs.work, dirs.other], lastWorkspace: dirs.work, language: 'zh', tourSeen: true }),
  );
  fs.writeFileSync(path.join(dirs.work, 'README.md'), '# Demo\n\nA small project with a greet() helper.\n');
  fs.mkdirSync(path.join(dirs.work, 'src'), { recursive: true });
  fs.writeFileSync(path.join(dirs.work, 'src', 'app.py'), 'def greet(name):\n    return "hi " + name\n');
  // A repository, for the Git view of the changes drawer. No global or
  // system git configuration takes part.
  const git = (...args: string[]) => {
    const result = spawnSync('git', ['-c', 'init.defaultBranch=main', '-c', 'user.name=e2e', '-c', 'user.email=e2e@example.com', ...args], {
      cwd: dirs.work,
      env: { PATH: process.env.PATH ?? '/usr/bin:/bin', HOME: dirs.home, GIT_CONFIG_NOSYSTEM: '1' },
    });
    if (result.status !== 0) throw new Error(`git ${args.join(' ')}: ${result.stderr}`);
  };
  git('init', '-q');
  git('add', 'README.md', 'src/app.py');
  git('commit', '-qm', 'init');
}

/** How the app is started: the same for the first copy and for a second launch. */
function command(): { executable: string; args: string[]; env: Record<string, string> } {
  const env: Record<string, string> = {
    PATH: process.env.PATH ?? '/usr/bin:/bin',
    HOME: dirs.home,
    XDG_CONFIG_HOME: dirs.config,
    XDG_STATE_HOME: dirs.state,
    XDG_CACHE_HOME: dirs.cache,
    XDG_DATA_HOME: dirs.data,
    LANG: 'zh_CN.UTF-8',
    // The terminal drawer starts $SHELL; sh needs no startup files.
    SHELL: '/bin/sh',
    DESK_DESKTOP_E2E: '1',
    // No session bus, accessibility bus or input method of the real desktop.
    DBUS_SESSION_BUS_ADDRESS: 'unix:path=/nonexistent/deskcode-e2e',
    NO_AT_BRIDGE: '1',
  };
  // The source tree runs the repository's desk; an installed copy its own.
  if (!installed) env.DESK_BIN = path.join(repo, 'build', 'desk');
  const args = installed ? ['--lang=zh-CN'] : [desktop, '--lang=zh-CN'];
  if (process.env.DESK_E2E_WAYLAND && process.env.DESK_E2E_RUNTIME) {
    env.XDG_RUNTIME_DIR = process.env.DESK_E2E_RUNTIME;
    env.WAYLAND_DISPLAY = process.env.DESK_E2E_WAYLAND;
    args.push('--ozone-platform=wayland', ...(fs.existsSync('/dev/dri') ? [] : ['--disable-gpu']));
  }
  // The electron package's main export is the path of its binary.
  const executable = installed ?? (createRequire(__filename)('electron') as string);
  return { executable, args, env };
}

/** Whether the page gets frames to draw; without them every click waits for ever. */
function drawing(): Promise<boolean> {
  return page.evaluate(
    () =>
      new Promise<boolean>((resolve) => {
        const frame = (globalThis as unknown as { requestAnimationFrame(callback: () => void): void }).requestAnimationFrame;
        setTimeout(() => resolve(false), 5000);
        frame(() => frame(() => resolve(true)));
      }),
  );
}

/** Starts the app. The headless weston of these tests sometimes gives a new window no frames; that one is started again. */
async function launch(): Promise<void> {
  for (let attempt = 1; ; attempt++) {
    await launchOnce();
    if (attempt === 3 || (await drawing())) return;
    console.warn('the compositor draws nothing for this window; starting the app again');
    await app.close();
  }
}

async function launchOnce(): Promise<void> {
  const { args, env } = command();
  // Without executablePath Playwright finds Electron itself and adds its loader.
  // colorScheme: null leaves prefers-color-scheme to the app (nativeTheme).
  app = await electron.launch({ ...(installed ? { executablePath: installed } : {}), args, env, cwd: desktop, timeout: 60_000, colorScheme: null });
  app.process().stderr?.on('data', (chunk: Buffer) => fs.appendFileSync(path.join(root, 'electron.log'), chunk));
  page = await app.firstWindow();
  page.on('console', (message) => fs.appendFileSync(path.join(root, 'console.log'), `[${message.type()}] ${message.text()}\n`));
  page.on('pageerror', (error) => fs.appendFileSync(path.join(root, 'console.log'), `[pageerror] ${error.stack ?? error.message}\n`));
  await page.setViewportSize({ width: 1360, height: 880 }).catch(() => undefined);
}

async function shot(name: string): Promise<void> {
  // Fade-in animations jump to their end, so dialogs are not caught half drawn.
  // Pictures are for people to look at; a machine that cannot take one still runs the tests.
  await page.screenshot({ path: path.join(shotDir, `${name}.png`), animations: 'disabled' }).catch((error: Error) => console.warn(`no picture of ${name}: ${error.message.split('\n')[0]}`));
}

/** Settings are in the menu of the bottom-left corner. */
async function openSettings(): Promise<void> {
  await page.getByTestId('account').click();
  await page.getByTestId('open-settings').click();
  await expect(page.getByTestId('settings')).toBeVisible();
}

/** Turn footers on screen when the latest request went out; turnDone waits for the next one. */
let footersBefore = 0;

/** Notes where the thread stands before a request is sent. */
async function markTurn(): Promise<void> {
  footersBefore = await page.getByTestId('turn-footer').count();
}

async function send(text: string): Promise<void> {
  const input = page.getByTestId('composer-input');
  await input.click();
  await input.fill(text);
  await markTurn();
  await input.press('Enter');
}

/**
 * The footer of the turn just sent, once that turn is over. Right after
 * sending, the previous turn's footer is still the last one and the stop
 * button may not be up yet, so wait for a new footer first.
 */
async function turnDone(status = 'completed'): Promise<void> {
  await expect.poll(() => page.getByTestId('turn-footer').count()).toBeGreaterThan(footersBefore);
  await expect(page.getByTestId('turn-footer').last()).toHaveAttribute('data-status', status);
  await expect(page.getByTestId('stop')).toHaveCount(0);
}

function children(pid: number): number[] {
  const found: number[] = [];
  for (const entry of fs.readdirSync('/proc')) {
    if (!/^\d+$/.test(entry)) continue;
    try {
      const stat = fs.readFileSync(`/proc/${entry}/stat`, 'utf8');
      const ppid = Number(stat.slice(stat.lastIndexOf(')') + 2).split(' ')[1]);
      if (ppid === pid) found.push(Number(entry));
    } catch {
      // The process ended meanwhile.
    }
  }
  return found;
}

test.describe.configure({ mode: 'serial' });

test.beforeAll(async () => {
  prepare(await startModel());
  await launch();
});

test.afterEach(async ({}, info) => {
  if (info.status === info.expectedStatus) return;
  const windows = await app
    ?.evaluate(({ BrowserWindow }) => BrowserWindow.getAllWindows().map((win) => ({ visible: win.isVisible(), focused: win.isFocused(), bounds: win.getBounds() })))
    .catch((error: unknown) => String(error));
  console.log('--- windows', JSON.stringify(windows));
  await page?.screenshot({ path: path.join(shotDir, `failed-${info.title.replace(/\W+/g, '-')}.png`) }).catch(() => undefined);
  for (const name of ['console.log', 'electron.log']) {
    const file = path.join(root, name);
    if (fs.existsSync(file)) console.log(`--- ${name}\n${fs.readFileSync(file, 'utf8').slice(-4000)}`);
  }
});

test.afterAll(async () => {
  await app?.close().catch(() => undefined);
  model?.kill();
});

/** The daemon status the page sees (tests are typed without the DOM). */
function daemonStatus(): Promise<{ source?: string; bin?: string }> {
  return page.evaluate(() => (globalThis as unknown as { desk: { daemonStatus(): Promise<{ source?: string; bin?: string }> } }).desk.daemonStatus());
}

test('starts its own desk serve with a private token', async () => {
  expect(await app.evaluate(({ app: electronApp }) => electronApp.isPackaged)).toBe(!!installed);
  await expect(page.getByTestId('daemon-dot')).toHaveAttribute('data-state', 'ready');
  await expect(page.getByTestId('workspace').first()).toHaveAttribute('data-workspace', dirs.work);
  // An installed app runs the engine it ships with, whatever desk is on PATH.
  const status = await daemonStatus();
  expect(status.source).toBe(installed ? 'bundled' : 'env');
  if (installed) expect(status.bin).toBe(path.join(path.dirname(installed), 'resources', 'bin', 'desk'));
  await expect(page.getByTestId('onboarding')).toBeVisible();
  const serve = children(app.process().pid ?? 0).find((pid) => fs.readFileSync(`/proc/${pid}/cmdline`, 'utf8').includes('serve'));
  expect(serve).toBeTruthy();
  const cmdline = fs.readFileSync(`/proc/${serve}/cmdline`, 'utf8').split('\0');
  expect(cmdline).toContain('--no-session');
  expect(cmdline.join(' ')).not.toMatch(/[0-9a-f]{64}/);
  const environ = fs.readFileSync(`/proc/${serve}/environ`, 'utf8');
  expect(environ).toMatch(/DESK_SERVE_TOKEN=[0-9a-f]{64}/);
  expect(environ).toContain('DESK_SERVE_WATCH_PARENT=1');
  await shot('01-start');
});

test('sets up a model on first run, without the terminal', async () => {
  const form = page.getByTestId('onboarding').getByTestId('provider-form');
  await expect(form.getByTestId('form-preset')).toHaveValue('openai');
  await form.getByTestId('form-name').fill('fake');
  await form.getByTestId('form-base-url').fill(modelUrl);
  await form.getByTestId('form-api-key').fill(KEY);
  await form.getByTestId('form-fetch-models').click();
  await form.getByTestId('form-model-option').filter({ hasText: /^fake-model$/ }).click();
  await expect(form.getByTestId('form-model')).toHaveValue('fake-model');
  await shot('00-onboarding');
  await form.getByTestId('form-save').click();
  await expect(page.getByTestId('onboarding')).toHaveCount(0);
  await expect(page.getByTestId('draft')).toBeVisible();
  // Saved as the terminal saves it: a private file, shared with the command line.
  const saved = JSON.parse(fs.readFileSync(deskSettings(), 'utf8'));
  expect(saved.active_profile).toBe('fake');
  expect(saved.profiles.fake).toMatchObject({ model: 'fake-model', api_key: KEY, base_url: modelUrl, protocol: 'openai' });
  expect(fs.statSync(deskSettings()).mode & 0o777).toBe(0o600);
  expect(await page.content()).not.toContain(KEY);
});

test('greets on the start screen, with ready-made requests', async () => {
  const greeting = page.getByTestId('start-greeting');
  await expect(greeting).toHaveText(/^(早上好|上午好|中午好|下午好|晚上好|夜深了)，.+$/);
  await expect(page.getByTestId('start-prompt')).toHaveText(/^想在\s*work\s*里做什么？$/);
  // The composer sits in the middle, between the greeting and the requests.
  const composer = page.getByTestId('composer');
  await expect(composer).toHaveAttribute('data-hero', 'true');
  const [top, box, chips] = await Promise.all([greeting.boundingBox(), composer.boundingBox(), page.getByTestId('start-suggestions').boundingBox()]);
  if (!top || !box || !chips) throw new Error('start screen not laid out');
  expect(box.y).toBeGreaterThan(top.y + top.height);
  expect(chips.y).toBeGreaterThanOrEqual(box.y + box.height);
  const middle = box.y + box.height / 2;
  expect(middle).toBeGreaterThan(880 * 0.3);
  expect(middle).toBeLessThan(880 * 0.6);
  // The corner shows who is using it and that desk serve is there.
  await expect(page.getByTestId('account-name')).toHaveText(os.userInfo().username);
  await expect(page.getByTestId('account-status')).toContainText('已连接 desk serve');
  await shot('26-start');
  // A ready-made request fills the composer; nothing is sent.
  const input = page.getByTestId('composer-input');
  const suggestions = page.getByTestId('start-suggestion');
  await expect(suggestions).toHaveCount(4);
  await suggestions.first().click();
  await expect(input).toHaveValue(/^介绍一下这个项目/);
  await expect(input).toBeFocused();
  await expect(suggestions.first()).toBeHidden();
  await expect(page.getByTestId('session-row')).toHaveCount(0);
  await input.fill('');
  await expect(suggestions.first()).toBeVisible();
  // The workspace in the sentence lists the workspaces to start in.
  await page.getByTestId('start-workspace').click();
  const option = page.getByTestId('workspace-option');
  await expect(option).toHaveCount(2);
  await expect(option.first()).toContainText('work');
  await expect(page.getByTestId('workspace-add')).toBeVisible();
  // What was typed comes along to the workspace picked.
  await page.keyboard.press('Escape');
  await input.fill('换个地方做这件事');
  await page.getByTestId('start-workspace').click();
  await option.filter({ hasText: 'other' }).click();
  await expect(option).toHaveCount(0);
  await expect(page.getByTestId('start-prompt')).toContainText('other');
  await expect(input).toHaveValue('换个地方做这件事');
  await page.getByTestId('start-workspace').click();
  await option.filter({ hasText: 'work' }).first().click();
  await expect(page.getByTestId('start-prompt')).toContainText('work');
  await expect(input).toHaveValue('换个地方做这件事');
  await expect(input).toBeFocused();
  await input.fill('');
});

test('streams a Markdown reply into a new session', async () => {
  await send('markdown 介绍一下项目');
  await expect(page.getByTestId('user-message').last()).toContainText('markdown 介绍一下项目');
  const reply = page.getByTestId('assistant-message').last();
  await expect(reply.locator('h2')).toHaveText('项目结构');
  await expect(reply.locator('.code-block')).toContainText('make -j8 && make test');
  await turnDone();
  await expect(page.getByTestId('session-title')).toContainText('markdown');
  await expect(page.getByTestId('session-row')).toHaveCount(1);
  await shot('02-markdown');
});

test('shows the reasoning before the answer', async () => {
  await send('think 一下');
  await expect(page.getByTestId('thought').last()).toBeVisible();
  await turnDone();
  await expect(page.getByTestId('thought').last()).toContainText('已思考');
  await expect(page.getByTestId('assistant-message').last()).toContainText('答案是 42');
  await page.getByTestId('thought').last().getByRole('button').click();
  await expect(page.getByTestId('thought').last()).toContainText('题目要的是一个数字');
});

test('groups reading and searching into one row', async () => {
  await send('explore 项目结构');
  await turnDone();
  const group = page.getByTestId('explore-group').last();
  await expect(group).toContainText('已探索 2 个文件、1 次搜索');
  await group.getByRole('button').first().click();
  await expect(group.getByTestId('tool-card')).toHaveCount(3);
  await expect(group).toContainText('读取 README.md');
  await shot('03-explore');
});

test('asks before writing a file and shows the diff', async () => {
  await send('edit 新建 demo.py');
  const approval = page.getByTestId('approval');
  await expect(approval).toBeVisible();
  await expect(approval).toContainText('demo.py');
  await expect(approval.getByTestId('diff')).toContainText('def greet(name):');
  await expect(approval.getByTestId('approve-always')).toBeVisible();
  await shot('04-approval-edit');
  await approval.getByTestId('approve-allow').click();
  await expect(approval).toHaveCount(0);
  await turnDone();
  const card = page.locator('[data-testid="tool-card"][data-tool="write_file"]').last();
  await expect(card).toHaveAttribute('data-status', 'completed');
  await expect(card).toContainText('+4');
  await expect(card.getByTestId('diff')).toContainText('return f"你好，{name}"');
  expect(fs.readFileSync(path.join(dirs.work, 'demo.py'), 'utf8')).toContain('def greet(name):');
  await shot('05-edit-done');
});

test('rejects a command with a reason and keeps going', async () => {
  await send('echo 测试一下');
  const approval = page.getByTestId('approval');
  await expect(approval).toContainText('echo hi');
  await approval.getByTestId('approve-feedback').fill('不要运行命令，直接回答');
  await approval.getByTestId('approve-feedback').press('Enter');
  await expect(approval).toHaveCount(0);
  await turnDone();
  const card = page.locator('[data-testid="tool-card"][data-tool="run_shell"]').last();
  await expect(card).toContainText('已拒绝');
});

test('approves from the keyboard', async () => {
  await send('echo 再试一次');
  await expect(page.getByTestId('approval')).toBeVisible();
  await page.keyboard.press('y');
  await expect(page.getByTestId('approval')).toHaveCount(0);
  await turnDone();
  const cards = page.locator('[data-testid="tool-card"][data-tool="run_shell"]');
  await expect(cards).toHaveCount(2);
  await expect(cards.first()).toContainText('已拒绝');
  await expect(cards.last()).toHaveAttribute('data-status', 'completed');
  await expect(cards.last()).toContainText('退出码 0');
  await expect(page.getByTestId('composer-input')).toHaveValue('');
});

test('completes files after @ and commands after /', async () => {
  const input = page.getByTestId('composer-input');
  const menu = page.getByTestId('suggestions');
  await input.click();
  await input.pressSequentially('看看 @READ');
  await expect(menu).toContainText('README.md');
  await input.press('Enter');
  await expect(input).toHaveValue('看看 @README.md ');
  await input.fill('');
  await input.pressSequentially('/comp');
  await expect(menu).toContainText('/compact');
  await input.press('Escape');
  await expect(menu).toHaveCount(0);
  await input.fill('');
});

test('switches modes from the pill and with Shift+Tab', async () => {
  await page.getByTestId('mode-pill').click();
  await page.getByTestId('mode-plan').click();
  await expect(page.getByTestId('mode-pill')).toHaveAttribute('data-mode', 'plan');
  await page.waitForTimeout(500);
  await expect(page.getByTestId('mode-pill')).toHaveAttribute('data-mode', 'plan');
  await page.getByTestId('composer-input').press('Shift+Tab');
  await expect(page.getByTestId('mode-pill')).toHaveAttribute('data-mode', 'ask');
});

test('shows the checklist above the composer', async () => {
  await send('todo 做个计划');
  await turnDone();
  const bar = page.getByTestId('plan-bar');
  await expect(bar).toContainText('1/3');
  await expect(bar).toContainText('正在：实现功能');
});

test('stops a running turn', async () => {
  await send('slow 写一篇长文');
  await expect(page.getByTestId('assistant-message').last()).toContainText('慢慢写', { timeout: 20_000 });
  await expect(page.getByTestId('stop')).toBeVisible();
  await shot('06-running');
  await page.getByTestId('stop').click();
  await turnDone('cancelled');
});

test('manages models in settings', async () => {
  await openSettings();
  await page.getByTestId('settings-tab-models').click();
  const settings = page.getByTestId('settings');
  const rows = settings.getByTestId('model-row');
  const row = (name: string) => settings.locator(`[data-testid="model-row"][data-name="${name}"]`);
  const form = settings.getByTestId('provider-form');
  const add = async (name: string, model: string) => {
    await settings.getByTestId('model-add').click();
    await form.getByTestId('form-name').fill(name);
    await form.getByTestId('form-base-url').fill(modelUrl);
    await form.getByTestId('form-api-key').fill(KEY);
    await form.getByTestId('form-model').fill(model);
    await form.getByTestId('form-save').click();
    await expect(row(name)).toBeVisible();
  };
  await expect(rows).toHaveCount(1);
  await expect(row('fake').getByTestId('model-default')).toBeVisible();
  await add('fake-b', 'fake-model-b');
  // Editing without typing the key keeps the saved one.
  await row('fake-b').getByTestId('model-edit').click();
  await expect(form.getByTestId('form-api-key')).toHaveAttribute('placeholder', '已保存，留空则不变');
  await form.getByTestId('form-save').click();
  await expect(row('fake-b')).toBeVisible();
  await shot('14-models');
  // A third one: made the default, then deleted; the first left takes over.
  await add('temp', 'fake-model');
  await row('temp').getByTestId('model-make-default').click();
  await expect(row('temp').getByTestId('model-default')).toBeVisible();
  await row('temp').getByTestId('model-delete').click();
  await page.getByTestId('confirm-ok').click();
  await expect(row('temp')).toHaveCount(0);
  await expect(row('fake').getByTestId('model-default')).toBeVisible();
  const saved = JSON.parse(fs.readFileSync(deskSettings(), 'utf8'));
  expect(Object.keys(saved.profiles).sort()).toEqual(['fake', 'fake-b']);
  expect(saved.profiles['fake-b'].api_key).toBe(KEY);
  expect(saved.active_profile).toBe('fake');
  expect(await page.content()).not.toContain(KEY);
  await page.keyboard.press('Escape');
  await expect(settings).toHaveCount(0);
});

test('switches the model and keeps the conversation going', async () => {
  await page.getByTestId('model-menu').click();
  await page.getByRole('menuitem', { name: /fake-model-b/ }).click();
  await expect(page.getByTestId('toast').last()).toContainText('fake-model-b');
  await expect(page.getByTestId('toast').last()).toContainText('对话接着进行');
  await expect(page.getByTestId('model-menu')).toContainText('fake-model-b');
  // The new model sees the whole conversation, from its first request on.
  await send('recall 我们之前聊了什么');
  await turnDone();
  await expect(page.getByTestId('assistant-message').last()).toContainText('第一条需求是「markdown 介绍一下项目」');
});

test('reviews what the session changed in the drawer', async () => {
  await page.getByTestId('open-changes').click();
  const drawer = page.getByTestId('drawer');
  await expect(drawer).toHaveAttribute('data-tab', 'changes');
  const row = drawer.locator('[data-testid="change-row"][data-path="demo.py"]');
  await expect(row).toContainText('+4');
  const diff = drawer.getByTestId('changes-diff').getByTestId('diff');
  await expect(diff).toContainText('def greet(name):');
  await expect(diff).toHaveAttribute('data-layout', 'unified');
  await drawer.getByTestId('diff-layout').click();
  await expect(diff).toHaveAttribute('data-layout', 'split');
  await shot('09-changes-split');
  await drawer.getByTestId('diff-layout').click();
  // The Git view: demo.py is new to the repository.
  await drawer.getByTestId('changes-source-git').click();
  const gitRow = drawer.locator('[data-testid="change-row"][data-path="demo.py"]');
  await expect(gitRow).toContainText('U');
  await gitRow.click();
  await expect(drawer.getByTestId('changes-diff')).toContainText('def greet(name):');
  await drawer.getByTestId('changes-source-session').click();
  await page.getByTestId('open-changes').click();
  await expect(drawer).toHaveCount(0);
});

/** Text on the terminal screen, without line breaks (long lines wrap). */
async function terminalText(): Promise<string> {
  return (await page.getByTestId('terminal').locator('.xterm-rows').innerText()).replace(/\s+/g, '');
}

test('runs commands in the built-in terminal', async () => {
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+Backquote');
  const panel = page.getByTestId('terminal-panel');
  await expect(panel).toHaveAttribute('data-state', 'running');
  await page.getByTestId('terminal').click();
  await page.keyboard.type('echo "deskcode-$((6*7)) $PWD [${DESK_DESKTOP_E2E:-clean}]"');
  await page.keyboard.press('Enter');
  await expect.poll(terminalText).toContain(`deskcode-42${dirs.work}[clean]`);
  await shot('10-terminal');
  // Ctrl+` reaches the window even from inside the terminal; the screen survives.
  await page.keyboard.press('Control+Backquote');
  await expect(page.getByTestId('drawer')).toHaveCount(0);
  await page.keyboard.press('Control+Backquote');
  await expect(panel).toHaveAttribute('data-state', 'running');
  await expect.poll(terminalText).toContain('deskcode-42');
  await page.getByTestId('terminal').click();
  await page.keyboard.type('exit 3');
  await page.keyboard.press('Enter');
  await expect(panel).toHaveAttribute('data-state', 'exited');
  await expect.poll(terminalText).toContain('退出码3');
  await page.getByTestId('terminal-start').click();
  await expect(panel).toHaveAttribute('data-state', 'running');
});

test('shows session details', async () => {
  await page.keyboard.press('Control+Shift+I');
  const panel = page.getByTestId('inspector-panel');
  await expect(panel).toBeVisible();
  await expect(panel.getByTestId('inspector-model')).toContainText('fake-model-b');
  await expect(panel.getByTestId('inspector-mcp')).toContainText('没有配置 MCP 服务');
  await expect(panel.getByTestId('inspector-service')).toContainText('由桌面端启动');
  await expect(panel.getByTestId('inspector-engine')).toHaveAttribute('data-source', installed ? 'bundled' : 'env');
  await expect(panel.getByTestId('inspector-usage')).toContainText('上下文');
  await shot('11-inspector');
  await page.keyboard.press('Control+Shift+I');
  await expect(page.getByTestId('drawer')).toHaveCount(0);
});

test('rewinds with /rewind and restores the files', async () => {
  const demo = path.join(dirs.work, 'demo.py');
  fs.rmSync(demo, { force: true });
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+N');
  await expect(page.getByTestId('draft')).toBeVisible();
  await send('edit 再写一个 demo.py');
  await expect(page.getByTestId('approval')).toBeVisible();
  await page.getByTestId('approve-allow').click();
  await turnDone();
  expect(fs.existsSync(demo)).toBe(true);
  await expect(page.getByTestId('changes-badge')).toHaveText('1');
  await send('/rewind');
  const dialog = page.getByTestId('rewind-dialog');
  await expect(dialog).toBeVisible();
  await expect(dialog.getByTestId('rewind-turns')).toContainText('edit 再写一个 demo.py');
  await expect(dialog.getByTestId('rewind-files')).toBeChecked();
  await expect(dialog).toContainText('demo.py');
  await shot('12-rewind');
  await dialog.getByTestId('rewind-confirm').click();
  await expect(dialog).toHaveCount(0);
  await expect(page.getByTestId('composer-input')).toHaveValue('edit 再写一个 demo.py');
  await expect(page.getByTestId('user-message')).toHaveCount(0);
  await expect.poll(() => fs.existsSync(demo)).toBe(false);
  await expect(page.getByTestId('changes-badge')).toHaveCount(0);
  await page.getByTestId('composer-input').fill('');
});

test('jumps anywhere from the command palette', async () => {
  await page.keyboard.press('Control+K');
  const palette = page.getByTestId('palette');
  await expect(palette).toBeVisible();
  await page.getByTestId('palette-input').fill('markdown');
  await expect(palette.getByTestId('palette-item').first()).toContainText('markdown');
  await shot('13-palette');
  await page.keyboard.press('Enter');
  await expect(palette).toHaveCount(0);
  await expect(page.getByTestId('session-title')).toContainText('markdown');
  // Commands too: open the terminal by name.
  await page.keyboard.press('Control+K');
  await page.getByTestId('palette-input').fill('打开终端');
  await page.keyboard.press('Enter');
  await expect(page.getByTestId('drawer')).toHaveAttribute('data-tab', 'terminal');
  await page.getByTestId('drawer-close').click();
});

test('moves between sessions and lists the shortcuts', async () => {
  const title = page.getByTestId('session-title');
  const before = await title.innerText();
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Alt+ArrowDown');
  await expect(title).not.toHaveText(before);
  await page.keyboard.press('Alt+ArrowUp');
  await expect(title).toHaveText(before);
  await page.keyboard.press('Control+Slash');
  const dialog = page.getByTestId('shortcuts-dialog');
  await expect(dialog).toContainText('命令面板');
  await expect(dialog).toContainText('Shift');
  await page.keyboard.press('Escape');
  await expect(dialog).toHaveCount(0);
});

test('switches the language from the palette', async () => {
  await page.keyboard.press('Control+K');
  await page.getByTestId('palette-input').fill('English');
  await page.keyboard.press('Enter');
  await expect(page.getByTestId('composer-input')).toHaveAttribute('placeholder', /Describe/);
  await page.keyboard.press('Control+K');
  await page.getByTestId('palette-input').fill('中文');
  await page.keyboard.press('Enter');
  await expect(page.getByTestId('composer-input')).toHaveAttribute('placeholder', /描述需求/);
});

/** Who speaks in the thread, in order (tests are typed without the DOM). */
function speakerNames(): Promise<string[]> {
  return page
    .getByTestId('speaker')
    .evaluateAll((nodes) => nodes.map((node) => (node as unknown as { getAttribute(name: string): string }).getAttribute('data-speaker')));
}

const memberCard = (name: string) => page.locator(`[data-testid="member-card"][data-member="${name}"]`);

test('invites other AIs into the conversation', async () => {
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+N');
  await expect(page.getByTestId('draft')).toBeVisible();
  await page.getByTestId('open-members').click();
  await expect(page.getByTestId('drawer')).toHaveAttribute('data-tab', 'members');
  const panel = page.getByTestId('members-panel');
  await expect(panel.getByTestId('member-main')).toContainText('DeskCode');
  // One from the ready-made roles, under a name of our own.
  await panel.getByTestId('member-add').click();
  const form = panel.getByTestId('member-form');
  await form.getByTestId('member-role-architect').click();
  await expect(form.getByTestId('member-name')).toHaveValue('架构师');
  await form.getByTestId('member-name').fill('评审');
  await expect(form.getByTestId('member-persona')).toHaveValue(/整体设计/);
  await expect(form.getByTestId('member-permission-read')).toHaveAttribute('aria-checked', 'true');
  await form.getByTestId('member-when-always').click();
  await shot('20-member-form');
  await form.getByTestId('member-save').click();
  await expect(memberCard('评审')).toContainText('可查看代码');
  await expect(memberCard('评审').getByTestId('member-when-always')).toHaveAttribute('aria-checked', 'true');
  // A second one on the other model, that speaks only when named.
  await panel.getByTestId('member-add').click();
  await form.getByTestId('member-name').fill('评审');
  await form.getByTestId('member-name').blur();
  await expect(form).toContainText('已经有同名的成员');
  await expect(form.getByTestId('member-save')).toBeDisabled();
  await form.getByTestId('member-name').fill('Tester');
  await form.getByTestId('member-model').selectOption('fake-b');
  await form.getByTestId('member-permission-chat').click();
  await form.getByTestId('member-when-named').click();
  await form.getByTestId('member-save').click();
  await expect(memberCard('Tester')).toContainText('只讨论');
  await expect(memberCard('Tester')).toContainText('fake-model-b');
  await expect(memberCard('Tester').getByTestId('member-when-named')).toHaveAttribute('aria-checked', 'true');
  await expect(page.getByTestId('open-members')).toBeVisible();

  // After DeskCode, the member that joined the discussion speaks; the other stays quiet.
  await send('成员讨论一下这个方案');
  await turnDone();
  await expect.poll(speakerNames).toEqual(['DeskCode', '评审']);
  await expect(page.getByTestId('assistant-message').last()).toContainText('评审：我看过了，这个方案可行。');
  await shot('21-members');

  // @ lists the members first; naming one asks only it.
  const input = page.getByTestId('composer-input');
  await input.click();
  await input.fill('@Te');
  await expect(page.getByTestId('suggestion-member').first()).toHaveText('@Tester');
  await input.press('Enter');
  await expect(input).toHaveValue('@Tester ');
  await input.pressSequentially('你怎么看');
  await markTurn();
  await input.press('Enter');
  await turnDone();
  await expect.poll(speakerNames).toEqual(['DeskCode', '评审', 'Tester']);
  await expect(page.getByTestId('assistant-message').last()).toContainText('Tester：我看过了');

  // A member that may read code looks at files under its own name.
  await send('@评审 member-read 看一下 README');
  await turnDone();
  await expect.poll(speakerNames).toEqual(['DeskCode', '评审', 'Tester', '评审']);
  await expect(page.getByTestId('tool-card').last()).toContainText('README.md');
  await expect(page.getByTestId('assistant-message').last()).toContainText('评审：读过 README.md');
  await expect(memberCard('评审')).toContainText('词元');

  // Switched off, it stays quiet too.
  await memberCard('评审').getByTestId('member-when-named').click();
  await expect(memberCard('评审').getByTestId('member-when-named')).toHaveAttribute('aria-checked', 'true');
  await send('不用成员了');
  await turnDone();
  await expect.poll(speakerNames).toEqual(['DeskCode', '评审', 'Tester', '评审', 'DeskCode']);

  // What a member may do and its model change right on its card.
  await memberCard('评审').getByTestId('member-permission').click();
  await expect(page.getByTestId('member-permission-option-chat')).toBeVisible();
  await shot('23-member-permission');
  await page.getByTestId('member-permission-option-chat').click();
  await expect(memberCard('评审').getByTestId('member-permission')).toHaveText('只讨论');
  await memberCard('Tester').getByTestId('member-model-chip').click();
  await page.getByTestId('model-option').filter({ hasNotText: 'fake-model-b' }).click();
  await expect(memberCard('Tester').getByTestId('member-model-chip')).toHaveText('fake-model');
  // So do DeskCode's model and approval mode: it is not set apart.
  const panel2 = page.getByTestId('members-panel');
  await expect(panel2.getByTestId('member-main')).not.toContainText('主 AI');
  await panel2.getByTestId('main-model').click();
  await page.getByTestId('model-option').filter({ hasText: 'fake-model-b' }).click();
  await expect(page.getByTestId('toast').last()).toContainText('fake-model-b');
  await expect(panel2.getByTestId('main-model')).toHaveText('fake-model-b');
  await expect(page.getByTestId('model-menu')).toContainText('fake-model-b');
  await panel2.getByTestId('main-mode').click();
  await page.getByTestId('main-mode-option-edit').click();
  await expect(panel2.getByTestId('main-mode')).toHaveText('自动编辑');
  await panel2.getByTestId('main-mode').click();
  await page.getByTestId('main-mode-option-ask').click();
  await expect(panel2.getByTestId('main-mode')).toHaveText('询问');
  await page.getByTestId('drawer-close').click();
  expect(await page.content()).not.toContain(KEY);
});

test('lets several AIs discuss a question and goes on from the conclusion', async () => {
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+N');
  await expect(page.getByTestId('draft')).toBeVisible();
  // The panel and the composer never show the same list side by side: choosing happens in the composer.
  await page.getByTestId('open-members').click();
  await page.getByTestId('members-discuss').click();
  await expect(page.getByTestId('drawer')).toHaveCount(0);
  // Nobody is put there for the user: the list to choose from opens instead.
  const seats = page.getByTestId('table').getByTestId('seat');
  await expect(seats).toHaveCount(1);
  const choice = (name: string) => page.locator(`[data-testid="seat-candidate"][data-member="${name}"]`);
  await expect(choice('架构师')).toHaveAttribute('aria-checked', 'false');
  await choice('架构师').click();
  await choice('测试').click();
  await choice('产品').click();
  await expect(choice('产品')).toHaveAttribute('aria-checked', 'true');
  await shot('28-choose');
  // A change of mind leaves no trace.
  await choice('测试').click();
  await expect(choice('测试')).toHaveAttribute('aria-checked', 'false');
  await page.keyboard.press('Escape');
  await expect(choice('产品')).toHaveCount(0);
  await expect(seats).toHaveCount(3);
  await expect(seats.nth(1)).toHaveAttribute('data-seat', '架构师');
  await expect(seats.nth(1)).toContainText('fake-model');
  // The panel has the same people, and someone made there takes part at once.
  await page.getByTestId('open-members').click();
  await expect(page.getByTestId('member-card')).toHaveCount(2);
  await expect(page.getByTestId('members-discuss')).toHaveCount(0);
  await page.getByTestId('drawer-close').click();
  await page.getByTestId('seat-add').click();
  await page.getByTestId('seat-custom').click();
  await page.getByTestId('member-form').getByTestId('member-name').fill('小李');
  await page.getByTestId('member-form').getByTestId('member-save').click();
  await expect(page.getByTestId('drawer')).toHaveCount(0);
  await expect(seats).toHaveCount(4);
  await seats.nth(3).getByTestId('seat-remove').click();
  await expect(seats).toHaveCount(3);
  await expect(page.getByTestId('composer-input')).toHaveAttribute('placeholder', /大家讨论/);
  // One speaker is no discussion.
  await seats.nth(2).getByTestId('seat-remove').click();
  await seats.nth(1).getByTestId('seat-remove').click();
  await page.getByTestId('composer-input').fill('缓存要不要加过期时间？');
  await expect(page.getByTestId('send')).toBeDisabled();
  await page.getByTestId('seat-add').click();
  await choice('架构师').click();
  await choice('产品').click();
  await page.getByTestId('composer-input').click();
  await expect(seats).toHaveCount(3);
  await shot('29-table');
  await markTurn();
  await page.getByTestId('composer-input').press('Enter');
  const board = page.getByTestId('discussion');
  await expect(board.getByTestId('statement')).toHaveCount(3);
  await turnDone();
  await expect(board).toHaveAttribute('data-status', 'done');
  await expect(board.getByTestId('statement')).toHaveCount(6);
  await expect(board.locator('[data-testid="statement"][data-member="架构师"][data-round="2"]')).toContainText('这个方案可行');
  await expect(board.getByTestId('conclusion')).toBeVisible();
  // The next message goes to DeskCode alone again.
  await expect(page.getByTestId('table')).toHaveCount(0);
  await shot('30-discussion');
  await markTurn();
  await board.getByTestId('follow-conclusion').click();
  await turnDone();
  await expect(page.getByTestId('user-message').last()).toContainText('按讨论的结论开始做');
  await expect(page.getByTestId('follow-conclusion')).toHaveCount(0);
});

test('keeps members for later conversations', async () => {
  await page.getByTestId('open-members').click();
  await memberCard('架构师').hover();
  await memberCard('架构师').getByTestId('member-keep').click();
  await expect(page.getByTestId('toast').last()).toContainText('架构师');
  expect(guiSettings().savedMembers).toMatchObject([{ name: '架构师', auto: false }]);
  await page.getByTestId('new-session').click();
  const kept = page.getByTestId('kept-member');
  await expect(kept).toHaveCount(1);
  await kept.getByTestId('kept-auto').click();
  await expect(kept.getByTestId('kept-auto')).toHaveAttribute('aria-checked', 'true');
  await page.getByTestId('drawer-close').click();
  // It is there from the first message on.
  await page.getByTestId('new-session').click();
  await expect(page.getByTestId('start-team')).toContainText('架构师');
  await send('有人一起吗');
  await turnDone();
  await page.getByTestId('open-members').click();
  await expect(memberCard('架构师')).toBeVisible();
  await memberCard('架构师').getByTestId('member-keep').click();
  await expect.poll(() => guiSettings().savedMembers).toEqual([]);
  await page.getByTestId('drawer-close').click();
});

test('takes files dropped on the window', async () => {
  const input = page.getByTestId('composer-input');
  fs.writeFileSync(path.join(root, 'elsewhere.txt'), 'x');
  fs.writeFileSync(path.join(dirs.work, 'dot.png'), Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==', 'base64'));
  const cdp = await page.context().newCDPSession(page);
  const drop = async (file: string, until: 'dragOver' | 'drop' = 'drop') => {
    const data = { items: [], files: [file], dragOperationsMask: 1 };
    for (const type of ['dragEnter', 'dragOver', 'drop'] as const) {
      await cdp.send('Input.dispatchDragEvent', { type, x: 700, y: 300, data });
      if (type === until) return;
    }
  };
  await input.fill('看看');
  await drop(path.join(dirs.work, 'src', 'app.py'), 'dragOver');
  await expect(page.getByTestId('drop-hint')).toBeVisible();
  await drop(path.join(dirs.work, 'src', 'app.py'));
  await expect(page.getByTestId('drop-hint')).toHaveCount(0);
  await expect(input).toHaveValue('看看 @src/app.py ');
  await drop(path.join(dirs.work, 'dot.png'));
  await expect(page.locator('[data-testid="composer"] img')).toHaveCount(1);
  await drop(path.join(root, 'elsewhere.txt'));
  await expect(page.getByTestId('toast').last()).toContainText('只能引用工作区里的文件');
  await expect(input).toHaveValue('看看 @src/app.py ');
  await page.getByRole('button', { name: '移除' }).first().click();
  await input.fill('');
  fs.rmSync(path.join(dirs.work, 'dot.png'));
});

test('finds words in the conversation and in saved ones', async () => {
  await send('markdown 再介绍一次');
  await turnDone();
  await page.keyboard.press('Control+F');
  await page.getByTestId('find-input').fill('src/');
  await expect(page.getByTestId('find-count')).toHaveText(/^1 \/ \d+$/);
  await page.getByTestId('find-input').press('Enter');
  await expect(page.getByTestId('find-count')).toHaveText(/^2 \/ \d+$/);
  await shot('32-find');
  await page.getByTestId('find-input').fill('没有这句话');
  await expect(page.getByTestId('find-count')).toHaveText('没有找到');
  await page.getByTestId('find-input').press('Escape');
  await expect(page.getByTestId('find-bar')).toHaveCount(0);
  // Ctrl+K also looks inside conversations: these words are only in a reply.
  await page.keyboard.press('Control+K');
  await page.getByTestId('palette-input').fill('答案是 42');
  const hit = page.getByTestId('palette-item').filter({ hasText: '答案是 42' });
  await expect(hit).toHaveCount(1);
  await hit.click();
  await expect(page.getByTestId('session-title')).toContainText('markdown 介绍一下项目');
});

test('stays at the end of the conversation when the space around it changes', async () => {
  const thread = page.getByTestId('thread');
  const below = () => thread.evaluate((element) => {
    const box = element as unknown as { scrollHeight: number; scrollTop: number; clientHeight: number };
    return Math.round(box.scrollHeight - box.scrollTop - box.clientHeight);
  });
  // A discussion lays its cards out anew beside a panel, so its height changes more than once.
  await page.getByTestId('session-row').filter({ hasText: '缓存要不要加过期时间' }).first().click();
  await expect.poll(below).toBeLessThan(4);
  await page.getByTestId('open-terminal').click();
  await expect(page.getByTestId('terminal-panel')).toBeVisible();
  await page.waitForTimeout(400);
  expect(await below()).toBeLessThan(4);
  await expect(page.getByTestId('scroll-bottom')).toHaveCount(0);
  await page.getByTestId('drawer-close').click();
  await page.getByTestId('session-row').filter({ hasText: 'markdown 介绍一下项目' }).first().click();
  await expect.poll(below).toBeLessThan(4);
  await page.getByTestId('open-terminal').click();
  await expect(page.getByTestId('terminal-panel')).toBeVisible();
  await expect.poll(below).toBeLessThan(4);
  await expect(page.getByTestId('scroll-bottom')).toHaveCount(0);
  await page.getByTestId('composer-input').fill('一\n二\n三\n四\n五\n六');
  await expect.poll(below).toBeLessThan(4);
  await page.getByTestId('composer-input').fill('');
  await page.getByTestId('drawer-close').click();
  await expect.poll(below).toBeLessThan(4);
  // Someone reading further up is left where they are.
  await thread.hover();
  await page.mouse.wheel(0, -600);
  await expect(page.getByTestId('scroll-bottom')).toBeVisible();
  await page.getByTestId('scroll-bottom').click();
  await expect.poll(below).toBeLessThan(4);
});

test('fits narrow windows', async () => {
  await page.setViewportSize({ width: 960, height: 700 });
  await page.getByTestId('open-changes').click();
  const drawer = page.getByTestId('drawer');
  await expect(drawer).toHaveAttribute('data-over', 'true');
  const composer = (await page.getByTestId('composer').boundingBox())?.width ?? 0;
  expect(composer).toBeGreaterThan(600);
  await page.getByTestId('drawer-close').click();
  // The sidebar goes away on its own, and comes back over the conversation.
  await page.setViewportSize({ width: 720, height: 600 });
  await expect(page.getByTestId('sidebar')).toHaveCount(0);
  await page.getByTestId('sidebar-show').click();
  await expect(page.getByTestId('sidebar-backdrop')).toBeVisible();
  await shot('33-narrow');
  await page.getByTestId('new-session').click();
  await expect(page.getByTestId('sidebar')).toHaveCount(0);
  const send = await page.getByTestId('send').boundingBox();
  expect((send?.x ?? 0) + (send?.width ?? 0)).toBeLessThan(720);
  await page.setViewportSize({ width: 1360, height: 880 });
  await page.keyboard.press('Control+B');
  await expect(page.getByTestId('sidebar')).toHaveCount(0);
  await page.keyboard.press('Control+B');
  await expect(page.getByTestId('sidebar')).toBeVisible();
});

/** What the main process noted instead of touching the clipboard or the desktop (end-to-end mode). */
function recorded(): Promise<{ copied: string; notified: { session: string; title: string; body: string }[] }> {
  return app.evaluate(() => {
    const backend = (globalThis as unknown as { deskE2E: { copied: string; notified: { session: string; title: string; body: string }[] } }).deskE2E;
    return { copied: backend.copied, notified: [...backend.notified] };
  });
}

/** The app's own settings file (~/.config/DeskCode Desktop/settings.json). */
function guiSettings(): Record<string, unknown> {
  return JSON.parse(fs.readFileSync(path.join(dirs.config, 'DeskCode Desktop', 'settings.json'), 'utf8'));
}

/** Tells the page the window lost, or got back, the focus (tests are typed without the DOM). */
function windowFocus(focused: boolean): Promise<void> {
  return page.evaluate((on) => {
    const scope = globalThis as unknown as { dispatchEvent(event: unknown): boolean; Event: new (type: string) => unknown };
    scope.dispatchEvent(new scope.Event(on ? 'focus' : 'blur'));
  }, focused);
}

test('retries, notifies, copies, quotes and exports', async () => {
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+N');
  await expect(page.getByTestId('draft')).toBeVisible();
  // In the background, how a turn ends shows up as a notification.
  await windowFocus(false);
  const before = (await recorded()).notified.length;
  await send('fail-once 第一次会失败');
  await turnDone('failed');
  // Retry sends the same request again.
  await markTurn();
  await page.getByTestId('turn-retry').click();
  await turnDone();
  await expect(page.getByTestId('user-message')).toHaveCount(2);
  await expect(page.getByTestId('user-message').last()).toContainText('fail-once 第一次会失败');
  await expect(page.getByTestId('turn-retry')).toHaveCount(0);
  const notices = (await recorded()).notified.slice(before);
  expect(notices.map((notice) => notice.body)).toEqual([expect.stringMatching(/^任务未完成：.*403/), '任务完成']);
  expect(notices.every((notice) => notice.title === 'fail-once 第一次会失败')).toBe(true);
  // In front again: nothing more is notified.
  await windowFocus(true);
  await send('第二条需求');
  await turnDone();
  expect((await recorded()).notified.length).toBe(before + 2);

  // Copy and quote the latest reply; its buttons stay in view.
  const reply = page.getByTestId('assistant-message').last();
  await expect(reply).toContainText('收到「第二条需求」');
  await page.getByTestId('message-copy').last().click();
  await expect.poll(async () => (await recorded()).copied).toContain('收到「第二条需求」');
  await page.getByTestId('message-quote').last().click();
  const input = page.getByTestId('composer-input');
  await expect(input).toHaveValue(/^> 这是本地假模型的回复：收到「第二条需求」[^\n]*\n\n$/);
  await expect(input).toBeFocused();
  await shot('22-quote');
  await input.fill('');

  // Export: the whole conversation as a Markdown file.
  await page.getByTestId('session-menu').click();
  await page.getByTestId('menu-export').click();
  await expect(page.getByTestId('toast').last()).toContainText('已导出到');
  const saved = /已导出到\s*(\S.*\.md)/.exec(await page.getByTestId('toast').last().innerText())?.[1] ?? '';
  expect(saved.startsWith(dirs.home + path.sep)).toBe(true);
  expect(path.basename(saved)).toBe('fail-once 第一次会失败.md');
  const markdown = fs.readFileSync(saved, 'utf8');
  expect(markdown.startsWith('# fail-once 第一次会失败\n')).toBe(true);
  expect(markdown).toContain('### 你\n\nfail-once 第一次会失败');
  expect(markdown).toContain('*未完成 · ');
  expect(markdown).toContain('### DeskCode\n\n这是本地假模型的回复');
  expect(markdown).toContain('第二条需求');

  // Switched off in settings, nothing is notified even in the background.
  await openSettings();
  await page.getByTestId('settings-tab-general').click();
  const toggle = page.getByTestId('settings-notifications');
  await expect(toggle).toHaveAttribute('aria-checked', 'true');
  await toggle.click();
  await expect(toggle).toHaveAttribute('aria-checked', 'false');
  expect(guiSettings().notifications).toBe(false);
  await page.keyboard.press('Escape');
  await windowFocus(false);
  await send('关掉通知以后');
  await turnDone();
  expect((await recorded()).notified.length).toBe(before + 2);
  await windowFocus(true);
  await openSettings();
  await page.getByTestId('settings-tab-general').click();
  await page.getByTestId('settings-notifications').click();
  await expect(page.getByTestId('settings-notifications')).toHaveAttribute('aria-checked', 'true');
  await page.keyboard.press('Escape');
});

/** The address of the desk serve the app started (from its status) and its token (from the process). */
async function serveAccess(): Promise<{ base: string; token: string }> {
  const status = await page.evaluate(() => (globalThis as unknown as { desk: { daemonStatus(): Promise<{ url?: string }> } }).desk.daemonStatus());
  const serve = children(app.process().pid ?? 0).find((pid) => fs.readFileSync(`/proc/${pid}/cmdline`, 'utf8').includes('serve'));
  if (!serve || !status.url) throw new Error('desk serve is not running');
  const token = /DESK_SERVE_TOKEN=([0-9a-f]{64})/.exec(fs.readFileSync(`/proc/${serve}/environ`, 'utf8'))?.[1] ?? '';
  return { base: status.url.replace(/\/$/, ''), token };
}

test('picks up conversations started elsewhere when the window comes back', async () => {
  // Another client (as the terminal would) has a conversation in this workspace.
  const { base, token } = await serveAccess();
  const call = async (method: string, route: string, body?: unknown) => {
    const response = await fetch(base + route, {
      method,
      headers: { Authorization: `Bearer ${token}`, 'Content-Type': 'application/json' },
      body: body === undefined ? undefined : JSON.stringify(body),
    });
    return (await response.json()) as { session?: { id: string }; transcript?: { role: string }[] };
  };
  const created = await call('POST', '/api/sessions', { cwd: dirs.work, mode: 'ask' });
  const id = created.session?.id ?? '';
  expect(id).not.toBe('');
  await call('POST', `/api/sessions/${id}/prompt`, { prompt: '来自另一个客户端的对话' });
  await expect.poll(async () => ((await call('GET', `/api/sessions/${id}`)).transcript ?? []).some((entry) => entry.role === 'assistant'), { timeout: 20_000 }).toBe(true);
  await call('DELETE', `/api/sessions/${id}`);
  const row = page.getByTestId('history-row').filter({ hasText: '来自另一个客户端的对话' });
  await expect(row).toHaveCount(0);
  // Coming back to the window reads the saved conversations again.
  await expect
    .poll(
      async () => {
        await windowFocus(false);
        await windowFocus(true);
        return row.count();
      },
      { timeout: 10_000 },
    )
    .toBe(1);
  await shot('24-sidebar');
  // "Search" opens the command palette.
  await page.getByTestId('nav-search').click();
  await expect(page.getByTestId('palette')).toBeVisible();
  await page.keyboard.press('Escape');
  await expect(page.getByTestId('palette')).toHaveCount(0);
});

/** Whether the page sees a dark color scheme (tests are typed without the DOM). */
function darkScheme(): Promise<boolean> {
  return page.evaluate(
    () => (globalThis as unknown as { matchMedia(query: string): { matches: boolean } }).matchMedia('(prefers-color-scheme: dark)').matches,
  );
}

test('follows the theme setting', async () => {
  await openSettings();
  await page.getByTestId('settings-tab-general').click();
  await page.getByTestId('theme-select').selectOption('dark');
  await expect.poll(darkScheme).toBe(true);
  await page.keyboard.press('Escape');
  await expect(page.getByTestId('settings')).toHaveCount(0);
  // The terminal follows the theme as it changes.
  await page.keyboard.press('Control+Backquote');
  await expect(page.getByTestId('terminal-panel')).toHaveAttribute('data-state', 'running');
  // Tests are typed without the DOM library.
  const rowsColor = () =>
    page
      .getByTestId('terminal')
      .locator('.xterm-rows')
      .evaluate((element) => (globalThis as unknown as { getComputedStyle(node: unknown): { color: string } }).getComputedStyle(element).color);
  await expect.poll(rowsColor).toBe('rgb(236, 236, 241)');
  await shot('08-dark');
  await page.keyboard.press('Control+Backquote');
  await openSettings();
  await page.getByTestId('theme-select').selectOption('light');
  await expect.poll(darkScheme).toBe(false);
  await page.keyboard.press('Escape');
  await page.keyboard.press('Control+Backquote');
  await expect.poll(rowsColor).toBe('rgb(29, 29, 33)');
  await page.keyboard.press('Control+Backquote');
});

test('keeps settings, theme, language and Quit in the bottom-left corner', async () => {
  const account = page.getByTestId('account');
  await account.click();
  await expect(page.getByTestId('account-versions')).toHaveText(/^DeskCode \d+\.\d+\.\d+ · desk \d+\.\d+\.\d+\s*构建于 \d{4}-\d\d-\d\d \d\d:\d\d$/);
  await expect(page.getByTestId('account-theme-light')).toHaveAttribute('aria-checked', 'true');
  await expect(page.getByTestId('account-language-zh')).toHaveAttribute('aria-checked', 'true');
  await expect(page.getByTestId('account-quit')).toContainText('Ctrl+Q');
  await shot('27-account');
  // Theme and language change right there; the menu stays open.
  await page.getByTestId('account-theme-dark').click();
  await expect.poll(darkScheme).toBe(true);
  expect(guiSettings().theme).toBe('dark');
  await shot('28-account-dark');
  await page.getByTestId('account-language-en').click();
  await expect(page.getByTestId('composer-input')).toHaveAttribute('placeholder', /Describe/);
  await expect(page.getByTestId('open-settings')).toContainText('Settings');
  await page.getByTestId('account-language-zh').click();
  await expect(page.getByTestId('composer-input')).toHaveAttribute('placeholder', /描述需求/);
  await page.getByTestId('account-theme-light').click();
  await expect.poll(darkScheme).toBe(false);
  expect(guiSettings()).toMatchObject({ theme: 'light', language: 'zh' });
  // Models opens the settings on the model list.
  await page.getByTestId('account-models').click();
  await expect(page.getByTestId('settings-tab-models')).toHaveAttribute('aria-selected', 'true');
  await page.keyboard.press('Escape');
  await expect(page.getByTestId('settings')).toHaveCount(0);
  await account.click();
  await page.getByTestId('account-shortcuts').click();
  await expect(page.getByTestId('shortcuts-dialog')).toBeVisible();
  await page.keyboard.press('Escape');
  await expect(page.getByTestId('shortcuts-dialog')).toHaveCount(0);
  // Escape closes the menu and does nothing else.
  await account.click();
  await expect(page.getByTestId('account-quit')).toBeVisible();
  await page.keyboard.press('Escape');
  await expect(page.getByTestId('account-quit')).toHaveCount(0);
});

/** The window as the main process sees it. */
function windowState(): Promise<{ count: number; visible: boolean }> {
  return app.evaluate(({ BrowserWindow }) => {
    const windows = BrowserWindow.getAllWindows();
    return { count: windows.length, visible: windows.some((win) => win.isVisible()) };
  });
}

/** The window's close button, pressed. The app may quit meanwhile. */
async function closeWindow(): Promise<void> {
  await app.evaluate(({ BrowserWindow }) => BrowserWindow.getAllWindows()[0]?.close()).catch(() => undefined);
}

/** What closing the window did; end-to-end mode has no tray icon and shows no notice. */
function background(): Promise<{ hidden: number; notices: number }> {
  return app.evaluate(() => {
    const keeper = (globalThis as unknown as { deskBackground: { hidden: number; notices: number } }).deskBackground;
    return { hidden: keeper.hidden, notices: keeper.notices };
  });
}

/** DeskCode started once more, as from the application menu: it hands over to the running copy and exits. */
function launchAgain(): Promise<number | null> {
  const { executable, args, env } = command();
  return new Promise((resolve, reject) => {
    const child = spawn(executable, args, { env, cwd: desktop, stdio: 'ignore' });
    const timer = setTimeout(() => {
      child.kill('SIGKILL');
      reject(new Error('the second DeskCode did not exit'));
    }, 30_000);
    child.on('error', reject);
    child.on('exit', (code) => {
      clearTimeout(timer);
      resolve(code);
    });
  });
}

/** The desk serve the app started. */
function servePid(): number | undefined {
  return children(app.process().pid ?? 0).find((pid) => fs.readFileSync(`/proc/${pid}/cmdline`, 'utf8').includes('serve'));
}

test('keeps running in the background after the window is closed', async () => {
  // What needs clicking comes before the window is first hidden: the headless
  // weston of these tests sometimes stops drawing a window that is shown again
  // (KWin does not), and a click waits for the page to draw.
  await page.getByTestId('composer-input').click();
  await page.keyboard.press('Control+N');
  await expect(page.getByTestId('draft')).toBeVisible();
  const serve = servePid();
  expect(serve).toBeDefined();
  // Ctrl+Q quits for real, so it asks first while a conversation is running.
  await send('linger 退出之前先问一声');
  await expect(page.getByTestId('stop')).toBeVisible();
  await page.keyboard.press('Control+Q');
  const ask = page.getByTestId('confirm-dialog');
  await expect(ask).toContainText('退出 DeskCode？');
  await expect(ask).toContainText('还有 1 个会话在运行');
  await page.keyboard.press('Escape');
  await expect(ask).toHaveCount(0);
  await turnDone();
  expect(app.process().exitCode).toBeNull();
  expect(servePid()).toBe(serve);
  // On by default.
  await openSettings();
  await page.getByTestId('settings-tab-general').click();
  await expect(page.getByTestId('settings-close-to-tray')).toHaveAttribute('aria-checked', 'true');
  await shot('25-background');
  await page.keyboard.press('Escape');

  const before = (await recorded()).notified.length;
  await send('linger 关掉窗口以后接着写');
  await expect(page.getByTestId('stop')).toBeVisible();
  // The close button only hides the window: DeskCode and its desk serve go on.
  await closeWindow();
  await expect.poll(windowState).toEqual({ count: 1, visible: false });
  expect(await background()).toEqual({ hidden: 1, notices: 1 });
  expect(guiSettings().trayNoticeShown).toBe(true);
  expect(servePid()).toBe(serve);
  // The turn finishes meanwhile and says so in a notification, although the
  // page still counts as focused and visible here (Playwright pins both).
  await turnDone();
  await expect.poll(async () => (await recorded()).notified.slice(before).map((notice) => notice.body)).toEqual(['任务完成']);

  // Launching DeskCode again brings the window back instead of a second copy.
  expect(await launchAgain()).toBe(0);
  await expect.poll(windowState).toEqual({ count: 1, visible: true });
  await expect(page.getByTestId('assistant-message').last()).toContainText('后台照常写完');
  // Closed again: hidden without a second notice, and the tray icon's click brings it back.
  await closeWindow();
  await expect.poll(windowState).toEqual({ count: 1, visible: false });
  expect(await background()).toEqual({ hidden: 2, notices: 1 });
  await app.evaluate(() => (globalThis as unknown as { deskBackground: { show(): void } }).deskBackground.show());
  await expect.poll(windowState).toEqual({ count: 1, visible: true });
  expect(app.process().exitCode).toBeNull();

  // Switched off, closing the window quits DeskCode and its desk serve, as
  // before. Set through the API, as the window was just shown again.
  await page.evaluate(() =>
    (globalThis as unknown as { desk: { updateSettings(patch: { closeToTray: boolean }): Promise<unknown> } }).desk.updateSettings({ closeToTray: false }),
  );
  expect(guiSettings().closeToTray).toBe(false);
  const exited = new Promise<void>((resolve) => app.once('close', () => resolve()));
  await closeWindow();
  await exited;
  await expect.poll(() => fs.existsSync(`/proc/${serve}`)).toBe(false);
  await launch();
  await expect(page.getByTestId('daemon-dot')).toHaveAttribute('data-state', 'ready');
  // The switch in settings turns it back on, for what follows.
  await openSettings();
  await page.getByTestId('settings-tab-general').click();
  const toggle = page.getByTestId('settings-close-to-tray');
  await expect(toggle).toHaveAttribute('aria-checked', 'false');
  await toggle.click();
  await expect(toggle).toHaveAttribute('aria-checked', 'true');
  expect(guiSettings().closeToTray).toBe(true);
  await page.keyboard.press('Escape');
});

test('comes back as history after a restart', async () => {
  await page.getByTestId('new-session').click();
  await page.getByTestId('composer-input').fill('写到一半的话');
  await page.waitForTimeout(600);
  // Quit in the corner menu quits even though closing the window would not; nothing runs, so it does not ask.
  const exited = new Promise<void>((resolve) => app.once('close', () => resolve()));
  await page.getByTestId('account').click();
  await page.getByTestId('account-quit').click();
  await exited;
  await launch();
  await expect(page.getByTestId('daemon-dot')).toHaveAttribute('data-state', 'ready');
  await expect(page.getByTestId('composer-input')).toHaveValue('写到一半的话');
  await page.getByTestId('composer-input').fill('');
  // The oldest conversations are behind "show more" by now.
  await page.getByRole('button', { name: /显示更多/ }).click();
  const history = page.getByTestId('history-row').filter({ hasText: 'markdown 介绍一下项目' });
  await expect(history).toHaveCount(1);
  await history.click();
  await expect(page.getByTestId('user-message').first()).toContainText('markdown 介绍一下项目');
  await expect(page.getByTestId('session-row')).toHaveCount(1);
  await shot('07-resumed');
  // Members come back with their conversation, and so do their words.
  await page.getByTestId('history-row').filter({ hasText: '成员讨论' }).click();
  await expect.poll(speakerNames).toEqual(['DeskCode', '评审', 'Tester', '评审', 'DeskCode']);
  await page.getByTestId('open-members').click();
  await expect(page.getByTestId('member-card')).toHaveCount(2);
  await expect(memberCard('评审').getByTestId('member-when-named')).toHaveAttribute('aria-checked', 'true');
  await expect(memberCard('评审').getByTestId('member-permission')).toHaveText('只讨论');
  await expect(memberCard('Tester').getByTestId('member-model-chip')).toHaveText('fake-model');
  await expect(memberCard('Tester')).toContainText('只讨论');
  await expect(page.getByTestId('logo').first()).toBeVisible();
});
