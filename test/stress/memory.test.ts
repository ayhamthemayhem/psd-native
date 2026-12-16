// 200 sequential renders keep the process within 150 MB of where it started: the pixel buffers
// are freed when JS drops them, and nothing native accumulates. No forced GC: V8 is told about
// each buffer's size (AdjustExternalMemory) and has to keep up on its own.
import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { rmSync } from 'node:fs'
import { after, before, test } from 'node:test'
import { setFlagsFromString } from 'node:v8'
import { runInNewContext } from 'node:vm'

import { render } from '../../dist/index.js'
import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const RENDERS = 200
const MAX_GROWTH_MB = 150
/** Set by tools/sanitize.sh: ASan holds freed memory in quarantine, so RSS says nothing about leaks. */
const SANITIZED = process.env.PSD_NATIVE_SANITIZED === '1'

const mb = (bytes: number) => bytes / (1024 * 1024)

/** `vmmap -summary`'s malloc zone table for this process: virtual, resident, dirty, allocated, free. */
function mallocZones(): string {
  try {
    const lines = execFileSync('vmmap', ['-summary', String(process.pid)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }).split('\n')
    const header = lines.findIndex((l) => l.startsWith('MALLOC ZONE'))
    if (header < 0) return 'vmmap: no malloc zone table'
    const end = lines.findIndex((l, i) => i > header && l.trim() === '') // the table ends at a blank line
    return lines.slice(header - 1, end < 0 ? undefined : end).join('\n')
  } catch (error) {
    return `vmmap failed: ${String((error as { stderr?: string }).stderr ?? error).slice(0, 300)}`
  }
}

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

test(`${RENDERS} sequential renders of the poster stay within ${MAX_GROWTH_MB} MB of the starting RSS`, async (t) => {
  const start = mb(process.memoryUsage().rss)
  let peak = start
  for (let i = 0; i < RENDERS; i++) {
    const r = await render({ templatePath: f.poster, slots: { default: { artworkPath: f.artPoster } } })
    assert.equal(r.data.length, 1200 * 1600 * 4) // 7.3 MB each, 1.5 GB over the run
    peak = Math.max(peak, mb(process.memoryUsage().rss))
  }
  const growth = peak - start
  t.diagnostic(`RSS ${start.toFixed(0)} MB at the start, peak ${peak.toFixed(0)} MB (+${growth.toFixed(0)} MB)`)
  // Where the memory is, should the limit be missed: what JS still holds, RSS after a full GC, and
  // on macOS how much the malloc zones hold allocated versus free.
  setFlagsFromString('--expose-gc')
  ;(runInNewContext('gc') as () => void)()
  await new Promise((resolve) => setImmediate(resolve)) // buffer finalizers run after the GC
  const settled = process.memoryUsage()
  t.diagnostic(`after a full GC: RSS ${mb(settled.rss).toFixed(0)} MB, external ${mb(settled.external).toFixed(0)} MB`)
  if (growth > MAX_GROWTH_MB && process.platform === 'darwin') t.diagnostic(mallocZones())
  if (SANITIZED) return t.diagnostic('RSS limit not checked: sanitizer build')
  assert.ok(growth <= MAX_GROWTH_MB, `RSS grew ${growth.toFixed(0)} MB (from ${start.toFixed(0)} MB)`)
})
