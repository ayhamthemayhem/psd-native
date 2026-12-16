// Renders run off the main thread: 20 at once all resolve, give the same bytes as one at a time,
// and a timer keeps firing on time while they run. npm test runs test/stress after the other tests,
// one file at a time: other test processes busy on the same CPUs would show up as timer gaps.
import assert from 'node:assert/strict'
import { rmSync } from 'node:fs'
import { after, before, test } from 'node:test'

import { inspect, render } from '../../dist/index.js'
import type { RenderRequest, RenderResult } from '../../dist/index.js'
import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

const TICK_MS = 10
/** A blocked event loop would stall the timer for a whole render (about 100 ms for the poster). */
const MAX_TIMER_GAP_MS = 50

test('20 parallel renders resolve, match sequential renders, and never block the event loop', async (t) => {
  // A mix: the flat poster, warped smart objects, two slots with contain and a background.
  const requests: RenderRequest[] = [
    { templatePath: f.poster, slots: { default: { artworkPath: f.artPoster } } },
    { templatePath: f.design, slots: { default: { artworkPath: f.uvGrid }, 'front-warped-artwork': { artworkPath: f.artWide } } },
    { templatePath: f.designAll, slots: { 'quilt-perspective-artwork': { artworkPath: f.artWideWebp } } },
    { templatePath: f.twoSlots, slots: { left: { artworkPath: f.artJpeg, fit: 'contain', background: [0, 255, 0, 255] } } },
  ]
  const expected: RenderResult[] = []
  for (const r of requests) expected.push(await render(r))

  const ticks: number[] = []
  const timer = setInterval(() => ticks.push(performance.now()), TICK_MS)
  const started = performance.now()
  const results = await Promise.all([
    ...Array.from({ length: 20 }, (_, i) => render(requests[i % requests.length])),
    inspect(f.design), // other work keeps going too
  ])
  const elapsed = performance.now() - started
  clearInterval(timer)

  for (let i = 0; i < 20; i++) {
    const r = results[i] as RenderResult
    assert.ok(r.data.equals(expected[i % requests.length].data), `render ${i} differs from the sequential one`)
  }
  let maxGap = 0
  for (let i = 1; i < ticks.length; i++) maxGap = Math.max(maxGap, ticks[i] - ticks[i - 1])
  t.diagnostic(`20 renders in ${elapsed.toFixed(0)} ms; ${ticks.length} ticks, longest gap ${maxGap.toFixed(1)} ms`)
  assert.ok(ticks.length >= (elapsed / TICK_MS) * 0.5, `${ticks.length} ticks in ${elapsed.toFixed(0)} ms`)
  assert.ok(maxGap < MAX_TIMER_GAP_MS, `the timer stalled for ${maxGap.toFixed(1)} ms`)
})
