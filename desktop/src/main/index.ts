// DeskCode Desktop main process: one window, the desk serve it talks to,
// the IPC bridge between them, and the tray icon that keeps them running
// after the window is closed.
import { app, BrowserWindow, Menu, nativeTheme, protocol, session, shell, type MenuItemConstructorOptions } from 'electron';
import fs from 'node:fs';
import path from 'node:path';
import { IPC_MENU, IPC_UPDATE, IPC_WINDOW, type GuiSettings, type MenuCommand } from '../shared/ipc';
import { Background, type MenuLang } from './background';
import { Daemon } from './daemon';
import { Backend } from './ipc';
import { SettingsStore } from './settings';
import { adoptShellPath } from './shell-path';
import { watchForNewCopy } from './update';

const e2e = process.env.DESK_DESKTOP_E2E === '1';
const devServer = !app.isPackaged ? process.env.ELECTRON_RENDERER_URL : undefined;
const devRoot = app.isPackaged ? null : path.resolve(app.getAppPath(), '..');
const rendererDir = path.join(__dirname, '../renderer');
const preloadFile = path.join(__dirname, '../preload/index.js');
const APP_URL = 'desk://app/index.html';
const mac = process.platform === 'darwin';

const settings = new SettingsStore(path.join(app.getPath('userData'), 'settings.json'));

// Window system flags must be set before the app is ready. Native Wayland
// with text-input-v3 lets Fcitx5 place its candidate window; XWayland is the
// fallback for setups where that misbehaves.
if (process.platform === 'linux') {
  if (settings.platform() === 'x11' && !e2e) {
    app.commandLine.appendSwitch('ozone-platform', 'x11');
  } else {
    app.commandLine.appendSwitch('ozone-platform-hint', 'auto');
    app.commandLine.appendSwitch('enable-wayland-ime');
    app.commandLine.appendSwitch('wayland-text-input-version', '3');
  }
}

protocol.registerSchemesAsPrivileged([
  { scheme: 'desk', privileges: { standard: true, secure: true, supportFetchAPI: true, codeCache: true } },
]);

const CSP = [
  "default-src 'none'",
  "script-src 'self'",
  "style-src 'self' 'unsafe-inline'",
  "img-src 'self' data: blob:",
  "font-src 'self' data:",
  "connect-src 'self'",
  "worker-src 'self' blob:",
  "base-uri 'none'",
  "form-action 'none'",
  "frame-ancestors 'none'",
  "object-src 'none'",
].join('; ');

const MIME: Record<string, string> = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.woff2': 'font/woff2',
  '.wasm': 'application/wasm',
};

function serveRenderer(): void {
  protocol.handle('desk', async (request) => {
    const url = new URL(request.url);
    const notFound = () => new Response('Not found', { status: 404 });
    if (url.hostname !== 'app') return notFound();
    let relative = decodeURIComponent(url.pathname);
    if (relative === '/' || relative === '') relative = '/index.html';
    const file = path.resolve(rendererDir, `.${relative}`);
    if (!file.startsWith(rendererDir + path.sep)) return notFound();
    try {
      const body = await fs.promises.readFile(file);
      return new Response(body, {
        headers: {
          'Content-Type': MIME[path.extname(file)] ?? 'application/octet-stream',
          'Content-Security-Policy': CSP,
          'X-Content-Type-Options': 'nosniff',
          'Cache-Control': 'no-cache',
        },
      });
    } catch {
      return notFound();
    }
  });
}

