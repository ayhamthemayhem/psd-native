// Test templates and artwork, built at test time in a temp folder (no binaries in git).
//
// The spec's own fixtures (test/fixtures/, see its README) aren't available yet, so these stand in:
// - Photoshop-made files from the PhotoshopAPI submodule's corpus (BSD-3), some with layers renamed
//   to @design names. A rename keeps the name's length, so only the bytes of the name change.
// - Small files written with ag-psd for cases the corpus doesn't have (two slots in a group, @hide
//   layer, adjustment layer, dissolve blend mode, externally linked smart object, flattened document).
// - Artwork made with sharp, plus the image embedded in the corpus's smart objects (uv_grid_512.jpg).
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'

const require = createRequire(import.meta.url)
const { readPsd, writePsdBuffer } = require('ag-psd')
const sharp = require('sharp')

/** A file of the PhotoshopAPI test corpus (deps/PhotoshopAPI/PhotoshopTest/documents). */
export function corpus(relativePath: string): string {
  return fileURLToPath(new URL(`../../deps/PhotoshopAPI/PhotoshopTest/documents/${relativePath}`, import.meta.url))
}

function countOf(haystack: Buffer, needle: Buffer): number {
  let n = 0
  for (let i = haystack.indexOf(needle); i !== -1; i = haystack.indexOf(needle, i + 1)) n++
  return n
}

/**
 * Rename layers in a PSD's bytes. Each name must keep its length. A layer's name is stored twice in
 * its layer record: as a Pascal string (Photoshop keeps only the first 31 characters there) and in
 * its 'luni' block (UTF-16 with a length prefix). Each pair renames the first layer that still has
 * the old name, so a name used by several layers is renamed one layer at a time, in file order
 * (bottom layer first).
 */
export function renameLayers(psd: Buffer, renames: Record<string, string> | Array<[string, string]>): Buffer {
  const out = Buffer.from(psd)
  for (const [from, to] of Array.isArray(renames) ? renames : Object.entries(renames)) {
    if (from.length !== to.length) throw new Error(`renameLayers: "${from}" and "${to}" differ in length`)
    const len4 = Buffer.alloc(4)
    len4.writeUInt32BE(from.length)
    const pascal = (name: string) => Buffer.concat([Buffer.from([Math.min(name.length, 31)]), Buffer.from(name.slice(0, 31), 'latin1')])
    const forms: Array<[Buffer, Buffer]> = [
      [pascal(from), pascal(to)],
      [Buffer.concat([len4, Buffer.from(from, 'utf16le').swap16()]), Buffer.concat([len4, Buffer.from(to, 'utf16le').swap16()])],
    ]
    const counts = forms.map(([a]) => countOf(out, a))
    if (counts[0] === 0 || counts[0] !== counts[1]) {
      throw new Error(`renameLayers: "${from}" found ${counts[0]} times as a name and ${counts[1]} times as a Unicode name`)
    }
    for (const [a, b] of forms) b.copy(out, out.indexOf(a))
  }
  return out
}

type Rgba = [number, number, number, number]
const solid = (width: number, height: number, rgba: Rgba) => {
  const data = new Uint8ClampedArray(width * height * 4)
  for (let i = 0; i < data.length; i += 4) data.set(rgba, i)
  return { width, height, data }
}

/** A 64x48 document: white background layer plus `layers` (ag-psd layer objects). */
function agPsd(layers: object[], extra: object = {}): Buffer {
  return writePsdBuffer({
    width: 64,
    height: 48,
    imageData: solid(64, 48, [255, 255, 255, 255]),
    children: [{ name: 'Background', left: 0, top: 0, imageData: solid(64, 48, [255, 255, 255, 255]) }, ...layers],
    ...extra,
  })
}

/** An image made pixel by pixel: `pixel(x, y)` gives its RGBA. */
function image(width: number, height: number, pixel: (x: number, y: number) => Rgba) {
  const data = Buffer.alloc(width * height * 4)
  for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) data.set(pixel(x, y), (y * width + x) * 4)
  return sharp(data, { raw: { width, height, channels: 4 } })
}

