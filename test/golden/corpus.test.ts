// Golden tests on Photoshop-made templates from the PhotoshopAPI corpus, until the spec fixtures
// arrive (see fixtures.test.ts). The reference is the composite Photoshop saved in each file. Filling
// a slot with the image its smart object already embeds (uv_grid_512.jpg) must reproduce that
// composite: our smart-object renderer (fit, transform, warp) against Photoshop's.
import assert from 'node:assert/strict'
import { rmSync } from 'node:fs'
import { after, before, describe, test } from 'node:test'

import { render } from '../../dist/index.js'
import { DESIGN_ALL_SLOTS, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'
import { isPlaceholder, readStoredComposite } from './compare.mjs'
import { assertGolden } from './golden.ts'

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

interface Case {
  name: string
  template: (f: Fixtures) => string
  /** Slots to fill with uv_grid_512.jpg. */
  slots: string[]
  warp?: boolean
}

const cases: Case[] = [
  // The compositor alone: every slot keeps its contents.
  { name: 'smart-objects-as-is', template: (f) => f.design, slots: [] },
  // No transform, perspective, and warp + perspective.
  { name: 'smart-objects-3-slots', template: (f) => f.design, slots: ['default', 'back-of-shirt', 'front-warped-artwork'], warp: true },
  // 10 smart objects: warps and quilt warps, with and without perspective and bounding-box changes.
  { name: 'smart-objects-10-slots', template: (f) => f.designAll, slots: DESIGN_ALL_SLOTS, warp: true },
  // A 512 px image scaled into a 32 px document.
  { name: 'display-color-psd', template: (f) => f.displayColor, slots: ['uvg'] },
  { name: 'display-color-psb', template: (f) => f.displayColorPsb, slots: ['uvg'] },
]

describe('golden: corpus templates against the composite Photoshop saved', () => {
  for (const c of cases) {
    test(c.name, async (t) => {
      const templatePath = c.template(f)
      const expected = readStoredComposite(templatePath)
      assert.ok(expected && !isPlaceholder(expected), 'the template has a real stored composite')
      const slots = Object.fromEntries(c.slots.map((name) => [name, { artworkPath: f.uvGrid }]))
      const r = await render({ templatePath, slots })
      const mismatch = assertGolden(c.name, r, expected, { warp: c.warp })
      t.diagnostic(`${mismatch.toFixed(4)}% of pixels differ`)
    })
  }
})
