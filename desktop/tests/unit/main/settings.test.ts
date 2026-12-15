import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { afterAll, describe, expect, it, vi } from 'vitest';

vi.mock('electron', () => ({ safeStorage: { isEncryptionAvailable: () => false } }));

const { SettingsStore } = await import('../../../src/main/settings');

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-unit-'));
afterAll(() => fs.rmSync(root, { recursive: true, force: true }));

describe('running in the background', () => {
  it('is on by default and remembered when switched off', () => {
    const file = path.join(root, 'a', 'settings.json');
    const store = new SettingsStore(file);
    expect(store.get().closeToTray).toBe(true);
    expect(store.update({ closeToTray: false }).closeToTray).toBe(false);
    expect(new SettingsStore(file).get().closeToTray).toBe(false);
    // Other changes leave it alone.
    store.update({ theme: 'dark' });
    expect(new SettingsStore(file).get().closeToTray).toBe(false);
  });

  it('gives the "still running" notice only once, across restarts', () => {
    const file = path.join(root, 'b', 'settings.json');
    const store = new SettingsStore(file);
    expect(store.trayNoticeShown()).toBe(false);
    store.markTrayNotice();
    expect(store.trayNoticeShown()).toBe(true);
    const again = new SettingsStore(file);
    expect(again.trayNoticeShown()).toBe(true);
    again.update({ notifications: false });
    expect(new SettingsStore(file).trayNoticeShown()).toBe(true);
    // Not part of what the window sees.
    expect(Object.keys(again.get())).not.toContain('trayNoticeShown');
  });

  it('falls back to the default for a value that is not a switch', () => {
    const file = path.join(root, 'c', 'settings.json');
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, JSON.stringify({ closeToTray: 'no', trayNoticeShown: 'yes' }));
    const store = new SettingsStore(file);
    expect(store.get().closeToTray).toBe(true);
    expect(store.trayNoticeShown()).toBe(false);
  });

  it('keeps members for later, one per name and only usable ones', () => {
    const file = path.join(root, 'd', 'settings.json');
    const store = new SettingsStore(file);
    const member = { name: '评审', persona: '', profile: 'A', permission: 'read', join: true, review: true, autofix: false, auto: true } as const;
    store.update({ savedMembers: [member, { ...member, profile: 'B' }, { ...member, name: '' }, { ...member, name: '测试', permission: 'root' as 'read' }] });
    const kept = new SettingsStore(file).get().savedMembers;
    expect(kept).toEqual([member, { ...member, name: '测试', permission: 'read' }]);
    expect(new SettingsStore(file).get().tourSeen).toBe(false);
    store.update({ tourSeen: true });
    expect(new SettingsStore(file).get().tourSeen).toBe(true);
  });
});