/** An embedded smart object (raster, `size` px square) placed at (x, y), showing mid grey. */
function placed(name: string, id: string, x: number, y: number, size: number) {
  return {
    name,
    left: x,
    top: y,
    imageData: solid(size, size, [128, 128, 128, 255]),
    placedLayer: { id, placed: id, type: 'raster', transform: [x, y, x + size, y, x + size, y + size, x, y + size], width: size, height: size },
  }
}

export interface Fixtures {
  dir: string
  /** smart_objects_transformed.psd with 3 slots: default, back-of-shirt, front-warped-artwork (in a group). */
  design: string
  /** The same file in a folder with spaces and non-ASCII characters. */
  designUnicodePath: string
  /**
   * smart_objects_transformed.psd with 10 of its 11 smart objects as slots (every one but "rotation"):
   * no transform, perspective, warps, quilt warps. All show uvGrid. See DESIGN_ALL_SLOTS.
   */
  designAll: string
  /** layers_with_display_color.psd / .psb with its smart object renamed "@design:uvg". */
  displayColor: string
  displayColorPsb: string
  /**
   * 200x100 (ag-psd), white "Background", two 80x80 slots showing mid grey (128):
   * "@design:left" at (10, 10) and "Shirt/@design:right" at (110, 10) (in group "Shirt").
   * Never drawn: "@hide guides" (black, rows 90-99) and "Hidden" (red, rows 0-9, visibility off).
   */
  twoSlots: string
  /**
   * Stand-in for the spec's flat-poster.psd (ag-psd), 1200x1600: white background, "@design" slot
   * 1000x1400 at (100, 100) showing mid grey, a multiply "Shading" layer over it at 60% opacity and
   * a dark "Frame" border. With artPoster in the slot it is the load and memory tests' render.
   */
  poster: string
  /** 1500x2000 PNG, a smooth gradient: the poster's artwork (cover crops it a little). */
  artPoster: string
  /** layer_effects_ignored x2 (Photoshop-made). */
  effects: string
  /** text_layer_rasterized x2 (Photoshop-made). */
  text: string
  /** adjustment_layer_skipped + blend_mode_unsupported (ag-psd). */
  adjustDissolve: string
  /** "@design" smart object linked to an external file (ag-psd): smart_object_linked. */
  linked: string
  /** No layers, just the merged image (ag-psd). */
  flat: string
  /** A JPEG named .psd: not_a_psd. */
  jpegNamedPsd: string
  /** The design file cut at 90%: parse failure (internal). Used to hang (patch 0006). */
  truncated: string
  /** A path that doesn't exist. */
  missing: string

  /** The 512x512 JPEG embedded in the corpus's smart objects: their own content. */
  uvGrid: string
  /** 160x80 PNG: blue where x < 40, red elsewhere. */
  artWide: string
  /** The same pixels as artWide, lossless WebP. */
  artWideWebp: string
  /** 40x40 JPEG, solid red. */
  artJpeg: string
  /** 80x80 PNG, red at alpha 128. */
  artHalfAlpha: string
  /** 600x600 PNG of noise (about 1 MB): over the artwork limits in the too_large tests. */
  artBig: string
  /** Not images: text named .png, an empty .png, a PNG cut in half, a GIF (valid, but not allowed). */
  artText: string
  artEmpty: string
  artTruncated: string
  artGif: string
}

/** designAll's slots. */
export const DESIGN_ALL_SLOTS = [
  'default',
  'back-of-shirt',
  'front-warped-artwork',
  'nbc-01',
  'nbc-02',
  'bc1',
  'bc2',
  'nbc-perspective-warp-01',
  'nbc-perspective-transform-01',
  'quilt-perspective-artwork',
]

let built: Promise<Fixtures> | undefined

/** Builds the fixtures once per process. */
export function fixtures(): Promise<Fixtures> {
  built ??= build()
  return built
}

