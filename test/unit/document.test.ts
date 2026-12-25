import assert from 'node:assert/strict'
import { existsSync, mkdirSync, readdirSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync, lstatSync, chmodSync } from 'node:fs'
import { createRequire } from 'node:module'
import { join } from 'node:path'
import { after, before, describe, test } from 'node:test'

import { createPsd, openPsd, PsdError, render } from '../../dist/index.js'
import type { BlendMode, PsdDocument, PsdErrorCode, RenderResult } from '../../dist/index.js'
import '../golden/compare.mjs' // sets ag-psd up to read pixels without a canvas
import { corpus, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const { readPsd, writePsdBuffer } = createRequire(import.meta.url)('ag-psd')

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))
const out = (name: string) => join(f.dir, name)

type Rgba = [number, number, number, number]
const solid = (width: number, height: number, rgba: Rgba) => {
  const data = new Uint8Array(width * height * 4)
  for (let i = 0; i < data.length; i += 4) data.set(rgba, i)
  return { data, width, height }
}
const pixel = (r: RenderResult, x: number, y: number) => [...r.data.subarray((y * r.width + x) * 4, (y * r.width + x) * 4 + 4)]
const near = (a: number[], b: number[], by = 1) => assert.ok(a.every((v, i) => Math.abs(v - b[i]) <= by), `${a} is not close to ${b}`)
const paths = (doc: PsdDocument) => {
  const walk = (layers: PsdDocument['layers']): string[] => layers.flatMap((l) => [l.path, ...walk(l.children)])
  return walk(doc.layers)
}
const code = (expected: PsdErrorCode) => (error: unknown) => error instanceof PsdError && error.code === expected
const RED: Rgba = [255, 0, 0, 255]
const BLUE: Rgba = [0, 0, 255, 255]
const WHITE: Rgba = [255, 255, 255, 255]

describe('new documents', () => {
  for (const format of ['psd', 'psb'] as const) {
    for (const bitDepth of [8, 16, 32] as const) {
      test(`${format}, ${bitDepth} bits: pixels survive save, reopen and render()`, async () => {
        const doc = createPsd({ width: 40, height: 30, format, bitDepth })
        assert.deepEqual([doc.width, doc.height, doc.bitDepth, doc.format, doc.layers.length], [40, 30, bitDepth, format, 0])
        const noise = { data: Uint8Array.from({ length: 33 * 21 * 4 }, (_, i) => (i % 4 === 3 ? 255 : (i * 7919) % 256)), width: 33, height: 21 }
        await doc.addImage({ ...solid(40, 30, WHITE), name: 'Background' })
        await doc.addImage({ ...noise, name: 'Noise', x: 3, y: 5 })
        const drawn = await doc.render()
        const file = out(`new-${bitDepth}.${format}`)
        await doc.save(file)
        const again = await openPsd(file)
        assert.deepEqual([again.format, again.bitDepth, paths(again).join()], [format, bitDepth, 'Noise,Background'])
        for (const r of [drawn, await again.render(), await render({ templatePath: file, slots: {} })]) {
          for (const [x, y] of [[0, 0], [20, 12], [32, 20]]) near(pixel(r, x + 3, y + 5), [...noise.data.subarray((y * 33 + x) * 4, (y * 33 + x) * 4 + 4)])
          assert.deepEqual(pixel(r, 0, 0), WHITE)
        }
      })
    }
  }

  test('ag-psd, a separate implementation, reads the layers and the merged image', async () => {
    const doc = createPsd({ width: 20, height: 10 })
    const group = doc.addGroup({ name: 'Größe 🎨', opacity: 0.8 })
    await doc.addImage({ ...solid(8, 4, RED), name: 'Red', parent: group, x: 2, y: 3, blendMode: 'multiply', fill: 0.6, clipped: true, visible: true, locked: true })
    await doc.addImage({ ...solid(5, 5, BLUE), name: 'Blue', x: 10 })
    await doc.save(out('ag.psd'))
    const psd = readPsd(readFileSync(out('ag.psd')), { useImageData: true })
    const [g, blue] = [...psd.children].reverse().sort((a: any) => (a.children ? -1 : 1))
    assert.equal(g.name, 'Größe 🎨')
    assert.equal(g.blendMode, 'pass through')
    assert.ok(Math.abs(g.opacity - 0.8) < 0.003)
    const red = g.children[0]
    assert.deepEqual([red.name, red.left, red.top, red.right, red.bottom, red.blendMode, red.clipping], ['Red', 2, 3, 10, 7, 'multiply', true])
    assert.ok(Math.abs(red.fillOpacity - 0.6) < 0.003)
    assert.deepEqual([...red.imageData.data.subarray(0, 4)], RED)
    assert.equal(blue.name, 'Blue')
    assert.equal(psd.channels, 4, 'a transparent document stores its transparency')
    assert.deepEqual([...psd.imageData.data.subarray(12 * 4, 12 * 4 + 4)], BLUE)
    assert.equal(psd.imageData.data[3], 0)
    const ids = [g.id, red.id, blue.id]
    assert.equal(new Set(ids).size, 3, 'layer IDs are unique')
  })

  test('an empty document renders transparent and refuses to be saved', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    assert.ok((await doc.render()).data.every((v) => v === 0))
    await assert.rejects(doc.save(out('none.psd')), code('unsupported_edit'))
    assert.ok(!existsSync(out('none.psd')))
  })
})

