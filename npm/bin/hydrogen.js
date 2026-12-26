#!/usr/bin/env node
'use strict';

// npm launcher for the Hydrogen (H) compiler.
// Resolves the bundled platform binary and forwards argv/stdin/stdout/stderr
// and the exit status unchanged. Set HYDROGEN_BIN to override the binary
// (useful for local testing without the bundled prebuild).

const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');

const exe = process.platform === 'win32' ? 'hydrogen.exe' : 'hydrogen';
const bundled = path.join(
  __dirname, '..', 'prebuilds', `${process.platform}-${process.arch}`, exe,
);
const bin = process.env.HYDROGEN_BIN || bundled;

if (!fs.existsSync(bin)) {
  console.error(`hydrogen: no compiler binary for ${process.platform}-${process.arch} (looked for ${bundled}).`);
  console.error('This npm package bundles the linux-arm64 (aarch64) and win32-x64 (x86-64) compilers.');
  console.error('Other hosts: build from source — https://github.com/XiaxiaStudio/hydrogen#6-构建与测试');
  process.exit(127);
}

const r = spawnSync(bin, process.argv.slice(2), { stdio: 'inherit' });
if (r.error) {
  console.error(`hydrogen: failed to execute ${bin}: ${r.error.message}`);
  process.exit(127);
}
if (r.signal) {
  process.kill(process.pid, r.signal);
} else {
  process.exit(r.status === null ? 1 : r.status);
}
