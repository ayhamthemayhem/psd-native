import assert from 'node:assert/strict'
import { rmSync, statSync } from 'node:fs'
import { after, before, describe, test } from 'node:test'

import { PsdError, render } from '../../dist/index.js'
import type { PsdErrorCode, RenderRequest, RenderResult } from '../../dist/index.js'
import { corpus, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

/** Rejects with a PsdError carrying `code` (and `layerPath` when given). */
async function rejectsWith(promise: Promise<unknown>, code: PsdErrorCode, layerPath?: string): Promise<PsdError> {
  let caught: unknown
  await assert.rejects(promise, (e) => ((caught = e), true))
  assert.ok(caught instanceof PsdError, `expected a PsdError, got ${String(caught)}`)
  assert.equal(caught.code, code, caught.message)
  assert.ok(caught.message.length > 0)
  if (layerPath !== undefined) assert.equal(caught.layerPath, layerPath)
  return caught
}

type Rgba = [number, number, number, number]
const WHITE: Rgba = [255, 255, 255, 255]
const GREY: Rgba = [128, 128, 128, 255]
const RED: Rgba = [255, 0, 0, 255]
const BLUE: Rgba = [0, 0, 255, 255]
const GREEN: Rgba = [0, 255, 0, 255]

const pixel = (r: RenderResult, x: number, y: number): Rgba => {
  const i = (y * r.width + x) * 4
  return [r.data[i], r.data[i + 1], r.data[i + 2], r.data[i + 3]]
}

/** twoSlots with the left slot (80x80 at 10,10) filled. */
const left = (slot: RenderRequest['slots'][string], extra: Partial<RenderRequest> = {}) =>
  render({ templatePath: f.twoSlots, slots: { left: slot }, ...extra })

// Points in the left slot (document coordinates). artWide is 160x80, blue where x < 40.
const IN_STRIPE = [15, 50] as const // the slot's left quarter, middle row
const SLOT_TOP = [50, 15] as const // above a 2:1 image placed with contain
const SLOT_MIDDLE = [70, 50] as const
const RIGHT_SLOT = [150, 50] as const
const OUTSIDE = [5, 50] as const

describe('render() results', () => {
  test('result shape: RGBA bytes, the template size, warnings and timings', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {} })
    assert.deepEqual(Object.keys(r).sort(), ['channels', 'data', 'height', 'timings', 'warnings', 'width'])
    assert.equal(r.width, 200)
    assert.equal(r.height, 100)
    assert.equal(r.channels, 4)
    assert.ok(Buffer.isBuffer(r.data))
    assert.equal(r.data.length, 200 * 100 * 4)
    assert.deepEqual(r.warnings, [])
    assert.deepEqual(Object.keys(r.timings).sort(), ['compositeMs', 'loadMs', 'replaceMs'])
    for (const ms of Object.values(r.timings)) assert.ok(Number.isFinite(ms) && ms >= 0)
  })

  test('data is its own buffer, not a slice of a pool', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {} })
    assert.equal(r.data.byteOffset, 0)
    assert.equal(r.data.buffer.byteLength, r.data.length)
  })

  test('slots the request leaves out keep their contents', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {} })
    assert.deepEqual(pixel(r, ...OUTSIDE), WHITE)
    assert.deepEqual(pixel(r, ...SLOT_MIDDLE), GREY)
    assert.deepEqual(pixel(r, ...RIGHT_SLOT), GREY)
  })

  test('fit cover (the default) fills the slot and crops the long side', async () => {
    for (const r of [await left({ artworkPath: f.artWide, fit: 'cover' }), await left({ artworkPath: f.artWide })]) {
      assert.deepEqual(pixel(r, ...IN_STRIPE), RED, 'the blue stripe is cropped away')
      assert.deepEqual(pixel(r, ...SLOT_TOP), RED)
      assert.deepEqual(pixel(r, ...SLOT_MIDDLE), RED)
      assert.deepEqual(pixel(r, ...RIGHT_SLOT), GREY, 'the other slot is untouched')
      assert.deepEqual(pixel(r, ...OUTSIDE), WHITE)
    }
  })

  test('fit stretch fills the slot with the whole image', async () => {
    const r = await left({ artworkPath: f.artWide, fit: 'stretch' })
    assert.deepEqual(pixel(r, ...IN_STRIPE), BLUE)
    assert.deepEqual(pixel(r, ...SLOT_TOP), RED)
    assert.deepEqual(pixel(r, ...SLOT_MIDDLE), RED)
  })

  test('fit contain shows the whole image; the rest of the slot is transparent by default', async () => {
    const r = await left({ artworkPath: f.artWide, fit: 'contain' })
    assert.deepEqual(pixel(r, ...IN_STRIPE), BLUE)
    assert.deepEqual(pixel(r, ...SLOT_TOP), WHITE, 'the background layer shows through')
    assert.deepEqual(pixel(r, ...SLOT_MIDDLE), RED)
  })

  test('background fills the slot behind the artwork', async () => {
    const r = await left({ artworkPath: f.artWide, fit: 'contain', background: [0, 255, 0, 255] })
    assert.deepEqual(pixel(r, ...SLOT_TOP), GREEN)
    assert.deepEqual(pixel(r, ...SLOT_MIDDLE), RED)
    assert.deepEqual(pixel(r, ...OUTSIDE), WHITE, 'only inside the slot')
  })

  test('two slots at once, one inside a group', async () => {
    const r = await render({
      templatePath: f.twoSlots,
      slots: { left: { artworkPath: f.artWide, fit: 'stretch' }, right: { artworkPath: f.artJpeg } },
    })
    assert.deepEqual(pixel(r, ...IN_STRIPE), BLUE)
    const right = pixel(r, ...RIGHT_SLOT)
    assert.ok(right[0] >= 250 && right[1] <= 5 && right[2] <= 5 && right[3] === 255, `JPEG red, got ${right}`)
  })

  test('PNG, JPEG and WebP artwork', async () => {
    const png = await left({ artworkPath: f.artWide, fit: 'stretch' })
    const webp = await left({ artworkPath: f.artWideWebp, fit: 'stretch' })
    assert.ok(png.data.equals(webp.data), 'lossless WebP renders exactly like the PNG')
    const jpeg = await left({ artworkPath: f.artJpeg })
    assert.ok(pixel(jpeg, ...SLOT_MIDDLE)[0] >= 250)
  })

  test('output is straight (not premultiplied) alpha', async () => {
    const r = await left({ artworkPath: f.artHalfAlpha }, { hideLayers: ['Background'] })
    const [red, green, blue, alpha] = pixel(r, ...SLOT_MIDDLE)
    assert.ok(Math.abs(alpha - 128) <= 1, `alpha ${alpha}`)
    assert.deepEqual([red, green, blue], [255, 0, 0])
    assert.deepEqual(pixel(r, ...OUTSIDE), [0, 0, 0, 0])
  })

  test('layers named @hide... and hidden layers are never drawn', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {} })
    assert.deepEqual(pixel(r, 5, 95), WHITE, '"@hide guides" is black at rows 90-99')
    assert.deepEqual(pixel(r, 5, 5), WHITE, '"Hidden" is red at rows 0-9')
  })

  test('hideLayers skips layers and groups by path; unknown paths are ignored', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {}, hideLayers: ['Background', 'Shirt', 'No such layer'] })
    assert.deepEqual(pixel(r, ...OUTSIDE), [0, 0, 0, 0])
    assert.deepEqual(pixel(r, ...RIGHT_SLOT), [0, 0, 0, 0], 'the group and the slot in it are hidden')
    assert.deepEqual(pixel(r, ...SLOT_MIDDLE), GREY)
    const nested = await render({ templatePath: f.twoSlots, slots: {}, hideLayers: ['Shirt/@design:right'] })
    assert.deepEqual(pixel(nested, ...RIGHT_SLOT), WHITE)
  })

  test('the same request renders the same bytes, also from a non-ASCII path', async () => {
    const slots = { default: { artworkPath: f.artWide }, 'front-warped-artwork': { artworkPath: f.uvGrid } }
    const [a, b, c] = await Promise.all([
      render({ templatePath: f.design, slots }),
      render({ templatePath: f.design, slots }),
      render({ templatePath: f.designUnicodePath, slots }),
    ])
    assert.ok(a.data.equals(b.data))
    assert.ok(a.data.equals(c.data))
  })

  test('warnings', async () => {
    const r = await render({ templatePath: f.displayColor, slots: {} })
    assert.deepEqual(r.warnings.map((w) => w.code), ['text_layer_rasterized'])
  })
})