describe('editing layers', () => {
  const sample = async () => {
    const doc = createPsd({ width: 20, height: 20 })
    await doc.addImage({ ...solid(20, 20, WHITE), name: 'Base' })
    const group = doc.addGroup({ name: 'Group' })
    await doc.addImage({ ...solid(10, 10, RED), name: 'Red', parent: group })
    await doc.addImage({ ...solid(10, 10, BLUE), name: 'Blue', parent: group })
    return doc
  }

  test('properties read back, and draw, after a save', async () => {
    const doc = await sample()
    doc.layer('Group/Blue').set({ name: 'Navy', opacity: 0.5, x: 5, y: 6 })
    doc.layer('Group/Red').visible = false
    await doc.save(out('props.psd'))
    const again = await openPsd(out('props.psd'))
    const navy = again.layer('Group/Navy')
    assert.deepEqual([navy.x, navy.y, navy.width, navy.height, navy.type, navy.parent?.name, navy.index], [5, 6, 10, 10, 'pixel', 'Group', 0])
    assert.ok(Math.abs(navy.opacity - 0.5) < 0.003)
    assert.equal(again.layer('Group/Red').visible, false)
    const r = await again.render()
    near(pixel(r, 10, 10), [127, 127, 255, 255])
    assert.deepEqual(pixel(r, 1, 1), WHITE)
  })

  test('every blend mode is stored and read back, on layers and groups', async () => {
    const doc = await sample()
    const modes: BlendMode[] = ['normal', 'dissolve', 'darken', 'multiply', 'color-burn', 'linear-burn', 'darker-color', 'lighten', 'screen',
      'color-dodge', 'linear-dodge', 'lighter-color', 'overlay', 'soft-light', 'hard-light', 'vivid-light', 'linear-light', 'pin-light', 'hard-mix',
      'difference', 'exclusion', 'subtract', 'divide', 'hue', 'saturation', 'color', 'luminosity']
    for (const mode of modes) {
      doc.layer('Group').blendMode = mode
      doc.layer('Group/Red').blendMode = mode
      assert.deepEqual([doc.layer('Group').blendMode, doc.layer('Group/Red').blendMode], [mode, mode])
    }
    doc.layer('Group').blendMode = 'multiply'
    doc.layer('Group/Blue').blendMode = 'screen'
    await doc.save(out('blend.psd'))
    const again = await openPsd(out('blend.psd'))
    assert.deepEqual([again.layer('Group').blendMode, again.layer('Group/Blue').blendMode], ['multiply', 'screen'])
    assert.throws(() => doc.layer('Group/Red').set({ blendMode: 'pass-through' }), code('unsupported_edit'))
  })

  test('move, nest and remove', async () => {
    const doc = await sample()
    const group = doc.layer('Group')
    doc.layer('Base').moveTo({ index: 0 })
    assert.deepEqual(paths(doc), ['Base', 'Group', 'Group/Blue', 'Group/Red'])
    doc.layer('Base').moveTo({ parent: group, index: 1 })
    assert.deepEqual(paths(doc), ['Group', 'Group/Blue', 'Group/Base', 'Group/Red'])
    doc.layer('Group/Red').moveTo({ parent: null, index: 99 })
    assert.deepEqual(paths(doc), ['Group', 'Group/Blue', 'Group/Base', 'Red'])
    const inner = doc.addGroup({ name: 'Inner', parent: group })
    assert.throws(() => group.moveTo({ parent: inner }), code('unsupported_edit'))
    assert.throws(() => inner.moveTo({ parent: doc.layer('Red') }), code('unsupported_edit'))
    const blue = doc.layer('Group/Blue')
    assert.ok(blue.equals(doc.layer('Group/Blue')))
    await doc.save(out('moved.psd'))
    assert.deepEqual(paths(await openPsd(out('moved.psd'))), ['Group', 'Group/Inner', 'Group/Blue', 'Group/Base', 'Red'])
    group.remove()
    assert.deepEqual(paths(doc), ['Red'])
    assert.throws(() => blue.name, code('layer_not_found'))
    assert.throws(() => doc.layer('Group'), code('layer_not_found'))
    assert.equal(doc.findLayer('Group'), undefined)
  })

  test('a refused set() changes nothing', async () => {
    const doc = await openPsd(corpus('TextLayers/TextLayers_Basic.psd'))
    const text = doc.layers.find((l) => l.type === 'text')!
    const { x, name } = text
    assert.throws(() => text.set({ name: 'New', x: 1 }), code('unsupported_edit'))
    assert.deepEqual([text.x, text.name], [x, name])
  })

  test('a pixel mask moves with its layer', async () => {
    const mask = { left: 2, top: 2, right: 6, bottom: 6, defaultColor: 0, imageData: { ...solid(4, 4, WHITE), data: new Uint8ClampedArray(64).fill(255) } }
    const image = (rgba: Rgba) => ({ width: 20, height: 20, data: new Uint8ClampedArray(solid(20, 20, rgba).data) })
    writeFileSync(out('mask.psd'), writePsdBuffer({ width: 20, height: 20, imageData: image(WHITE), children: [{ name: 'Masked', left: 0, top: 0, imageData: image(RED), mask }] }))
    const doc = await openPsd(out('mask.psd'))
    doc.layer('Masked').set({ x: 5, y: 7 })
    const r = await doc.render()
    assert.deepEqual([pixel(r, 7, 9), pixel(r, 10, 12)], [RED, RED])
    assert.deepEqual([pixel(r, 6, 9)[3], pixel(r, 11, 12)[3], pixel(r, 3, 3)[3]], [0, 0, 0])
  })
})

