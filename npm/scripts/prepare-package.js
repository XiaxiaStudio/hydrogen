#!/usr/bin/env node
'use strict';

// npm prepack hook: copy the locally built compiler into prebuilds/ so the
// publish tarball is self-contained. Validates that the binary version matches
// package.json (prevents shipping a stale binary under a new version).
// Not included in the published tarball (npm runs it before packing).

const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const pkgDir = path.join(__dirname, '..');
const repoRoot = path.resolve(pkgDir, '..');
const pkg = JSON.parse(fs.readFileSync(path.join(pkgDir, 'package.json'), 'utf8'));

if (process.platform !== 'linux' || process.arch !== 'arm64') {
  console.error(`prepare-package: this release bundles the linux-arm64 compiler (host: ${process.platform}-${process.arch}).`);
  process.exit(1);
}

const src = path.join(repoRoot, 'build', 'hydrogen');
if (!fs.existsSync(src)) {
  console.error(`prepare-package: ${src} not found; run "make" in the repository root first.`);
  process.exit(1);
}

const versionOut = execFileSync(src, ['version'], { encoding: 'utf8' }).trim();
const m = /^Hydrogen \(H\) (\d+\.\d+\.\d+)$/.exec(versionOut);
if (!m) {
  console.error(`prepare-package: unexpected compiler version output: ${JSON.stringify(versionOut)}`);
  process.exit(1);
}
if (m[1] !== pkg.version) {
  console.error(`prepare-package: compiler is ${m[1]} but package.json is ${pkg.version}; bump the package version or rebuild.`);
  process.exit(1);
}

const destDir = path.join(pkgDir, 'prebuilds', 'linux-arm64');
fs.mkdirSync(destDir, { recursive: true });
const dest = path.join(destDir, 'hydrogen');
fs.copyFileSync(src, dest);
fs.chmodSync(dest, 0o755);
console.log(`prepare-package: prebuilds/linux-arm64/hydrogen (${(fs.statSync(dest).size / 1048576).toFixed(1)} MB) <- ${versionOut}`);