describe('render() errors', () => {
  const art = () => ({ artworkPath: f.artWide })

  test('file_not_found: template or artwork', async () => {
    await rejectsWith(render({ templatePath: f.missing, slots: {} }), 'file_not_found')
    await rejectsWith(left({ artworkPath: f.missing }), 'file_not_found')
    await rejectsWith(left({ artworkPath: f.dir }), 'file_not_found')
  })

  test('not_a_psd', async () => {
    await rejectsWith(render({ templatePath: f.jpegNamedPsd, slots: {} }), 'not_a_psd')
  })

  test('unsupported_color_mode', async () => {
    await rejectsWith(render({ templatePath: corpus('CMYK/CMYK_8.psd'), slots: {} }), 'unsupported_color_mode')
  })

  test('no_design_slot: a template without @design layers, or without layers', async () => {
    await rejectsWith(render({ templatePath: corpus('SmartObjects/smart_objects_transformed.psd'), slots: {} }), 'no_design_slot')
    await rejectsWith(render({ templatePath: f.flat, slots: {} }), 'no_design_slot')
  })

  test('slot_not_found, before any artwork is read', async () => {
    const e = await rejectsWith(render({ templatePath: f.twoSlots, slots: { front: art() } }), 'slot_not_found')
    assert.match(e.message, /"front"/)
    await rejectsWith(render({ templatePath: f.twoSlots, slots: { left: art(), nope: { artworkPath: f.missing } } }), 'slot_not_found')
  })

  test('artwork_invalid: not an image, empty, truncated, or not PNG/JPEG/WebP', async () => {
    for (const artworkPath of [f.artText, f.artEmpty, f.artTruncated, f.artGif]) {
      const e = await rejectsWith(left({ artworkPath }), 'artwork_invalid')
      assert.ok(e.message.includes(artworkPath), e.message)
    }
  })

  test('too_large: the template, or the artwork (edge or bytes)', async () => {
    await rejectsWith(render({ templatePath: f.twoSlots, slots: {} }, { maxEdge: 199 }), 'too_large')
    await rejectsWith(render({ templatePath: f.twoSlots, slots: { left: { artworkPath: f.artBig } } }, { maxEdge: 599 }), 'too_large')
    const templateBytes = statSync(f.twoSlots).size
    assert.ok(statSync(f.artBig).size > templateBytes)
    await rejectsWith(render({ templatePath: f.twoSlots, slots: { left: { artworkPath: f.artBig } } }, { maxBytes: templateBytes }), 'too_large')
    const ok = await render({ templatePath: f.twoSlots, slots: { left: { artworkPath: f.artBig } } }, { maxEdge: 600 })
    assert.equal(ok.width, 200)
  })

  test('smart_object_linked, with the layer path', async () => {
    await rejectsWith(render({ templatePath: f.linked, slots: {} }), 'smart_object_linked', '@design')
  })

  test('internal: a truncated template', async () => {
    await rejectsWith(render({ templatePath: f.truncated, slots: {} }), 'internal')
  })

  test('a failing render among good ones rejects alone', async () => {
    const good = () => render({ templatePath: f.twoSlots, slots: { left: art() } })
    const settled = await Promise.allSettled([good(), left({ artworkPath: f.artText }), good()])
    assert.deepEqual(settled.map((s) => s.status), ['fulfilled', 'rejected', 'fulfilled'])
  })
})

