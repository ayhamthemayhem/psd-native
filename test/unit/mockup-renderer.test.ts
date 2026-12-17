// examples/mockup-renderer.ts: the work the Adonis job example does (examples/adonis-job.ts).
import assert from 'node:assert/strict'
import { before, describe, test } from 'node:test'

import sharp from 'sharp'

import { PsdError as PackagePsdError } from '../../dist/index.js'
import { PsdError, renderMockup } from '../../examples/mockup-renderer.ts'
import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

let f: Fixtures
before(async () => {
  f = await fixtures()
})

describe('examples/mockup-renderer', () => {
  test('renders a WebP at full size when it fits in maxSize', async () => {
    const m = await renderMockup({ templatePath: f.poster, artwork: { default: f.artPoster } })
    assert.deepEqual([m.width, m.height], [1200, 1600])
    const meta = await sharp(m.webp).metadata()
    assert.deepEqual([meta.format, meta.width, meta.height], ['webp', 1200, 1600])
    assert.deepEqual(m.warnings, [])
    for (const key of ['loadMs', 'replaceMs', 'compositeMs', 'encodeMs'] as const) assert.ok(m.timings[key] >= 0)
  })

  test('shrinks to maxSize and fills several slots', async () => {
    const m = await renderMockup({ templatePath: f.twoSlots, artwork: { left: f.artWide, right: f.artJpeg }, fit: 'contain', maxSize: 100 })
    assert.deepEqual([m.width, m.height], [100, 50])
  })

  test('rejects with the package\'s PsdError, so a job can tell template problems from the rest', async () => {
    await assert.rejects(renderMockup({ templatePath: f.poster, artwork: { default: f.artText } }), (error: unknown) => {
      assert.ok(error instanceof PsdError)
      assert.equal(PsdError, PackagePsdError)
      assert.equal(error.code, 'artwork_invalid')
      return true
    })
  })
})