describe('images', () => {
  test('from a file, at its own size', async () => {
    const doc = createPsd({ width: 200, height: 100 })
    const layer = await doc.addImage({ path: f.artWide, name: 'Art', x: 10, y: 10 })
    assert.deepEqual([layer.width, layer.height], [160, 80])
    assert.deepEqual(pixel(await doc.render(), 15, 50), BLUE)
  })

  test('the pixels are copied when addImage() is called', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    const image = solid(4, 4, RED)
    const adding = doc.addImage(image)
    image.data.fill(0)
    await adding
    assert.deepEqual(pixel(await doc.render(), 1, 1), RED)
  })

  test('bad images and vanished parents', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    await assert.rejects(doc.addImage({ path: f.artText }), code('artwork_invalid'))
    await assert.rejects(doc.addImage({ path: out('missing.png') }), code('file_not_found'))
    const group = doc.addGroup()
    const adding = doc.addImage({ path: f.artWide, parent: group })
    group.remove()
    await assert.rejects(adding, code('layer_not_found'))
    assert.equal(doc.layers.length, 0)
  })
})

describe('saving', () => {
  test('over the opened file, through a symlink, keeping its permissions; no temporary files left', async () => {
    const dir = out('save')
    mkdirSync(dir)
    const file = join(dir, 'a.psd')
    writeFileSync(file, readFileSync(corpus('Groups/Groups_8bit.psd')))
    chmodSync(file, 0o600)
    symlinkSync(file, join(dir, 'link.psd'))
    const doc = await openPsd(join(dir, 'link.psd'))
    doc.layers[0].name = 'Renamed'
    await doc.save(join(dir, 'link.psd'))
    assert.ok(lstatSync(join(dir, 'link.psd')).isSymbolicLink())
    assert.equal(statSync(file).mode & 0o777, 0o600)
    assert.equal((await openPsd(file)).layers[0].name, 'Renamed')
    assert.deepEqual(readdirSync(dir).sort(), ['a.psd', 'link.psd'])
  })

  test('a failed save rejects with write_failed and leaves nothing behind', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    await doc.addImage(solid(4, 4, RED))
    await assert.rejects(doc.save(join(f.dir, 'no-such-folder', 'a.psd')), code('write_failed'))
    await assert.rejects(doc.save(f.dir), code('write_failed'))
    await assert.rejects(doc.save(out('wrong.psb')), TypeError)
  })

  test('saves the document as it was when save() was called', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    const layer = await doc.addImage({ ...solid(4, 4, RED), name: 'Then' })
    const saving = doc.save(out('then.psd'))
    layer.name = 'Now'
    await saving
    assert.equal((await openPsd(out('then.psd'))).layers[0].name, 'Then')
  })

  test('a flattened document opens as a Background layer', async () => {
    const image = { width: 20, height: 20, data: new Uint8ClampedArray(solid(20, 20, BLUE).data) }
    const file: Buffer = writePsdBuffer({ width: 20, height: 20, imageData: image })
    let at = 26
    for (let i = 0; i < 2; i++) at += 4 + file.readUInt32BE(at)
    // ag-psd adds an empty layer: cut the layer section out, leaving only the merged image.
    const merged = at + 4 + file.readUInt32BE(at)
    writeFileSync(out('flat.psd'), Buffer.concat([file.subarray(0, at), Buffer.alloc(4), file.subarray(merged)]))
    const doc = await openPsd(out('flat.psd'))
    assert.deepEqual(paths(doc), ['Background'])
    await doc.addImage({ ...solid(5, 5, RED), name: 'Dot' })
    await doc.save(out('flat2.psd'))
    const r = await render({ templatePath: out('flat2.psd'), slots: {} })
    assert.deepEqual([pixel(r, 1, 1), pixel(r, 10, 10)], [RED, BLUE])
  })

  test('alpha channels saved in the document are kept', async () => {
    const doc = createPsd({ width: 6, height: 5 })
    await doc.addImage(solid(6, 5, RED))
    await doc.save(out('alpha.psd'))
    // Swap the merged image for a raw one with a fourth channel: a saved selection.
    const file = readFileSync(out('alpha.psd'))
    let at = 26
    for (let i = 0; i < 3; i++) at += 4 + file.readUInt32BE(at)
    const plane = (v: number) => Buffer.alloc(30, v)
    const selection = Buffer.from(Array.from({ length: 30 }, (_, i) => i * 3))
    file.writeUInt16BE(4, 12)
    writeFileSync(out('alpha.psd'), Buffer.concat([file.subarray(0, at), Buffer.from([0, 0]), plane(255), plane(0), plane(0), selection]))
    const again = await openPsd(out('alpha.psd'))
    again.layers[0].opacity = 0.5
    await again.save(out('alpha2.psd'))
    const saved = readFileSync(out('alpha2.psd'))
    assert.equal(saved.readUInt16BE(12), 4)
    assert.ok(saved.subarray(-30).equals(selection))
  })
})

