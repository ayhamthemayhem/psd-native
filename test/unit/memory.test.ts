// 200 sequential renders keep the process within 150 MB of where it started: the pixel buffers
// are freed when JS drops them, and nothing native accumulates. No forced GC: V8 is told about
// each buffer's size (AdjustExternalMemory) and has to keep up on its own.
import assert from 'node:assert/strict'
import { rmSync } from 'node:fs'
import { after, before, test } from 'node:test'

import { render } from '../../dist/index.js'
import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const RENDERS = 200
const MAX_GROWTH_MB = 150
/** Set by tools/sanitize.sh: ASan holds freed memory in quarantine, so RSS says nothing about leaks. */
const SANITIZED = process.env.PSD_NATIVE_SANITIZED === '1'

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

test(`${RENDERS} sequential renders of the poster stay within ${MAX_GROWTH_MB} MB of the starting RSS`, async (t) => {
  const mb = () => process.memoryUsage().rss / (1024 * 1024)
  const start = mb()
  let peak = start
  for (let i = 0; i < RENDERS; i++) {
    const r = await render({ templatePath: f.poster, slots: { default: { artworkPath: f.artPoster } } })
    assert.equal(r.data.length, 1200 * 1600 * 4) // 7.3 MB each, 1.5 GB over the run
    peak = Math.max(peak, mb())
  }
  const growth = peak - start
  t.diagnostic(`RSS ${start.toFixed(0)} MB at the start, peak ${peak.toFixed(0)} MB (+${growth.toFixed(0)} MB)`)
  if (SANITIZED) return t.diagnostic('RSS limit not checked: sanitizer build')
  assert.ok(growth <= MAX_GROWTH_MB, `RSS grew ${growth.toFixed(0)} MB (from ${start.toFixed(0)} MB)`)
})
