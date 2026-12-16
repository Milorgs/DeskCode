// The app's own settings, kept in Electron's userData directory
// (~/.config/DeskCode Desktop/settings.json). DeskCode's own configuration in
// ~/.config/desk-agent is never read or written here.
import { safeStorage } from 'electron';
import fs from 'node:fs';
import path from 'node:path';
import { SAVED_MEMBER_LIMIT, type GuiSettings, type Language, type SavedMember, type SettingsPatch, type Theme } from '../shared/ipc';
import { MEMBER_PERMISSIONS } from '../shared/protocol';

interface StoredSettings {
  workspaces: string[];
  theme: Theme;
  language: Language;
  platform: 'auto' | 'x11';
  connection: { mode: 'managed' | 'external'; url: string; token?: string };
  lastWorkspace: string;
  notifications: boolean;
  closeToTray: boolean;
  /** The "still running in the background" notice went out once already. */
  trayNoticeShown: boolean;
  savedMembers: SavedMember[];
  tourSeen: boolean;
}

const DEFAULTS: StoredSettings = {
  workspaces: [],
  theme: 'system',
  language: 'system',
  platform: 'auto',
  connection: { mode: 'managed', url: 'http://127.0.0.1:7890' },
  lastWorkspace: '',
  notifications: true,
  closeToTray: true,
  trayNoticeShown: false,
  savedMembers: [],
  tourSeen: false,
};

const MAX_WORKSPACES = 50;

function oneOf<T extends string>(value: unknown, allowed: readonly T[], fallback: T): T {
  return typeof value === 'string' && (allowed as readonly string[]).includes(value) ? (value as T) : fallback;
}

/** A path the way desk writes it: forward slashes on Windows too, so one folder has one name. */
export function plainPath(value: string, platform: string = process.platform): string {
  return platform === 'win32' ? value.replace(/\\/g, '/') : value;
}

function cleanPath(value: unknown): string {
  if (typeof value !== 'string' || value.length === 0 || value.length > 4096 || value.includes('\0')) return '';
  return path.isAbsolute(value) ? plainPath(path.normalize(value)) : '';
}

/** http(s) origin of a desk serve address, or '' when it is not one. */
export function cleanServeUrl(value: unknown): string {
  if (typeof value !== 'string' || value.length > 2048) return '';
  try {
    const url = new URL(value.trim());
    if (url.protocol !== 'http:' && url.protocol !== 'https:') return '';
    if (url.username || url.password) return '';
    return url.origin;
  } catch {
    return '';
  }
}

/** Saved members with usable fields, one per name; serve checks them again when they join. */
function cleanMembers(value: unknown): SavedMember[] {
  if (!Array.isArray(value)) return [];
  const members: SavedMember[] = [];
  for (const item of value) {
    const input = (item && typeof item === 'object' ? item : {}) as Record<string, unknown>;
    const name = typeof input.name === 'string' ? input.name.trim().slice(0, 100) : '';
    const profile = typeof input.profile === 'string' ? input.profile.slice(0, 200) : '';
    if (!name || !profile || members.some((member) => member.name === name)) continue;
    members.push({
      name,
      profile,
      persona: typeof input.persona === 'string' ? input.persona.slice(0, 4000) : '',
      permission: oneOf(input.permission, MEMBER_PERMISSIONS, 'read'),
      join: input.join !== false,
      review: input.review === true,
      autofix: input.autofix === true,
      auto: input.auto === true,
    });
    if (members.length >= SAVED_MEMBER_LIMIT) break;
  }
  return members;
}

function normalize(raw: unknown): StoredSettings {
  const input = (raw && typeof raw === 'object' ? raw : {}) as Record<string, unknown>;
  const connection = (input.connection && typeof input.connection === 'object' ? input.connection : {}) as Record<string, unknown>;
  const workspaces: string[] = [];
  if (Array.isArray(input.workspaces)) {
    for (const item of input.workspaces) {
      const dir = cleanPath(item);
      if (dir && !workspaces.includes(dir)) workspaces.push(dir);
      if (workspaces.length >= MAX_WORKSPACES) break;
    }
  }
  return {
    workspaces,
    theme: oneOf(input.theme, ['system', 'light', 'dark'] as const, DEFAULTS.theme),
    language: oneOf(input.language, ['system', 'zh', 'en'] as const, DEFAULTS.language),
    platform: oneOf(input.platform, ['auto', 'x11'] as const, DEFAULTS.platform),
    connection: {
      mode: oneOf(connection.mode, ['managed', 'external'] as const, 'managed'),
      url: cleanServeUrl(connection.url) || DEFAULTS.connection.url,
      ...(typeof connection.token === 'string' && connection.token.length < 8192 ? { token: connection.token } : {}),
    },
    lastWorkspace: cleanPath(input.lastWorkspace),
    notifications: typeof input.notifications === 'boolean' ? input.notifications : DEFAULTS.notifications,
    closeToTray: typeof input.closeToTray === 'boolean' ? input.closeToTray : DEFAULTS.closeToTray,
    trayNoticeShown: input.trayNoticeShown === true,
    savedMembers: cleanMembers(input.savedMembers),
    tourSeen: input.tourSeen === true,
  };
}