describe('arguments', () => {
  test('are checked before anything happens', async () => {
    const doc = createPsd({ width: 4, height: 4 })
    const group = doc.addGroup()
    assert.throws(() => createPsd({ width: 0, height: 1 }), TypeError)
    assert.throws(() => createPsd({ width: 30001, height: 1 }), TypeError)
    assert.throws(() => createPsd({ width: 1, height: 1, bitDepth: 12 as 8 }), TypeError)
    assert.throws(() => group.set({ opacity: 2 }), TypeError)
    assert.throws(() => group.set({ opacity: NaN }), TypeError)
    assert.throws(() => group.set({ colour: 1 } as object), /unknown property: colour/)
    assert.throws(() => group.set({ blendMode: 'mulitply' as BlendMode }), TypeError)
    assert.throws(() => group.moveTo({ index: -1 }), TypeError)
    assert.throws(() => doc.addGroup({ parent: createPsd({ width: 1, height: 1 }).addGroup() }), /another document/)
    await assert.rejects(doc.addImage({ data: new Uint8Array(3), width: 1, height: 1 }), TypeError)
    await assert.rejects(doc.addImage({ path: 'a.png', width: 1 } as never), TypeError)
    await assert.rejects(openPsd(''), TypeError)
    await assert.rejects(openPsd(out('missing.psd')), code('file_not_found'))
    await assert.rejects(openPsd(f.artText), code('not_a_psd'))
  })

  test('truncated files are refused, not crashed on', async () => {
    const whole = readFileSync(corpus('Groups/Groups_8bit.psd'))
    for (let i = 1; i < 40; i++) {
      writeFileSync(out('cut.psd'), whole.subarray(0, Math.floor((whole.length * i) / 40)))
      await openPsd(out('cut.psd')).then((d) => d.render()).catch((error) => assert.ok(error instanceof PsdError, String(error)))
    }
  })
})