async function build(): Promise<Fixtures> {
  const dir = mkdtempSync(join(tmpdir(), 'psd-native-test-'))
  const file = (name: string, bytes: Buffer | Uint8Array) => {
    const path = join(dir, name)
    writeFileSync(path, bytes)
    return path
  }

  const transformed = readFileSync(corpus('SmartObjects/smart_objects_transformed.psd'))
  const designBytes = renameLayers(transformed, {
    control: '@design',
    perspective_transform: '@design:back-of-shirt',
    bbox_change_perspective_warp: '@design:front-warped-artwork',
  })
  const design = file('design.psd', designBytes)
  const unicodeDir = join(dir, 'Mockups ü 日本')
  mkdirSync(unicodeDir)
  const designUnicodePath = join(unicodeDir, 'tée shirt.psd')
  copyFileSync(design, designUnicodePath)

  const designAll = file(
    'design-all.psd',
    renameLayers(designBytes, [
      ['no_bbox_change', '@design:nbc-01'],
      ['no_bbox_change', '@design:nbc-02'],
      ['bbox_change', '@design:bc1'],
      ['bbox_change', '@design:bc2'],
      ['no_bbox_change_perspective_warp', '@design:nbc-perspective-warp-01'],
      ['no_bbox_change_perspective_transform', '@design:nbc-perspective-transform-01'],
      ['bbox_change_perspective_transform', '@design:quilt-perspective-artwork'],
    ]),
  )
  const uvg = { uv_grid_512: '@design:uvg' }
  const displayColor = file('display-color.psd', renameLayers(readFileSync(corpus('LayerColor/layers_with_display_color.psd')), uvg))
  const displayColorPsb = file('display-color.psb', renameLayers(readFileSync(corpus('LayerColor/layers_with_display_color.psb')), uvg))

  // All 11 smart objects of smart_objects_transformed.psd embed the same file.
  const embedded = readPsd(transformed, { skipLayerImageData: true, skipCompositeImageData: true, skipThumbnail: true })
  const uvGrid = file('uv_grid_512.jpg', embedded.linkedFiles[0].data)

  const pngOf = async (width: number, height: number, rgba: Rgba) => new Uint8Array(await image(width, height, () => rgba).png().toBuffer())
  const leftId = '11111111-1111-11ec-b4f1-c15674f50bc4'
  const rightId = '22222222-2222-11ec-b4f1-c15674f50bc4'
  const twoSlots = file(
    'two-slots.psd',
    writePsdBuffer({
      width: 200,
      height: 100,
      imageData: solid(200, 100, [255, 255, 255, 255]),
      children: [
        { name: 'Background', left: 0, top: 0, imageData: solid(200, 100, [255, 255, 255, 255]) },
        placed('@design:left', leftId, 10, 10, 80),
        { name: 'Shirt', opened: true, children: [placed('@design:right', rightId, 110, 10, 80)] },
        { name: '@hide guides', left: 0, top: 90, imageData: solid(200, 10, [0, 0, 0, 255]) },
        { name: 'Hidden', hidden: true, left: 0, top: 0, imageData: solid(200, 10, [255, 0, 0, 255]) },
      ],
      linkedFiles: [
        { id: leftId, name: 'left.png', type: 'png ', data: await pngOf(80, 80, [128, 128, 128, 255]) },
        { id: rightId, name: 'right.png', type: 'png ', data: await pngOf(80, 80, [128, 128, 128, 255]) },
      ],
    }),
  )

  const posterId = '33333333-3333-11ec-b4f1-c15674f50bc4'
  const shading = image(1000, 1400, (x, y) => {
    const v = 255 - Math.round(60 * (x / 1000) * (y / 1400))
    return [v, v, v, 255]
  })
  const shadingRaw: Buffer = await shading.raw().toBuffer()
  const frame = solid(1200, 1600, [40, 40, 40, 255])
  for (let y = 60; y < 1540; y++) frame.data.fill(0, (y * 1200 + 60) * 4, (y * 1200 + 1140) * 4) // transparent inside
  const poster = file(
    'poster.psd',
    writePsdBuffer({
      width: 1200,
      height: 1600,
      imageData: solid(1200, 1600, [255, 255, 255, 255]),
      children: [
        { name: 'Background', left: 0, top: 0, imageData: solid(1200, 1600, [255, 255, 255, 255]) },
        {
          name: '@design',
          left: 100,
          top: 100,
          imageData: solid(1000, 1400, [128, 128, 128, 255]),
          placedLayer: { id: posterId, placed: posterId, type: 'raster', transform: [100, 100, 1100, 100, 1100, 1500, 100, 1500], width: 1000, height: 1400 },
        },
        { name: 'Shading', blendMode: 'multiply', opacity: 0.6, left: 100, top: 100, imageData: { width: 1000, height: 1400, data: new Uint8ClampedArray(shadingRaw) } },
        { name: 'Frame', left: 0, top: 0, imageData: frame },
      ],
      linkedFiles: [{ id: posterId, name: 'poster.png', type: 'png ', data: await pngOf(1000, 1400, [128, 128, 128, 255]) }],
    }),
  )
  const artPoster = file(
    'art-poster.png',
    await image(1500, 2000, (x, y) => [Math.round((255 * x) / 1499), Math.round((255 * y) / 1999), 160, 255]).png().toBuffer(),
  )

  const id = '20953ddb-9391-11ec-b4f1-c15674f50bc4'
  const linked = file(
    'linked.psd',
    agPsd([{ name: '@design', left: 16, top: 12, imageData: solid(32, 24, [0, 0, 255, 255]),
      placedLayer: { id, placed: id, type: 'raster', transform: [16, 12, 48, 12, 48, 36, 16, 36], width: 32, height: 24 } }], {
      linkedFiles: [{ id, name: 'art.png', type: 'png', linkedFile: { fileSize: 100, name: 'art.png', fullPath: '/nowhere/art.png', originalPath: '/nowhere/art.png', relativePath: 'art.png' } }],
    }),
  )

  const wide = (x: number): Rgba => (x < 40 ? [0, 0, 255, 255] : [255, 0, 0, 255])
  let seed = 1
  const noise = (): number => ((seed = (seed * 1103515245 + 12345) >>> 0) >>> 16) & 255
  const bigPng = await image(600, 600, () => [noise(), noise(), noise(), 255]).png({ compressionLevel: 0 }).toBuffer()

  return {
    dir,
    design,
    designUnicodePath,
    designAll,
    displayColor,
    displayColorPsb,
    twoSlots,
    poster,
    artPoster,
    effects: corpus('SmartObjects/smart_object_file_no_warp.psd'),
    text: corpus('TextLayers/TextLayers_Basic.psd'),
    adjustDissolve: file(
      'adjust-dissolve.psd',
      agPsd([
        { name: 'Brightness', adjustment: { type: 'brightness/contrast', brightness: 20, contrast: 0 } },
        { name: 'Speckle', blendMode: 'dissolve', opacity: 0.5, left: 8, top: 8, imageData: solid(16, 16, [255, 0, 0, 255]) },
      ]),
    ),
    linked,
    flat: file('flat.psd', writePsdBuffer({ width: 32, height: 32, imageData: solid(32, 32, [255, 255, 255, 255]) })),
    jpegNamedPsd: file('photo.psd', await sharp({ create: { width: 16, height: 16, channels: 3, background: '#c33' } }).jpeg().toBuffer()),
    truncated: file('truncated.psd', designBytes.subarray(0, Math.floor(designBytes.length * 0.9))),
    missing: join(dir, 'does-not-exist.psd'),

    uvGrid,
    artWide: file('art-wide.png', await image(160, 80, wide).png().toBuffer()),
    artWideWebp: file('art-wide.webp', await image(160, 80, wide).webp({ lossless: true }).toBuffer()),
    artJpeg: file('art.jpg', await image(40, 40, () => [255, 0, 0, 255]).jpeg({ quality: 100 }).toBuffer()),
    artHalfAlpha: file('art-half-alpha.png', await image(80, 80, () => [255, 0, 0, 128]).png().toBuffer()),
    artBig: file('art-big.png', bigPng),
    artText: file('notes.png', Buffer.from('this is not an image\n')),
    artEmpty: file('empty.png', Buffer.alloc(0)),
    artTruncated: file('cut.png', bigPng.subarray(0, bigPng.length >> 1)),
    artGif: file('art.gif', await image(16, 16, () => [255, 0, 0, 255]).gif().toBuffer()),
  }
}
