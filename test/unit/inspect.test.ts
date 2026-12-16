import assert from 'node:assert/strict'
import { rmSync } from 'node:fs'
import { after, before, describe, test } from 'node:test'

import { inspect, PsdError } from '../../dist/index.js'
import type { InspectResult, PsdErrorCode } from '../../dist/index.js'
import { corpus, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

const byName = (r: InspectResult) => [...r.slots].sort((a, b) => a.name.localeCompare(b.name))
const codes = (r: InspectResult) => r.warnings.map((w) => `${w.code} ${w.layerPath}`).sort()

/** Rejects with a PsdError carrying `code` (and `layerPath` when given). */
async function rejectsWith(promise: Promise<unknown>, code: PsdErrorCode, layerPath?: string): Promise<PsdError> {
  let caught: unknown
  await assert.rejects(promise, (e) => ((caught = e), true))
  assert.ok(caught instanceof PsdError, `expected a PsdError, got ${String(caught)}`)
  assert.ok(caught instanceof Error)
  assert.equal(caught.name, 'PsdError')
  assert.equal(caught.code, code, caught.message)
  assert.ok(caught.message.length > 0)
  if (layerPath !== undefined) assert.equal(caught.layerPath, layerPath)
  return caught
}

describe('inspect() results', () => {
  test('slots: "@design" is "default", "@design:<name>" is <name>, at any depth', async () => {
    const r = await inspect(f.design)
    assert.equal(r.width, 512)
    assert.equal(r.height, 512)
    assert.equal(r.bitDepth, 8)
    assert.equal(r.colorMode, 'rgb')
    assert.deepEqual(byName(r), [
      { name: 'back-of-shirt', layerPath: '@design:back-of-shirt', width: 512, height: 512 },
      { name: 'default', layerPath: '@design', width: 512, height: 512 },
      { name: 'front-warped-artwork', layerPath: 'simple_warp/@design:front-warped-artwork', width: 512, height: 512 },
    ])
    assert.deepEqual(r.warnings, [])
  })

  test('a path with spaces and non-ASCII characters', async () => {
    const r = await inspect(f.designUnicodePath)
    assert.equal(r.slots.length, 3)
  })

  test('a template without @design layers has no slots (not an error)', async () => {
    const r = await inspect(corpus('SmartObjects/smart_objects_transformed.psd'))
    assert.deepEqual(r.slots, [])
  })

  test('a flattened document (no layers) has no slots', async () => {
    const r = await inspect(f.flat)
    assert.equal(r.width, 32)
    assert.deepEqual(r.slots, [])
  })

  test('16-bit, 32-bit and PSB documents', async () => {
    assert.equal((await inspect(corpus('Groups/Groups_16bit.psd'))).bitDepth, 16)
    assert.equal((await inspect(corpus('Groups/Groups_32bit.psb'))).bitDepth, 32)
    const psb = await inspect(corpus('Groups/Groups_8bit.psb'))
    assert.equal(psb.bitDepth, 8)
    assert.equal(psb.width, 64)
  })

  test('result shape is exactly the public type', async () => {
    const r = await inspect(f.text)
    assert.deepEqual(Object.keys(r).sort(), ['bitDepth', 'colorMode', 'height', 'slots', 'warnings', 'width'])
    for (const w of r.warnings) assert.deepEqual(Object.keys(w).sort(), ['code', 'layerPath', 'message'])
  })
})

describe('inspect() warnings', () => {
  test('layer_effects_ignored', async () => {
    const r = await inspect(f.effects)
    assert.deepEqual(codes(r), ['layer_effects_ignored BG', 'layer_effects_ignored C'])
  })

  test('text_layer_rasterized', async () => {
    const r = await inspect(f.text)
    assert.deepEqual(codes(r), ['text_layer_rasterized MultilineUTF8', 'text_layer_rasterized SimpleASCII'])
  })

  test('adjustment_layer_skipped and blend_mode_unsupported', async () => {
    const r = await inspect(f.adjustDissolve)
    assert.deepEqual(codes(r), ['adjustment_layer_skipped Brightness', 'blend_mode_unsupported Speckle'])
    for (const w of r.warnings) assert.ok(w.message.length > 20, 'messages are plain-language sentences')
  })
})

describe('inspect() errors', () => {
  test('file_not_found', async () => {
    await rejectsWith(inspect(f.missing), 'file_not_found')
    await rejectsWith(inspect(f.dir), 'file_not_found') // a folder isn't a file
  })

  test('not_a_psd: a JPEG named .psd', async () => {
    await rejectsWith(inspect(f.jpegNamedPsd), 'not_a_psd')
  })

  test('unsupported_color_mode: CMYK, grayscale, indexed', async () => {
    for (const file of ['CMYK/CMYK_8.psd', 'Grayscale/Grayscale_16.psd', 'Indexed/Indexed_8bit.psd']) {
      await rejectsWith(inspect(corpus(file)), 'unsupported_color_mode')
    }
  })

  test('too_large: maxEdge and maxBytes', async () => {
    await rejectsWith(inspect(f.design, { maxEdge: 511 }), 'too_large')
    await rejectsWith(inspect(f.design, { maxBytes: 1000 }), 'too_large')
    const r = await inspect(f.design, { maxEdge: 512, maxBytes: 100 * 1024 * 1024 })
    assert.equal(r.width, 512)
  })

  test('smart_object_linked, with the layer path', async () => {
    const e = await rejectsWith(inspect(f.linked), 'smart_object_linked', '@design')
    assert.match(e.message, /external file/)
  })

  test('internal: a truncated file fails instead of hanging', async () => {
    const e = await rejectsWith(inspect(f.truncated), 'internal')
    assert.match(e.message, /truncated or damaged/)
    assert.ok(e.cause instanceof Error, 'the native error is kept as the cause')
  })
})

describe('inspect() input validation', () => {
  const bad: Array<[string, () => Promise<unknown>]> = [
    ['no path', () => (inspect as (...a: unknown[]) => Promise<unknown>)()],
    ['a number', () => inspect(42 as unknown as string)],
    ['an empty string', () => inspect('')],
    ['a NUL character', () => inspect('a\0b.psd')],
    ['opts not an object', () => inspect('a.psd', 'big' as never)],
    ['opts null', () => inspect('a.psd', null as never)],
    ['maxBytes negative', () => inspect('a.psd', { maxBytes: -1 })],
    ['maxBytes fractional', () => inspect('a.psd', { maxBytes: 1.5 })],
    ['maxEdge zero', () => inspect('a.psd', { maxEdge: 0 })],
    ['maxEdge a string', () => inspect('a.psd', { maxEdge: '100' as never })],
    ['maxEdge NaN', () => inspect('a.psd', { maxEdge: Number.NaN })],
  ]
  for (const [what, call] of bad) {
    test(`TypeError: ${what}`, async () => {
      await assert.rejects(call(), TypeError)
    })
  }
})

describe('inspect() concurrency', () => {
  test('16 parallel calls resolve with the same result', async () => {
    const results = await Promise.all(Array.from({ length: 16 }, (_, i) => inspect(i % 2 ? f.design : f.adjustDissolve)))
    for (let i = 2; i < results.length; i++) assert.deepEqual(results[i], results[i % 2])
  })

  test('a failing call among good ones rejects alone', async () => {
    const settled = await Promise.allSettled([inspect(f.design), inspect(f.missing), inspect(f.design)])
    assert.deepEqual(settled.map((s) => s.status), ['fulfilled', 'rejected', 'fulfilled'])
  })
})
