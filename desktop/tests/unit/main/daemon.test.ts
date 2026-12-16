import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { afterAll, describe, expect, it, vi } from 'vitest';

vi.mock('electron', () => ({ safeStorage: { isEncryptionAvailable: () => false } }));

const { findDesk } = await import('../../../src/main/daemon');
const { cleanServeUrl } = await import('../../../src/main/settings');

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-unit-'));
afterAll(() => fs.rmSync(root, { recursive: true, force: true }));

function executable(dir: string): string {
  fs.mkdirSync(dir, { recursive: true });
  const file = path.join(dir, process.platform === 'win32' ? 'desk.exe' : 'desk');
  fs.writeFileSync(file, '#!/bin/sh\n', { mode: 0o755 });
  return file;
}

describe('findDesk', () => {
  it('prefers DESK_BIN, then the repository build, the bundled engine, then PATH', () => {
    const custom = executable(path.join(root, 'custom'));
    const repo = executable(path.join(root, 'repo', 'build'));
    const bundled = executable(path.join(root, 'app', 'resources', 'bin'));
    const onPath = executable(path.join(root, 'bin'));
    const env = { PATH: path.dirname(onPath) };
    // Not this machine's own ~/.local/bin/desk.
    vi.spyOn(os, 'homedir').mockReturnValue(path.join(root, 'home'));
    expect(findDesk({ DESK_BIN: custom, ...env }, path.join(root, 'repo'))).toEqual({ path: custom, source: 'env' });
    expect(findDesk(env, path.join(root, 'repo'))).toEqual({ path: repo, source: 'dev' });
    // An installed app runs its own copy even when another desk is on PATH.
    expect(findDesk(env, null, path.dirname(bundled))).toEqual({ path: bundled, source: 'bundled' });
    expect(findDesk(env, null, path.join(root, 'app', 'missing'))?.path).toBe(onPath);
    expect(findDesk(env, null)).toEqual({ path: onPath, source: 'path' });
    const user = executable(path.join(root, 'home', '.local', 'bin'));
    expect(findDesk(env, null)).toEqual({ path: user, source: 'user' });
    expect(findDesk({ DESK_BIN: path.join(root, 'missing'), ...env }, null, path.dirname(bundled))).toBeNull();
  });
});

describe('cleanServeUrl', () => {
  it('keeps only http(s) origins without credentials', () => {
    expect(cleanServeUrl('http://127.0.0.1:7890/x?y')).toBe('http://127.0.0.1:7890');
    expect(cleanServeUrl(' https://host.example ')).toBe('https://host.example');
    expect(cleanServeUrl('http://user:pw@127.0.0.1:7890')).toBe('');
    expect(cleanServeUrl('file:///etc/passwd')).toBe('');
    expect(cleanServeUrl('not a url')).toBe('');
  });
});
