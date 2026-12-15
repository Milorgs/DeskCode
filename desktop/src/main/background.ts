// Keeps DeskCode running after its window is closed. The window only hides,
// so conversations go on and their notifications still come; the tray icon
// or launching DeskCode again brings the window back, and Quit (tray menu,
// Ctrl+Q, command palette) ends the app together with its desk serve.
import { app, Menu, nativeImage, Notification, Tray, type BrowserWindow, type MenuItemConstructorOptions } from 'electron';

export type MenuLang = 'zh' | 'en';

const mac = process.platform === 'darwin';

export const BACKGROUND_TEXT = {
  zh: {
    open: '打开 DeskCode',
    quit: '退出 DeskCode',
    noticeTitle: 'DeskCode 仍在后台运行',
    noticeBody: mac
      ? '对话会继续进行。点程序坞或菜单栏里的图标回到窗口；要彻底退出，按 Cmd+Q。'
      : '对话会继续进行。点托盘图标回到窗口；要彻底退出，在托盘菜单里选「退出 DeskCode」或按 Ctrl+Q。',
  },
  en: {
    open: 'Open DeskCode',
    quit: 'Quit DeskCode',
    noticeTitle: 'DeskCode is still running',
    noticeBody: mac
      ? 'Conversations keep going. Click the icon in the Dock or the menu bar to come back; press Cmd+Q to quit.'
      : 'Conversations keep going. Click the tray icon to come back; to quit, choose Quit DeskCode in its menu or press Ctrl+Q.',
  },
} as const;

/** The tray icon's menu. */
export function trayMenu(lang: MenuLang, actions: { open: () => void; quit: () => void }): MenuItemConstructorOptions[] {
  const text = BACKGROUND_TEXT[lang];
  return [{ label: text.open, click: actions.open }, { type: 'separator' }, { label: text.quit, click: actions.quit }];
}

export interface BackgroundOptions {
  /** The window, when there is one. */
  window: () => BrowserWindow | null;
  /** Makes the window again when there is none. */
  createWindow: () => BrowserWindow;
  /** Whether closing the window should hide it (the closeToTray setting). */
  enabled: () => boolean;
  /** Whether desktop notifications are on. */
  notifications: () => boolean;
  /** The one-time "still running" notice. */
  noticeShown: () => boolean;
  markNotice: () => void;
  /** Tray icon images, the first that loads wins. */
  icons: string[];
  /** End-to-end tests put nothing on the real desktop: no tray icon, no notice. */
  e2e: boolean;
}

export class Background {
  private tray: Tray | null = null;
  /** Without a tray icon there is no way back to a hidden window but launching again; closing then quits. */
  private trayFailed = false;
  private lang: MenuLang = 'en';
  private quitting = false;
  private notice: Notification | null = null;
  /** What end-to-end tests read: windows hidden instead of closed, notices given. */
  hidden = 0;
  notices = 0;

  constructor(private readonly options: BackgroundOptions) {}

  /** The app is on its way out: the window may close now. */
  markQuitting(): void {
    this.quitting = true;
  }

  /** Makes a window's close button hide it while DeskCode keeps running in the background. */
  attach(win: BrowserWindow): void {
    win.on('close', (event) => {
      if (this.quitting || !this.options.enabled() || this.trayFailed) return;
      event.preventDefault();
      win.hide();
      this.hidden += 1;
      this.tellOnce();
    });
  }

  /** Brings the window back: tray icon, the notice, or DeskCode launched again. */
  show(): void {
    // A second launch can arrive before this one is ready; its window comes anyway.
    if (this.quitting || !app.isReady()) return;
    let win = this.options.window();
    if (!win || win.isDestroyed()) win = this.options.createWindow();
    if (win.isMinimized()) win.restore();
    win.show();
    win.focus();
  }

  /** Follows the settings: the tray icon is there exactly while closing the window hides it. */
  update(enabled: boolean, lang: MenuLang): void {
    this.lang = lang;
    if (!enabled || this.options.e2e) {
      this.tray?.destroy();
      this.tray = null;
      return;
    }
    if (!this.tray) {
      try {
        this.tray = new Tray(this.icon());
      } catch {
        this.trayFailed = true;
        return;
      }
      this.trayFailed = false;
      // On macOS a click opens the menu, which has "Open DeskCode" first.
      if (!mac) this.tray.on('click', () => this.show());
    }
    this.tray.setToolTip('DeskCode');
    this.tray.setContextMenu(Menu.buildFromTemplate(trayMenu(lang, { open: () => this.show(), quit: () => app.quit() })));
  }

  private icon(): Electron.NativeImage {
    for (const file of this.options.icons) {
      const image = nativeImage.createFromPath(file);
      if (!image.isEmpty()) return image;
    }
    return nativeImage.createEmpty();
  }

  /** The first time the window hides, say that DeskCode is still there. */
  private tellOnce(): void {
    if (this.options.noticeShown() || !this.options.notifications()) return;
    this.options.markNotice();
    this.notices += 1;
    if (this.options.e2e || !Notification.isSupported()) return;
    const text = BACKGROUND_TEXT[this.lang];
    // Kept here so that a click still reaches it after a garbage collection.
    this.notice = new Notification({ title: text.noticeTitle, body: text.noticeBody });
    this.notice.on('click', () => this.show());
    this.notice.show();
  }
}