/** Whether a token can be kept encrypted by the desktop keyring. */
function canEncrypt(): boolean {
  try {
    if (!safeStorage.isEncryptionAvailable()) return false;
    const backend = (safeStorage as { getSelectedStorageBackend?: () => string }).getSelectedStorageBackend?.();
    return backend !== 'basic_text' && backend !== 'unknown';
  } catch {
    return false;
  }
}

export class SettingsStore {
  private data: StoredSettings;
  /** Token for an external serve that could not be stored encrypted. */
  private memoryToken: string | null = null;

  constructor(private readonly file: string) {
    let raw: unknown = {};
    try {
      raw = JSON.parse(fs.readFileSync(file, 'utf8'));
    } catch {
      raw = {};
    }
    this.data = normalize(raw);
  }

  get(): GuiSettings {
    const { token, ...connection } = this.data.connection;
    return {
      workspaces: [...this.data.workspaces],
      theme: this.data.theme,
      language: this.data.language,
      platform: this.data.platform,
      connection: { ...connection, hasToken: !!token || !!this.memoryToken, tokenStored: !!token },
      lastWorkspace: this.data.lastWorkspace,
      notifications: this.data.notifications,
      closeToTray: this.data.closeToTray,
      savedMembers: this.data.savedMembers.map((member) => ({ ...member })),
      tourSeen: this.data.tourSeen,
    };
  }

  trayNoticeShown(): boolean {
    return this.data.trayNoticeShown;
  }

  markTrayNotice(): void {
    this.data = { ...this.data, trayNoticeShown: true };
    this.save();
  }

  platform(): 'auto' | 'x11' {
    return this.data.platform;
  }

  connection(): { mode: 'managed' | 'external'; url: string } {
    return { mode: this.data.connection.mode, url: this.data.connection.url };
  }

  externalToken(): string | null {
    if (this.memoryToken) return this.memoryToken;
    const stored = this.data.connection.token;
    if (!stored) return null;
    try {
      return safeStorage.decryptString(Buffer.from(stored, 'base64'));
    } catch {
      return null;
    }
  }

  update(patch: SettingsPatch): GuiSettings {
    const next: StoredSettings = normalize({ ...this.data, ...patch, connection: this.data.connection });
    if (patch.connection) {
      const url = cleanServeUrl(patch.connection.url);
      if (!url) throw new Error('bad_url');
      next.connection = { mode: patch.connection.mode === 'external' ? 'external' : 'managed', url };
      const token = patch.connection.token;
      if (token === undefined) {
        if (this.data.connection.token) next.connection.token = this.data.connection.token;
      } else {
        this.memoryToken = null;
        if (token && token.length <= 4096) {
          if (canEncrypt()) next.connection.token = safeStorage.encryptString(token).toString('base64');
          else this.memoryToken = token;
        }
      }
    }
    this.data = next;
    this.save();
    return this.get();
  }

  addWorkspace(dir: string): GuiSettings {
    const clean = cleanPath(dir);
    if (!clean) return this.get();
    const workspaces = [clean, ...this.data.workspaces.filter((item) => item !== clean)].slice(0, MAX_WORKSPACES);
    return this.update({ workspaces, lastWorkspace: clean });
  }

  private save(): void {
    fs.mkdirSync(path.dirname(this.file), { recursive: true, mode: 0o700 });
    const tmp = `${this.file}.${process.pid}.tmp`;
    fs.writeFileSync(tmp, JSON.stringify(this.data, null, 2) + '\n', { mode: 0o600 });
    fs.renameSync(tmp, this.file);
  }
}
