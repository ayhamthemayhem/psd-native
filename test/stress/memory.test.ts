// 200 sequential renders keep the process within 150 MB of where it started: the pixel buffers
// are freed when JS drops them, and nothing native accumulates. No forced GC: V8 is told about
// each buffer's size (AdjustExternalMemory) and has to keep up on its own.
//
// `npm test` runs this with MALLOC_ARENA_MAX=2 (glibc reads it at startup; macOS ignores it). With
// glibc's default, freed memory kept in per-thread arenas grew RSS by 93-153 MB on GitHub's 4-core
// runners with nothing leaked, which hides real leaks and fails at random. Set it when running this
// file by hand on Linux too. See docs/photoshopapi-notes.md.
//
// "Memory" is RSS on Linux and the physical footprint on macOS. macOS counts pages the allocator
// has freed and marked reusable as resident until it needs them, so RSS there keeps growing with
// nothing leaked: on GitHub's macos-15 runner the malloc zone held 427 MB resident, 28 MB of it
// dirty and 38 MB allocated. The footprint (what Activity Monitor shows) leaves those pages out.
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
const MACOS = process.platform === 'darwin'
/** macOS: sample the footprint every this many renders (vmmap takes ~1 s). */
const MACOS_SAMPLE_EVERY = 20

const vmmapSummary = () =>
  execFileSync('vmmap', ['-summary', String(process.pid)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] })

/** Memory in use, MB: RSS on Linux, the physical footprint on macOS (see the top of this file). */
function memoryInUse(): number {
  if (!MACOS) return mb(process.memoryUsage().rss)
  const m = /^Physical footprint:\s+([\d.]+)([KMG])/m.exec(vmmapSummary())
  if (!m) throw new Error('vmmap printed no physical footprint')
  return Number(m[1]) * { K: 1 / 1024, M: 1, G: 1024 }[m[2] as 'K' | 'M' | 'G']
}

/** `vmmap -summary`'s malloc zone table for this process: virtual, resident, dirty, allocated, free. */
function mallocZones(): string {
  try {
    const lines = vmmapSummary().split('\n')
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

test(`${RENDERS} sequential renders of the poster stay within ${MAX_GROWTH_MB} MB of the starting memory`, async (t) => {
  const what = MACOS ? 'physical footprint' : 'RSS'
  const start = memoryInUse()
  const rssStart = mb(process.memoryUsage().rss)
  let peak = start
  let rssPeak = rssStart
  for (let i = 1; i <= RENDERS; i++) {
    const r = await render({ templatePath: f.poster, slots: { default: { artworkPath: f.artPoster } } })
    assert.equal(r.data.length, 1200 * 1600 * 4) // 7.3 MB each, 1.5 GB over the run
    rssPeak = Math.max(rssPeak, mb(process.memoryUsage().rss))
    if (!MACOS || i % MACOS_SAMPLE_EVERY === 0) peak = Math.max(peak, memoryInUse())
  }
  const growth = peak - start
  t.diagnostic(`${what} ${start.toFixed(0)} MB at the start, peak ${peak.toFixed(0)} MB (+${growth.toFixed(0)} MB)`)
  if (!MACOS) t.diagnostic(`MALLOC_ARENA_MAX=${process.env.MALLOC_ARENA_MAX ?? '(not set)'}`)
  if (MACOS) t.diagnostic(`RSS ${rssStart.toFixed(0)} MB at the start, peak ${rssPeak.toFixed(0)} MB (+${(rssPeak - rssStart).toFixed(0)} MB)`)
  // Where the memory is, should the limit be missed: what JS still holds, RSS after a full GC, and
  // on macOS how much the malloc zones hold allocated versus free.
  setFlagsFromString('--expose-gc')
  ;(runInNewContext('gc') as () => void)()
  await new Promise((resolve) => setImmediate(resolve)) // buffer finalizers run after the GC
  const settled = process.memoryUsage()
  t.diagnostic(`after a full GC: RSS ${mb(settled.rss).toFixed(0)} MB, external ${mb(settled.external).toFixed(0)} MB`)
  if (growth > MAX_GROWTH_MB && MACOS) t.diagnostic(mallocZones())
  if (SANITIZED) return t.diagnostic('limit not checked: sanitizer build')
  assert.ok(growth <= MAX_GROWTH_MB, `${what} grew ${growth.toFixed(0)} MB (from ${start.toFixed(0)} MB)`)
})