describe('render() input validation', () => {
  const t = 'template.psd'
  const call = (request: unknown, opts?: unknown) => () => (render as (...a: unknown[]) => Promise<unknown>)(request, opts)
  const bad: Array<[string, () => Promise<unknown>]> = [
    ['no request', call(undefined)],
    ['request null', call(null)],
    ['request an array', call([])],
    ['request a Map', call(new Map())],
    ['templatePath missing', call({ slots: {} })],
    ['templatePath empty', call({ templatePath: '', slots: {} })],
    ['templatePath with NUL', call({ templatePath: 'a\0.psd', slots: {} })],
    ['slots missing', call({ templatePath: t })],
    ['slots an array', call({ templatePath: t, slots: [] })],
    ['slot input not an object', call({ templatePath: t, slots: { default: 'art.png' } })],
    ['artworkPath missing', call({ templatePath: t, slots: { default: {} } })],
    ['artworkPath a number', call({ templatePath: t, slots: { default: { artworkPath: 7 } } })],
    ['fit unknown', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', fit: 'fill' } } })],
    ['background too short', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0, 0] } } })],
    ['background over 255', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0, 256, 0] } } })],
    ['background fractional', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0.5, 0, 0] } } })],
    ['background a string', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: '#fff' } } })],
    ['hideLayers a string', call({ templatePath: t, slots: {}, hideLayers: 'Background' })],
    ['hideLayers with a number', call({ templatePath: t, slots: {}, hideLayers: ['a', 1] })],
    ['opts a number', call({ templatePath: t, slots: {} }, 5)],
    ['maxEdge zero', call({ templatePath: t, slots: {} }, { maxEdge: 0 })],
    ['maxBytes a string', call({ templatePath: t, slots: {} }, { maxBytes: '1' })],
  ]
  for (const [what, run] of bad) {
    test(`TypeError: ${what}`, async () => {
      await assert.rejects(run(), TypeError)
    })
  }
})
