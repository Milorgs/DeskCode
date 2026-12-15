// Builds node-pty, the native module behind the terminal drawer, on this
// machine. node-pty uses Node-API, so a build against the system Node's
// headers loads in Electron too; with headers installed locally (most
// distributions put them in /usr/include/node) nothing is downloaded.
//
//   node scripts/build-pty.mjs [--force] [--allow-download]
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';

const desktop = path.resolve(import.meta.dirname, '..');
const pkg = path.join(desktop, 'node_modules', 'node-pty');
const built = path.join(pkg, 'build', 'Release', 'pty.node');
const force = process.argv.includes('--force');
const allowDownload = process.argv.includes('--allow-download');

if (!fs.existsSync(path.join(pkg, 'package.json'))) {
  console.error('node-pty is not installed: run npm install in desktop/ first.');
  process.exit(1);
}

const prefix = path.resolve(path.dirname(process.execPath), '..');

function findGyp() {
  const candidates = [
    process.env.npm_config_node_gyp,
    path.join(prefix, 'lib', 'node_modules', 'npm', 'node_modules', 'node-gyp', 'bin', 'node-gyp.js'),
    path.join(prefix, 'lib', 'node_modules', 'node-gyp', 'bin', 'node-gyp.js'),
    '/usr/lib/node_modules/npm/node_modules/node-gyp/bin/node-gyp.js',
    '/usr/lib/node_modules/node-gyp/bin/node-gyp.js',
  ];
  return candidates.find((file) => file && fs.existsSync(file));
}

/** A directory whose include/node has the headers node-gyp needs. */
function findHeaders() {
  for (const dir of [prefix, '/usr', '/usr/local']) {
    const include = path.join(dir, 'include', 'node');
    if (['node_api.h', 'common.gypi', 'config.gypi'].every((name) => fs.existsSync(path.join(include, name)))) return dir;
  }
  return null;
}

/** Loads the module in Electron's own Node and opens a pty. */
function check() {
  const electron = createRequire(path.join(desktop, 'package.json'))('electron');
  const probe =
    "const p=require(process.argv[1]).spawn('/bin/sh',['-c','exit 7'],{cols:80,rows:24});" +
    'p.onExit(e=>process.exit(e.exitCode===7?0:1));setTimeout(()=>process.exit(2),10000);';
  const result = spawnSync(electron, ['-e', probe, pkg], {
    env: { ...process.env, ELECTRON_RUN_AS_NODE: '1' },
    stdio: ['ignore', 'inherit', 'inherit'],
  });
  return result.status === 0;
}

if (fs.existsSync(built) && !force) {
  if (check()) {
    console.log(`node-pty is ready: ${built}`);
    process.exit(0);
  }
  console.log('node-pty is built but does not load in Electron; rebuilding.');
}

const gyp = findGyp();
if (!gyp) {
  console.error('node-gyp was not found. Install it (for example `pacman -S node-gyp` or `npm install -g node-gyp`) and run this again.');
  process.exit(1);
}
const headers = findHeaders();
const args = [gyp, 'rebuild'];
if (headers) {
  args.push(`--nodedir=${headers}`);
} else if (!allowDownload) {
  console.error(
    'No Node.js headers were found under include/node, so node-gyp would download them\n' +
      `(about 10 MB from https://nodejs.org/download/release/${process.version}/).\n` +
      'Install your distribution\'s Node.js headers, or run again with --allow-download.',
  );
  process.exit(2);
}

console.log(`Building node-pty with ${headers ? `the headers in ${headers}/include/node` : 'downloaded headers'}…`);
const result = spawnSync(process.execPath, args, { cwd: pkg, stdio: 'inherit' });
if (result.status !== 0 || !fs.existsSync(built)) {
  console.error('Building node-pty failed: the terminal drawer stays unavailable.');
  process.exit(1);
}
if (!check()) {
  console.error('node-pty was built but does not load in Electron.');
  process.exit(1);
}
console.log(`node-pty is ready: ${built}`);
