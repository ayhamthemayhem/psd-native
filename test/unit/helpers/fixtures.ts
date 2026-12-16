// Test templates for the unit tests, built at test time in a temp folder (no binaries in git).
//
// The spec's own fixtures (test/fixtures/, see its README) aren't available yet, so these stand in:
// - Photoshop-made files from the PhotoshopAPI submodule's corpus (BSD-3), some with layers renamed
//   to @design names. A rename keeps the name's length, so only the bytes of the name change.
// - Small files written with ag-psd for cases the corpus doesn't have (adjustment layer, dissolve
//   blend mode, externally linked smart object, flattened document).
import { copyFileSync, mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'

const require = createRequire(import.meta.url)
const { writePsdBuffer } = require('ag-psd')
const sharp = require('sharp')

/** A file of the PhotoshopAPI test corpus (deps/PhotoshopAPI/PhotoshopTest/documents). */
export function corpus(relativePath: string): string {
  return fileURLToPath(new URL(`../../../deps/PhotoshopAPI/PhotoshopTest/documents/${relativePath}`, import.meta.url))
}

function countOf(haystack: Buffer, needle: Buffer): number {
  let n = 0
  for (let i = haystack.indexOf(needle); i !== -1; i = haystack.indexOf(needle, i + 1)) n++
  return n
}

/**
 * Rename layers in a PSD's bytes. Each name must keep its length and occur exactly once as a layer
 * record name (Pascal string) and once in its 'luni' block (UTF-16 with a length prefix).
 */
export function renameLayers(psd: Buffer, renames: Record<string, string>): Buffer {
  let out = Buffer.from(psd)
  for (const [from, to] of Object.entries(renames)) {
    if (from.length !== to.length) throw new Error(`renameLayers: "${from}" and "${to}" differ in length`)
    const len4 = Buffer.alloc(4)
    len4.writeUInt32BE(from.length)
    const forms: Array<[Buffer, Buffer]> = [
      [Buffer.concat([Buffer.from([from.length]), Buffer.from(from, 'latin1')]), Buffer.concat([Buffer.from([to.length]), Buffer.from(to, 'latin1')])],
      [Buffer.concat([len4, Buffer.from(from, 'utf16le').swap16()]), Buffer.concat([len4, Buffer.from(to, 'utf16le').swap16()])],
    ]
    for (const [a, b] of forms) {
      const n = countOf(out, a)
      if (n !== 1) throw new Error(`renameLayers: "${from}" found ${n} times`)
      const i = out.indexOf(a)
      b.copy(out, i)
    }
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

export interface Fixtures {
  dir: string
  /** smart_objects_transformed.psd with 3 slots: default, back-of-shirt, front-warped-artwork (in a group). */
  design: string
  /** The same file in a folder with spaces and non-ASCII characters. */
  designUnicodePath: string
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
}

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

  const designBytes = renameLayers(readFileSync(corpus('SmartObjects/smart_objects_transformed.psd')), {
    control: '@design',
    perspective_transform: '@design:back-of-shirt',
    bbox_change_perspective_warp: '@design:front-warped-artwork',
  })
  const design = file('design.psd', designBytes)
  const unicodeDir = join(dir, 'Mockups ü 日本')
  mkdirSync(unicodeDir)
  const designUnicodePath = join(unicodeDir, 'tée shirt.psd')
  copyFileSync(design, designUnicodePath)

  const id = '20953ddb-9391-11ec-b4f1-c15674f50bc4'
  const linked = file(
    'linked.psd',
    agPsd([{ name: '@design', left: 16, top: 12, imageData: solid(32, 24, [0, 0, 255, 255]),
      placedLayer: { id, placed: id, type: 'raster', transform: [16, 12, 48, 12, 48, 36, 16, 36], width: 32, height: 24 } }], {
      linkedFiles: [{ id, name: 'art.png', type: 'png', linkedFile: { fileSize: 100, name: 'art.png', fullPath: '/nowhere/art.png', originalPath: '/nowhere/art.png', relativePath: 'art.png' } }],
    }),
  )

  return {
    dir,
    design,
    designUnicodePath,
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
  }
}
