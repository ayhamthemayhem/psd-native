// Saving Photoshop's own files (the PhotoshopAPI corpus): an unedited save copies the file, and an
// edited one keeps every layer, setting and pixel. One file at a time.
import assert from 'node:assert/strict'
import { createHash } from 'node:crypto'
import { mkdtempSync, readdirSync, readFileSync, rmSync } from 'node:fs'
import { createRequire } from 'node:module'
import { tmpdir } from 'node:os'
import { basename, extname, join } from 'node:path'
import { after, describe, test } from 'node:test'

import { openPsd, PsdError } from '../../dist/index.js'
import { corpus } from '../helpers/fixtures.ts'
import { compareImages, MAX_MISMATCH_PERCENT, readStoredComposite } from './compare.mjs'
import { asImage } from './golden.ts'

const { readPsd } = createRequire(import.meta.url)('ag-psd')
const dir = mkdtempSync(join(tmpdir(), 'psd-save-'))
after(() => rmSync(dir, { recursive: true, force: true }))

const read = (file: string) =>
  readPsd(readFileSync(file), { skipLayerImageData: true, skipCompositeImageData: true, skipThumbnail: true })

/** Everything ag-psd reads except what an edit is meant to update. */
function structure(psd: Record<string, any>): unknown {
  const { channels: _channels, imageResources, ...rest } = psd
  const { versionInfo: _versionInfo, ...resources } = imageResources ?? {}
  // Binary data (embedded files) as a hash: as JSON it would take gigabytes.
  const short = (_key: string, value: unknown) =>
    ArrayBuffer.isView(value) ? createHash('sha1').update(value as Uint8Array).digest('hex') : value
  return JSON.parse(JSON.stringify({ ...rest, resources }, short))
}

const root = corpus('')
const files = readdirSync(root, { recursive: true, encoding: 'utf8' }).filter((f) => /\.ps[db]$/i.test(f)).sort()

describe('saving the corpus', () => {
  for (const name of files) {
    test(name, async (t) => {
      const file = join(root, name)
      let doc
      try {
        doc = await openPsd(file)
      } catch (error) {
        assert.ok(error instanceof PsdError && error.code === 'unsupported_color_mode', String(error))
        return t.skip('not RGB')
      }
      const copy = join(dir, `copy-${basename(name)}`)
      await doc.save(copy)
      assert.ok(readFileSync(copy).equals(readFileSync(file)), 'an unedited save is the same file')

      const before = await doc.render()
      doc.layers[0].visible = doc.layers[0].visible // an edit that changes nothing
      const edited = join(dir, `edited${extname(name)}`)
      await doc.save(edited)
      assert.deepEqual(structure(read(edited)), structure(read(file)))
      const again = await (await openPsd(edited)).render()
      assert.ok(again.data.equals(before.data), 'the layers draw the same')
      const merged = compareImages(readStoredComposite(edited)!, asImage(again))
      assert.ok(merged.mismatchPercent <= MAX_MISMATCH_PERCENT, `merged image: ${merged.mismatchPercent}% differs`)
      rmSync(copy)
    })
  }
})
