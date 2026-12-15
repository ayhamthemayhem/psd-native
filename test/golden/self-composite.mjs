#!/usr/bin/env node
// Render PSDs with psd_cli (no artwork) and compare against the composite Photoshop stored in each
// file. This checks the compositor on real Photoshop documents without needing expected PNGs.
//
//   node test/golden/self-composite.mjs [--cli path] [--out dir] [--json file] [--self-replace] <file-or-dir>...
//
// --self-replace re-renders every smart object from its own embedded content through our warp
// renderer (the replace() path) instead of using Photoshop's stored layer pixels.
//
// Exit code 1 when a file that was expected to pass doesn't (see --expect-pass).
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { readPng, writePng, readStoredComposite, compareImages, isPlaceholder, MAX_MISMATCH_PERCENT } from './compare.mjs';

const run = promisify(execFile);
const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '../..');

const args = process.argv.slice(2);
const opt = (name, def) => {
  const i = args.indexOf(name);
  if (i < 0) return def;
  const v = args[i + 1];
  args.splice(i, 2);
  return v;
};
const cli =
  opt('--cli') ??
  process.env.PSD_CLI ??
  ['build/Release/psd_cli', 'build/psd_cli', 'build-spike/psd_cli'].map((p) => path.join(root, p)).find((p) => fs.existsSync(p));
const outDir = opt('--out', path.join(root, 'test/output/self-composite'));
const jsonOut = opt('--json');
const selfReplace = args.includes('--self-replace');
if (selfReplace) args.splice(args.indexOf('--self-replace'), 1);
if (!cli) throw new Error('psd_cli not found: build it or pass --cli');

const files = [];
const collect = (p) => {
  const st = fs.statSync(p);
  if (st.isDirectory()) for (const e of fs.readdirSync(p).sort()) collect(path.join(p, e));
  else if (/\.ps[db]$/i.test(p)) files.push(p);
};
for (const a of args) collect(a);

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'psd-self-'));
async function one(file) {
  const name = path.relative(process.cwd(), file);
  const slug = name.replace(/^(\.\.\/)+/, '').replace(/[^\w.-]+/g, '_');
  const row = { file: name };
  let ref;
  try {
    ref = readStoredComposite(file);
  } catch (e) {
    return { ...row, status: 'ref-unreadable', note: String(e.message).slice(0, 80) };
  }
  if (!ref) return { ...row, status: 'no-composite' };
  row.size = `${ref.width}x${ref.height}`;
  row.bits = ref.bits;
  const outPng = path.join(tmp, slug + '.png');
  let stdout = '';
  try {
    ({ stdout } = await run(cli, ['render', file, '-', outPng, ...(selfReplace ? ['--self-replace'] : [])], { maxBuffer: 1 << 24 }));
  } catch (e) {
    return { ...row, status: 'render-error', note: String(e.stderr || e.message).trim().split('\n').pop().slice(0, 100) };
  }
  const warnings = stdout.split('\n').filter((l) => l.startsWith('warning:')).map((l) => l.split(/\s+/)[1]);
  row.warnings = [...new Set(warnings)].join(',');
  const ours = readPng(outPng);
  const cmp = compareImages(ours, ref);
  row.mismatch = cmp.sizeMismatch ? 'size' : +cmp.mismatchPercent.toFixed(3);
  row.status = cmp.sizeMismatch ? 'size-mismatch' : cmp.mismatchPercent <= MAX_MISMATCH_PERCENT ? 'pass' : 'FAIL';
  if (row.status === 'FAIL' && isPlaceholder(ref)) row.status = 'no-composite';  // saved without Maximize compatibility
  if (row.status !== 'pass') {
    writePng(path.join(outDir, slug + '.ours.png'), ours);
    writePng(path.join(outDir, slug + '.ref.png'), ref);
    if (cmp.diff) writePng(path.join(outDir, slug + '.diff.png'), cmp.diff);
  }
  return row;
}

const results = new Array(files.length);
let next = 0;
const workers = Array.from({ length: Math.min(8, os.availableParallelism()) }, async () => {
  while (next < files.length) {
    const i = next++;
    results[i] = await one(files[i]);
  }
});
await Promise.all(workers);
fs.rmSync(tmp, { recursive: true, force: true });

console.table(results.map(({ file, size, bits, mismatch, status, warnings, note }) => ({ file, size, bits, mismatch, status, warnings: warnings || '', note: note || '' })));
const tally = results.reduce((t, r) => ((t[r.status] = (t[r.status] || 0) + 1), t), {});
console.log(tally);
if (jsonOut) fs.writeFileSync(jsonOut, JSON.stringify(results, null, 2));
process.exitCode = tally.FAIL || tally['render-error'] || tally['size-mismatch'] ? 1 : 0;
