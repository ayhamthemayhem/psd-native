// Golden tests on the spec fixtures: render each case in test/fixtures/fixtures.json and compare
// it with Photoshop's export (pixelmatch threshold 0.1; pass at <= 0.5% of pixels, 1.5% for warp
// cases). On failure, writes <case>.actual.png and <case>.diff.png to test/output/golden/.
//
// Cases whose files aren't in test/fixtures/ yet are reported as skipped, not failed.
//
//   node test/golden/fixtures.mjs [--cli path] [--only name] [--fixtures dir]
//
// Renders with psd_cli for now (the C++ core). Step 5 adds the addon as a second renderer.
import { execFile } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';
import { compareImages, readPng, writePng, MAX_MISMATCH_PERCENT } from './compare.mjs';

const WARP_MAX_MISMATCH_PERCENT = 1.5;

const run = promisify(execFile);
const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '../..');
const outDir = path.join(root, 'test/output/golden');

const args = process.argv.slice(2);
const opt = (name) => {
  const i = args.indexOf(name);
  return i < 0 ? undefined : args[i + 1];
};
const cli =
  opt('--cli') ??
  process.env.PSD_CLI ??
  ['build/Release/psd_cli', 'build/psd_cli', 'build-spike/psd_cli'].map((p) => path.join(root, p)).find((p) => fs.existsSync(p));
if (!cli) throw new Error('psd_cli not found: build it or pass --cli');
const only = opt('--only');
const fixtures = path.resolve(opt('--fixtures') ?? path.join(root, 'test/fixtures'));

const manifest = JSON.parse(fs.readFileSync(path.join(fixtures, 'fixtures.json'), 'utf8'));
const cases = manifest.cases.filter((c) => !only || c.name === only);
const fixture = (f) => path.join(fixtures, f);

// Renders one case with psd_cli. Returns { png, warnings } or { error: code }.
async function render(c, outPng) {
  const argv = ['render', fixture(c.template), '-', outPng];
  for (const [slot, s] of Object.entries(c.slots ?? {})) {
    argv.push('--slot-art', `${slot}=${fixture(s.artwork)}@${s.fit ?? 'cover'}`);
  }
  for (const layer of c.hideLayers ?? []) argv.push('--hide', layer);
  try {
    const { stdout } = await run(cli, argv, { maxBuffer: 1 << 24 });
    const warnings = stdout.split('\n').filter((l) => l.startsWith('warning:')).map((l) => l.split(/\s+/)[1]);
    return { png: outPng, warnings: [...new Set(warnings)] };
  } catch (e) {
    const m = /error: (\w+):/.exec(String(e.stderr));
    return { error: m ? m[1] : `crash: ${String(e.stderr || e.message).trim().split('\n').pop()}` };
  }
}

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'psd-golden-'));
const results = [];
for (const c of cases) {
  const needed = [c.template, c.expected, ...Object.values(c.slots ?? {}).map((s) => s.artwork)].filter(Boolean);
  const missing = needed.filter((f) => !fs.existsSync(fixture(f)));
  if (missing.length) {
    results.push({ case: c.name, status: 'skipped', note: `missing ${missing.join(', ')}` });
    continue;
  }
  const outPng = path.join(tmp, `${c.name}.png`);
  const r = await render(c, outPng);

  if (c.expectError) {
    const ok = r.error === c.expectError;
    results.push({ case: c.name, status: ok ? 'pass' : 'FAIL', note: `expected error ${c.expectError}, got ${r.error ?? 'success'}` });
    continue;
  }
  if (r.error) {
    results.push({ case: c.name, status: 'FAIL', note: `error ${r.error}` });
    continue;
  }
  const missingWarnings = (c.expectWarnings ?? []).filter((w) => !r.warnings.includes(w));
  const limit = c.warp ? WARP_MAX_MISMATCH_PERCENT : MAX_MISMATCH_PERCENT;
  const actual = readPng(outPng);
  const cmp = compareImages(actual, readPng(fixture(c.expected)));
  const ok = !cmp.sizeMismatch && cmp.mismatchPercent <= limit && missingWarnings.length === 0;
  const row = {
    case: c.name,
    status: ok ? 'pass' : 'FAIL',
    mismatch: cmp.sizeMismatch ? 'size' : `${cmp.mismatchPercent.toFixed(3)}% (max ${limit}%)`,
    warnings: r.warnings.join(','),
    note: missingWarnings.length ? `missing warnings: ${missingWarnings.join(',')}` : '',
  };
  if (!ok) {
    fs.mkdirSync(outDir, { recursive: true });
    fs.copyFileSync(outPng, path.join(outDir, `${c.name}.actual.png`));
    if (cmp.diff) writePng(path.join(outDir, `${c.name}.diff.png`), cmp.diff);
  }
  results.push(row);
}
fs.rmSync(tmp, { recursive: true, force: true });

console.table(results);
const count = (s) => results.filter((r) => r.status === s).length;
console.log(`pass ${count('pass')}, fail ${count('FAIL')}, skipped ${count('skipped')} (fixtures not provided yet)`);
process.exitCode = count('FAIL') ? 1 : 0;