function openExternal(url: string): void {
  if (/^https?:\/\//i.test(url)) void shell.openExternal(url);
}

let mainWindow: BrowserWindow | null = null;

function applyTheme(current: GuiSettings): void {
  nativeTheme.themeSource = current.theme;
}

function createWindow(): BrowserWindow {
  // macOS shows the icon of the application bundle instead.
  const icon = path.join(app.getAppPath(), 'resources', process.platform === 'win32' ? 'icon.ico' : 'icon.png');
  const win = new BrowserWindow({
    width: 1280,
    height: 840,
    minWidth: 720,
    minHeight: 480,
    show: false,
    title: 'DeskCode',
    backgroundColor: nativeTheme.shouldUseDarkColors ? '#151517' : '#ffffff',
    autoHideMenuBar: true,
    // On macOS the window's buttons sit in the page's own header.
    ...(mac ? { titleBarStyle: 'hiddenInset' as const, trafficLightPosition: { x: 16, y: 17 } } : {}),
    ...(!mac && fs.existsSync(icon) ? { icon } : {}),
    webPreferences: {
      preload: preloadFile,
      contextIsolation: true,
      sandbox: true,
      nodeIntegration: false,
      webSecurity: true,
      spellcheck: false,
      devTools: !app.isPackaged || process.env.DESK_DESKTOP_DEVTOOLS === '1',
    },
  });
  win.setMenuBarVisibility(false);
  // Show once the first frame is ready; some compositors never report that
  // for a hidden window, so show it anyway after a moment.
  const reveal = setTimeout(() => {
    if (!win.isDestroyed() && !win.isVisible()) win.show();
  }, 2000);
  win.once('ready-to-show', () => {
    clearTimeout(reveal);
    win.show();
  });
  const target = devServer ?? APP_URL;
  win.webContents.on('will-navigate', (event, url) => {
    if (url !== target) {
      event.preventDefault();
      openExternal(url);
    }
  });
  win.webContents.on('will-redirect', (event) => event.preventDefault());
  win.webContents.setWindowOpenHandler(({ url }) => {
    openExternal(url);
    return { action: 'deny' };
  });
  void win.loadURL(target);
  win.on('closed', () => {
    if (mainWindow === win) mainWindow = null;
  });
  return win;
}

const MENU_TEXT = {
  zh: {
    edit: '编辑',
    view: '视图',
    undo: '撤销',
    redo: '重做',
    cut: '剪切',
    copy: '复制',
    paste: '粘贴',
    selectAll: '全选',
    resetZoom: '实际大小',
    zoomIn: '放大',
    zoomOut: '缩小',
    fullscreen: '全屏',
    reload: '重新加载',
    devtools: '开发者工具',
    settings: '设置…',
    quit: '退出 DeskCode',
    newSession: '新建会话',
    file: '文件',
  },
  en: {
    edit: 'Edit',
    view: 'View',
    undo: 'Undo',
    redo: 'Redo',
    cut: 'Cut',
    copy: 'Copy',
    paste: 'Paste',
    selectAll: 'Select All',
    resetZoom: 'Actual Size',
    zoomIn: 'Zoom In',
    zoomOut: 'Zoom Out',
    fullscreen: 'Toggle Full Screen',
    reload: 'Reload',
    devtools: 'Developer Tools',
    settings: 'Settings…',
    quit: 'Quit DeskCode',
    newSession: 'New Session',
    file: 'File',
  },
};

/** The language of the menus the main process draws itself. */
function menuLang(current: GuiSettings): MenuLang {
  if (current.language !== 'system') return current.language;
  return app.getLocale().toLowerCase().startsWith('zh') ? 'zh' : 'en';
}

/** Asks the page to do what a menu item says, as its own button would. */
function fromMenu(command: MenuCommand): void {
  const win = mainWindow;
  if (!win || win.isDestroyed()) {
    if (command === 'quit') app.quit();
    return;
  }
  win.show();
  win.webContents.send(IPC_MENU, command);
}

/**
 * The menu (hidden; Alt shows it) carries the editing and zoom shortcuts.
 * macOS shows it at the top of the screen, with the application's own menu.
 */
function buildMenu(current: GuiSettings): void {
  const dev = !app.isPackaged;
  const text = MENU_TEXT[menuLang(current)];
  const own: MenuItemConstructorOptions[] = [
    {
      label: 'DeskCode',
      submenu: [
        { role: 'about', label: 'DeskCode' },
        { type: 'separator' },
        { label: text.settings, accelerator: 'Cmd+,', click: () => fromMenu('settings') },
        { type: 'separator' },
        { role: 'hide' },
        { role: 'hideOthers' },
        { role: 'unhide' },
        { type: 'separator' },
        // Asks first while a conversation is running, like Ctrl+Q elsewhere.
        { label: text.quit, accelerator: 'Cmd+Q', click: () => fromMenu('quit') },
      ],
    },
    {
      label: text.file,
      submenu: [{ label: text.newSession, accelerator: 'Cmd+N', click: () => fromMenu('newSession') }, { type: 'separator' }, { role: 'close' }],
    },
  ];
  const template: MenuItemConstructorOptions[] = [
    ...(mac ? own : []),
    {
      label: text.edit,
      submenu: [
        { role: 'undo', label: text.undo },
        { role: 'redo', label: text.redo },
        { type: 'separator' },
        { role: 'cut', label: text.cut },
        { role: 'copy', label: text.copy },
        { role: 'paste', label: text.paste },
        { role: 'selectAll', label: text.selectAll },
      ],
    },
    {
      label: text.view,
      submenu: [
        { role: 'resetZoom', label: text.resetZoom },
        { role: 'zoomIn', label: text.zoomIn },
        { role: 'zoomOut', label: text.zoomOut },
        { type: 'separator' },
        { role: 'togglefullscreen', label: text.fullscreen },
        // F12, so that Ctrl+Shift+I stays free for the details panel.
        ...(dev
          ? ([
              { type: 'separator' },
              { role: 'reload', label: text.reload },
              { role: 'toggleDevTools', label: text.devtools, accelerator: 'F12' },
            ] as MenuItemConstructorOptions[])
          : []),
      ],
    },
    ...(mac ? ([{ role: 'windowMenu' }] as MenuItemConstructorOptions[]) : []),
  ];
  Menu.setApplicationMenu(Menu.buildFromTemplate(template));
}

function harden(): void {
  session.defaultSession.setPermissionRequestHandler((_contents, _permission, callback) => callback(false));
  session.defaultSession.setPermissionCheckHandler(() => false);
  app.on('web-contents-created', (_event, contents) => {
    contents.on('will-attach-webview', (event) => event.preventDefault());
  });
}

if (!app.requestSingleInstanceLock()) {
  app.quit();
} else {
  // An installed app runs the desk it ships with (resources/bin/desk).
  const daemon = new Daemon(settings, devRoot, app.isPackaged ? path.join(process.resourcesPath, 'bin') : null);
  const backend = new Backend(daemon, settings, {
    origins: devServer ? [new URL(devServer).origin + '/'] : ['desk://app/'],
    e2e,
    window: () => mainWindow,
  });
  const resources = path.join(app.getAppPath(), 'resources');
  const background = new Background({
    window: () => mainWindow,
    createWindow: openWindow,
    enabled: () => settings.get().closeToTray,
    notifications: () => settings.get().notifications,
    noticeShown: () => settings.trayNoticeShown(),
    markNotice: () => settings.markTrayNotice(),
    icons: [path.join(resources, mac ? 'trayTemplate.png' : 'tray.png'), path.join(resources, 'icon.png')],
    e2e,
  });
  // End-to-end tests read what was copied, notified or exported from here,
  // and what happened when the window was closed.
  if (e2e) Object.assign(globalThis, { deskE2E: backend, deskBackground: background });
  backend.onSettings = (current) => {
    applyTheme(current);
    buildMenu(current);
    background.update(current.closeToTray, menuLang(current));
  };

  function openWindow(): BrowserWindow {
    const win = createWindow();
    mainWindow = win;
    background.attach(win);
    // The page learns from here that nobody can see it while the window is
    // hidden: what Chromium reports about visibility differs between setups.
    win.on('hide', () => win.webContents.send(IPC_WINDOW, false));
    win.on('show', () => win.webContents.send(IPC_WINDOW, true));
    // A reloaded page has lost its terminals' screens; end their shells.
    win.webContents.on('did-finish-load', () => backend.terminals.killAll());
    return win;
  }

  // DeskCode launched again while it runs, perhaps hidden: show this one.
  app.on('second-instance', () => background.show());
  // The Dock icon (macOS) brings the window back.
  app.on('activate', () => background.show());
  // Windows groups the window and its notifications under this name.
  if (process.platform === 'win32') app.setAppUserModelId('org.milorgs.deskcode-desktop');

  void app.whenReady().then(() => {
    const current = settings.get();
    applyTheme(current);
    serveRenderer();
    harden();
    buildMenu(current);
    backend.register();
    openWindow();
    background.update(current.closeToTray, menuLang(current));
    void adoptShellPath().then(() => daemon.start());
    watchForNewCopy(() => mainWindow?.webContents.send(IPC_UPDATE, true));
  });

  // Only when closing the window does not keep DeskCode in the background.
  app.on('window-all-closed', () => app.quit());

  // Stop the serve this app started before exiting; its sessions are saved
  // and come back as history next time.
  let stopping = false;
  app.on('before-quit', (event) => {
    background.markQuitting();
    if (stopping) return;
    stopping = true;
    event.preventDefault();
    backend.shutdown();
    void daemon.stop().finally(() => app.quit());
  });
  process.on('exit', () => daemon.kill());
}
