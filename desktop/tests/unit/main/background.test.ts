import { beforeEach, describe, expect, it, vi } from 'vitest';

const fake = vi.hoisted(() => {
  const state = {
    trays: [] as FakeTray[],
    notices: [] as FakeNotice[],
    quit: 0,
    trayFails: false,
  };
  class FakeTray {
    listeners = new Map<string, () => void>();
    tooltip = '';
    menu: { template: { label?: string; type?: string; click?: () => void }[] } | null = null;
    destroyed = false;
    constructor(public image: { file?: string }) {
      if (state.trayFails) throw new Error('no tray');
      state.trays.push(this);
    }
    on(event: string, listener: () => void) {
      this.listeners.set(event, listener);
      return this;
    }
    setToolTip(text: string) {
      this.tooltip = text;
    }
    setContextMenu(menu: FakeTray['menu']) {
      this.menu = menu;
    }
    destroy() {
      this.destroyed = true;
    }
  }
  class FakeNotice {
    shown = false;
    listeners = new Map<string, () => void>();
    constructor(public options: { title: string; body: string }) {
      state.notices.push(this);
    }
    static isSupported() {
      return true;
    }
    on(event: string, listener: () => void) {
      this.listeners.set(event, listener);
      return this;
    }
    show() {
      this.shown = true;
    }
  }
  return { state, FakeTray, FakeNotice };
});

vi.mock('electron', () => ({
  app: { quit: () => fake.state.quit++, isReady: () => true },
  Menu: { buildFromTemplate: (template: unknown) => ({ template }) },
  nativeImage: {
    createFromPath: (file: string) => ({ file, isEmpty: () => file.endsWith('missing.png') }),
    createEmpty: () => ({ isEmpty: () => true }),
  },
  Notification: fake.FakeNotice,
  Tray: fake.FakeTray,
}));

const { Background, trayMenu } = await import('../../../src/main/background');
type Options = ConstructorParameters<typeof Background>[0];

class FakeWindow {
  visible = true;
  minimized = false;
  destroyed = false;
  focused = false;
  private onClose: ((event: { preventDefault(): void }) => void) | null = null;
  on(event: string, listener: (event: { preventDefault(): void }) => void) {
    if (event === 'close') this.onClose = listener;
  }
  /** Clicks the close button; true when the window really closed. */
  close(): boolean {
    let prevented = false;
    this.onClose?.({ preventDefault: () => (prevented = true) });
    if (!prevented) this.destroyed = true;
    return !prevented;
  }
  hide() {
    this.visible = false;
  }
  show() {
    this.visible = true;
  }
  focus() {
    this.focused = true;
  }
  restore() {
    this.minimized = false;
  }
  isMinimized() {
    return this.minimized;
  }
  isDestroyed() {
    return this.destroyed;
  }
}

function setup(overrides: Partial<Options> = {}) {
  let win: FakeWindow | null = new FakeWindow();
  let noticeShown = false;
  const made: FakeWindow[] = [];
  const options: Options = {
    window: () => win as unknown as Electron.BrowserWindow,
    createWindow: () => {
      win = new FakeWindow();
      made.push(win);
      return win as unknown as Electron.BrowserWindow;
    },
    enabled: () => true,
    notifications: () => true,
    noticeShown: () => noticeShown,
    markNotice: () => {
      noticeShown = true;
    },
    icons: ['/app/resources/tray.png', '/app/resources/icon.png'],
    e2e: false,
    ...overrides,
  };
  const background = new Background(options);
  background.attach(win as unknown as Electron.BrowserWindow);
  return { background, window: () => win as FakeWindow, made };
}

beforeEach(() => {
  fake.state.trays.length = 0;
  fake.state.notices.length = 0;
  fake.state.quit = 0;
  fake.state.trayFails = false;
});

