import assert from 'node:assert/strict'
import { rmSync, statSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { join } from 'node:path'
import { after, before, describe, test } from 'node:test'
import { runInNewContext } from 'node:vm'

import { PsdError, render } from '../../dist/index.js'
import type { PsdErrorCode, RenderRequest, RenderResult } from '../../dist/index.js'
import { corpus, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const { writePsdBuffer } = createRequire(import.meta.url)('ag-psd')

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

  test('without slots, any layered document is composited as it is', async () => {
    for (const path of [corpus('SmartObjects/smart_objects_transformed.psd'), corpus('Groups/Groups_16bit.psd'), corpus('SingleLayer/SingleLayer_32bit.psb'), f.poster]) {
      const out = await render({ templatePath: path, slots: {} })
      assert.equal(out.data.length, out.width * out.height * 4, path)
      assert.ok(out.data.some((b) => b !== 0), `${path}: not blank`)
    }
  })

  test('skipped adjustment layers: what is clipped to one shows inside its mask; clipped, one changes nothing', async () => {
    // Brightness/contrast (not applied) masked to the left half, with a red layer clipped to it; a
    // blue square with another adjustment layer clipped to it.
    const fill = (w: number, h: number, at: (x: number) => Rgba) => {
      const data = new Uint8ClampedArray(w * h * 4)
      for (let i = 0; i < w * h; i++) data.set(at(i % w), i * 4)
      return { width: w, height: h, data }
    }
    const path = join(f.dir, 'adjustment-clip.psd')
    writeFileSync(
      path,
      writePsdBuffer({
        width: 64,
        height: 48,
        children: [
          { name: 'Background', left: 0, top: 0, imageData: fill(64, 48, () => WHITE) },
          {
            name: 'Brightness',
            adjustment: { type: 'brightness/contrast', brightness: 20, contrast: 0 },
            mask: { left: 0, top: 0, right: 64, bottom: 48, defaultColor: 0, imageData: fill(64, 48, (x) => (x < 32 ? WHITE : [0, 0, 0, 255])) },
          },
          { name: 'Red', clipping: true, left: 0, top: 0, imageData: fill(64, 48, () => RED) },
          { name: 'Blue', left: 40, top: 30, imageData: fill(16, 16, () => BLUE) },
          { name: 'Contrast', clipping: true, adjustment: { type: 'brightness/contrast', brightness: 0, contrast: 30 } },
        ],
      }),
    )
    const out = await render({ templatePath: path, slots: {} })
    assert.deepEqual(pixel(out, 10, 20), RED)
    assert.deepEqual(pixel(out, 50, 20), WHITE)
    assert.deepEqual(pixel(out, 48, 38), BLUE)
    assert.deepEqual(out.warnings.map((w) => w.code), ['adjustment_layer_skipped', 'adjustment_layer_skipped'])
  })

  test('layers and masks that start off the canvas are cut at its edge, not shifted', async () => {
    // A 64x48 canvas. The layer is 100x80 at (-40, -30) and encodes its own coordinates: red = 2x,
    // green = 2y. Its mask is 60x40 at (-20, -10), with value 4 x its own x, and hides the layer
    // everywhere else.
    const make = (w: number, h: number, at: (x: number, y: number) => Rgba) => {
      const data = new Uint8ClampedArray(w * h * 4)
      for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) data.set(at(x, y), (y * w + x) * 4)
      return { width: w, height: h, data }
    }
    const path = join(f.dir, 'off-canvas.psd')
    writeFileSync(
      path,
      writePsdBuffer({
        width: 64,
        height: 48,
        children: [
          { name: 'Background', left: 0, top: 0, imageData: make(64, 48, () => WHITE) },
          {
            name: 'Coordinates',
            left: -40,
            top: -30,
            imageData: make(100, 80, (x, y) => [2 * x, 2 * y, 0, 255]),
            mask: { left: -20, top: -10, right: 40, bottom: 30, defaultColor: 0, imageData: make(60, 40, (x) => [4 * x, 4 * x, 4 * x, 255]) },
          },
        ],
      }),
    )
    const out = await render({ templatePath: path, slots: {} })
    for (const [x, y] of [[0, 0], [10, 5], [39, 29], [20, 12]]) {
      const m = Math.min(255, 4 * (x + 20)) / 255
      const want = [2 * (x + 40) * m + 255 * (1 - m), 2 * (y + 30) * m + 255 * (1 - m), 255 * (1 - m)]
      const got = pixel(out, x, y)
      for (let c = 0; c < 3; c++) assert.ok(Math.abs(got[c] - want[c]) <= 2, `(${x}, ${y}): got ${got}, want ${want.map(Math.round)}`)
    }
    assert.deepEqual(pixel(out, 40, 20), WHITE, 'right of the mask')
    assert.deepEqual(pixel(out, 63, 47), WHITE, 'past the layer')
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

  test('no_design_slot: slots requested from a document without @design layers', async () => {
    const slots = { default: { artworkPath: f.artPoster } }
    await rejectsWith(render({ templatePath: corpus('SmartObjects/smart_objects_transformed.psd'), slots }), 'no_design_slot')
    await rejectsWith(render({ templatePath: f.flat, slots }), 'no_design_slot')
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
    ['slots a Map', call({ templatePath: t, slots: new Map([['default', { artworkPath: 'a.png' }]]) })],
    ['templatePath missing', call({ slots: {} })],
    ['templatePath empty', call({ templatePath: '', slots: {} })],
    ['templatePath with NUL', call({ templatePath: 'a\0.psd', slots: {} })],
    ['slots missing', call({ templatePath: t })],
    ['slots an array', call({ templatePath: t, slots: [] })],
    ['slot input not an object', call({ templatePath: t, slots: { default: 'art.png' } })],
    ['artworkPath missing', call({ templatePath: t, slots: { default: {} } })],
    ['artworkPath a number', call({ templatePath: t, slots: { default: { artworkPath: 7 } } })],
    ['fit unknown', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', fit: 'fill' } } })],
    ['fit null', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', fit: null } } })],
    ['background too short', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0, 0] } } })],
    ['background over 255', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0, 256, 0] } } })],
    ['background fractional', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [0, 0.5, 0, 0] } } })],
    ['background a string', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: '#fff' } } })],
    ['background sparse', call({ templatePath: t, slots: { default: { artworkPath: 'a.png', background: [255, , 0, 255] } } })],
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

  test('accepts requests built in another realm or as class instances', async () => {
    const fromVm = runInNewContext('({ templatePath: p, slots: {}, hideLayers: [] })', { p: f.poster }) as RenderRequest
    assert.equal((await render(fromVm)).width, 1200)
    class Request {
      templatePath = f.poster
      slots = {}
    }
    assert.equal((await render(new Request())).width, 1200)
  })
})
