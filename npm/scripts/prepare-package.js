#!/usr/bin/env node
'use strict';

// npm prepack hook: copy the locally built compilers into prebuilds/ so the
// publish tarball is self-contained. Validates that both compiler binaries
// match package.json's version (prevents shipping a stale binary under a new
// version). Runs before `npm pack`/`npm publish`; not included in the
// published tarball (npm runs it before packing, and `files` excludes scripts).

const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const pkgDir = path.join(__dirname, '..');
const repoRoot = path.resolve(pkgDir, '..');
const pkg = JSON.parse(fs.readFileSync(path.join(pkgDir, 'package.json'), 'utf8'));

function fail(message) {
  console.error(`prepare-package: ${message}`);
  process.exit(1);
}

// The compiler version is a literal in src/main.cpp; require package.json to
// agree with it so a release cannot mix versions.
const mainSrc = fs.readFileSync(path.join(repoRoot, 'src', 'main.cpp'), 'utf8');
const srcVersion = /Hydrogen \(H\) (\d+\.\d+\.\d+)/.exec(mainSrc);
if (!srcVersion || srcVersion[1] !== pkg.version) {
  fail(`package.json is ${pkg.version} but src/main.cpp declares ${srcVersion ? srcVersion[1] : 'unknown'}; bump both together.`);
}
const expected = `Hydrogen (H) ${pkg.version}`;

const prebuildsDir = path.join(pkgDir, 'prebuilds');

// Repository resource directories shipped inside the package so `npm install`
// users get the examples, standard library and docs without cloning the repo.
const resourceDirs = ['examples', 'stdlib', 'docs'];
const copyStats = new Map();

function copyTree(src, dest, stats) {
  fs.mkdirSync(dest, { recursive: true });
  for (const entry of fs.readdirSync(src, { withFileTypes: true })) {
    if (entry.name === '__pycache__' || entry.name === '.DS_Store') continue;
    const s = path.join(src, entry.name);
    const d = path.join(dest, entry.name);
    if (entry.isDirectory()) {
      copyTree(s, d, stats);
    } else if (entry.isFile()) {
      fs.copyFileSync(s, d);
      fs.chmodSync(d, fs.statSync(s).mode & 0o777);
      stats.files += 1;
      stats.bytes += fs.statSync(d).size;
    }
  }
}

for (const name of resourceDirs) {
  const src = path.join(repoRoot, name);
  if (!fs.existsSync(src) || !fs.statSync(src).isDirectory()) {
    fail(`resource directory not found: ${src}`);
  }
  const dest = path.join(pkgDir, name);
  fs.rmSync(dest, { recursive: true, force: true });
  const stats = { files: 0, bytes: 0 };
  copyTree(src, dest, stats);
  copyStats.set(name, stats);
  console.log(`prepare-package: ${name}/ (${stats.files} files, ${(stats.bytes / 1048576).toFixed(2)} MB) <- ${src}`);
}

function firstExisting(candidates) {
  for (const c of candidates) {
    if (c && fs.existsSync(c) && fs.statSync(c).isFile()) return c;
  }
  return null;
}

function runnableHere(platform, arch) {
  return process.platform === platform && process.arch === arch;
}

function checkLinuxArm64(file) {
  const bytes = fs.readFileSync(file);
  if (bytes.length < 4 || bytes[0] !== 0x7f || bytes[1] !== 0x45 || bytes[2] !== 0x4c || bytes[3] !== 0x46) {
    fail(`${file} is not an ELF executable`);
  }
  if (runnableHere('linux', 'arm64')) {
    const out = execFileSync(file, ['version'], { encoding: 'utf8' }).trim();
    if (out !== expected) fail(`${file} reports ${JSON.stringify(out)}; expected ${JSON.stringify(expected)}`);
  } else if (!bytes.includes(Buffer.from(expected))) {
    fail(`${file} does not contain ${JSON.stringify(expected)} (stale or wrong build)`);
  }
}

function checkWindowsX64(file) {
  const bytes = fs.readFileSync(file);
  if (bytes.length < 2 || bytes[0] !== 0x4d || bytes[1] !== 0x5a) {
    fail(`${file} is not a Windows PE executable (missing MZ header)`);
  }
  if (runnableHere('win32', 'x64')) {
    const out = execFileSync(file, ['version'], { encoding: 'utf8' }).trim();
    if (out !== expected) fail(`${file} reports ${JSON.stringify(out)}; expected ${JSON.stringify(expected)}`);
  } else if (!bytes.includes(Buffer.from(expected))) {
    fail(`${file} does not contain ${JSON.stringify(expected)} (stale or wrong build)`);
  }
}

const targets = [
  {
    name: 'linux-arm64',
    destRel: path.join('prebuilds', 'linux-arm64', 'hydrogen'),
    candidates: [
      process.env.HYDROGEN_NPM_LINUX_BIN,
      path.join(repoRoot, 'build', 'hydrogen'),
      path.join(prebuildsDir, 'linux-arm64', 'hydrogen'),
    ],
    check: checkLinuxArm64,
    mode: 0o755,
    hint: 'build it with "make -j4" in the repository root (or set HYDROGEN_NPM_LINUX_BIN)',
  },
  {
    name: 'win32-x64',
    destRel: path.join('prebuilds', 'win32-x64', 'hydrogen.exe'),
    candidates: [
      process.env.HYDROGEN_NPM_WIN_BIN,
      path.join(repoRoot, 'build', 'win', 'hydrogen.exe'),
      path.join(repoRoot, 'build', 'hydrogen.exe'),
      path.join(prebuildsDir, 'win32-x64', 'hydrogen.exe'),
    ],
    check: checkWindowsX64,
    mode: 0o644,
    hint: 'build it with "make -f Makefile.win -j4 CXX=x86_64-w64-mingw32-g++ WINDRES=x86_64-w64-mingw32-windres" (or build_windows.bat / set HYDROGEN_NPM_WIN_BIN)',
  },
];

for (const target of targets) {
  const src = firstExisting(target.candidates);
  if (!src) {
    fail(`${target.name} compiler not found. Tried:\n  ${target.candidates.filter(Boolean).join('\n  ')}\n  ${target.hint}`);
  }
  target.check(src);
  const dest = path.join(pkgDir, target.destRel);
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.copyFileSync(src, dest);
  fs.chmodSync(dest, target.mode);
  console.log(`prepare-package: ${target.destRel} (${(fs.statSync(dest).size / 1048576).toFixed(1)} MB) <- ${src}`);
}
console.log(`prepare-package: embedded ${expected} for linux-arm64 + win32-x64`);
console.log(`prepare-package: resources ${resourceDirs.map((n) => `${n}/=${copyStats.get(n).files}`).join(', ')}`);