describe('closing the window', () => {
  it('hides it instead, and says once that DeskCode is still running', () => {
    const { background, window } = setup();
    background.update(true, 'zh');
    expect(window().close()).toBe(false);
    expect(window().visible).toBe(false);
    expect(background.hidden).toBe(1);
    expect(fake.state.notices.map((notice) => notice.options.title)).toEqual(['DeskCode 仍在后台运行']);
    expect(fake.state.notices[0].shown).toBe(true);
    // Its click brings the window back.
    fake.state.notices[0].listeners.get('click')?.();
    expect(window().visible).toBe(true);
    expect(window().focused).toBe(true);
    expect(window().close()).toBe(false);
    expect(background.hidden).toBe(2);
    expect(fake.state.notices).toHaveLength(1);
  });

  it('gives no notice while notifications are off', () => {
    const { background, window } = setup({ notifications: () => false });
    background.update(true, 'en');
    expect(window().close()).toBe(false);
    expect(background.notices).toBe(0);
    expect(fake.state.notices).toHaveLength(0);
  });

  it('closes for real when quitting, when switched off, or without a tray icon', () => {
    const quitting = setup();
    quitting.background.update(true, 'en');
    quitting.background.markQuitting();
    expect(quitting.window().close()).toBe(true);

    const off = setup({ enabled: () => false });
    off.background.update(false, 'en');
    expect(off.window().close()).toBe(true);
    expect(off.background.hidden).toBe(0);

    fake.state.trayFails = true;
    const noTray = setup();
    noTray.background.update(true, 'en');
    expect(noTray.window().close()).toBe(true);
  });

  it('keeps no tray icon and shows nothing in end-to-end tests, but still hides', () => {
    const { background, window } = setup({ e2e: true });
    background.update(true, 'zh');
    expect(fake.state.trays).toHaveLength(0);
    expect(window().close()).toBe(false);
    expect(background.notices).toBe(1);
    expect(fake.state.notices).toHaveLength(0);
  });
});

describe('showing the window again', () => {
  it('restores a minimized or hidden window, or makes a new one', () => {
    const { background, window, made } = setup();
    window().minimized = true;
    window().visible = false;
    background.show();
    expect(window()).toMatchObject({ minimized: false, visible: true, focused: true });
    expect(made).toHaveLength(0);
    window().destroyed = true;
    background.show();
    expect(made).toHaveLength(1);
    expect(window().visible).toBe(true);
  });

  it('does nothing once DeskCode is quitting', () => {
    const { background, window } = setup();
    window().visible = false;
    background.markQuitting();
    background.show();
    expect(window().visible).toBe(false);
  });
});

describe('the tray icon', () => {
  it('is there exactly while closing hides the window, in the chosen language', () => {
    const { background, window } = setup();
    background.update(true, 'zh');
    expect(fake.state.trays).toHaveLength(1);
    const tray = fake.state.trays[0];
    expect(tray.image.file).toBe('/app/resources/tray.png');
    expect(tray.tooltip).toBe('DeskCode');
    expect(tray.menu?.template.map((item) => item.label ?? item.type)).toEqual(['打开 DeskCode', 'separator', '退出 DeskCode']);
    // Clicking the icon brings the window back; Quit quits.
    // macOS opens the menu on a click instead.
    window().visible = false;
    if (process.platform === 'darwin') tray.menu?.template[0].click?.();
    else tray.listeners.get('click')?.();
    expect(window().visible).toBe(true);
    tray.menu?.template[2].click?.();
    expect(fake.state.quit).toBe(1);
    // A language change keeps the icon and redraws its menu.
    background.update(true, 'en');
    expect(fake.state.trays).toHaveLength(1);
    expect(tray.menu?.template.map((item) => item.label ?? item.type)).toEqual(['Open DeskCode', 'separator', 'Quit DeskCode']);
    background.update(false, 'en');
    expect(tray.destroyed).toBe(true);
    background.update(true, 'en');
    expect(fake.state.trays).toHaveLength(2);
  });

  it('falls back to the app icon when its own image is missing', () => {
    const { background } = setup({ icons: ['/app/resources/missing.png', '/app/resources/icon.png'] });
    background.update(true, 'en');
    expect(fake.state.trays[0].image.file).toBe('/app/resources/icon.png');
  });

  it('has a menu to open and to quit', () => {
    const open = vi.fn();
    const quit = vi.fn();
    const menu = trayMenu('en', { open, quit });
    menu[0].click?.(undefined as never, undefined, undefined as never);
    menu[2].click?.(undefined as never, undefined, undefined as never);
    expect(open).toHaveBeenCalledOnce();
    expect(quit).toHaveBeenCalledOnce();
  });
});
