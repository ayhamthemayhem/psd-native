// Golden tests on the spec fixtures: render each case in fixtures.json through render() and compare
// it with Photoshop's export (pixelmatch threshold 0.1; pass at <= 0.5% of pixels, 1.5% for warp
// cases). On failure, writes <case>.actual.png and <case>.diff.png to test/output/golden/.
//
// A case whose files aren't there is skipped, not failed. PSD_FIXTURES_DIR points at another folder
// with the same layout (fixtures.json plus the files it names).
import assert from 'node:assert/strict'
import { existsSync, readFileSync } from 'node:fs'
import { join, resolve } from 'node:path'
import { describe, test } from 'node:test'
import { fileURLToPath } from 'node:url'

import { PsdError, render } from '../../dist/index.js'
import type { FitMode, PsdErrorCode, TemplateWarning } from '../../dist/index.js'
import { readPng } from './compare.mjs'
import { assertGolden } from './golden.ts'

interface FixtureCase {
  name: string
  template: string
  slots?: Record<string, { artwork: string; fit?: FitMode; background?: [number, number, number, number] }>
  hideLayers?: string[]
  expected?: string
  warp?: boolean
  expectError?: PsdErrorCode | null
  expectWarnings?: Array<TemplateWarning['code']>
}

const dir = resolve(process.env.PSD_FIXTURES_DIR ?? fileURLToPath(new URL('../fixtures/', import.meta.url)))
const manifest = JSON.parse(readFileSync(join(dir, 'fixtures.json'), 'utf8')) as { cases: FixtureCase[] }
const fixture = (file: string) => join(dir, file)

describe(`golden: spec fixtures (${dir})`, () => {
  for (const c of manifest.cases) {
    const needed = [c.template, c.expected, ...Object.values(c.slots ?? {}).map((s) => s.artwork)].filter((p): p is string => !!p)
    const missing = needed.filter((p) => !existsSync(fixture(p)))
    test(c.name, { skip: missing.length > 0 && `missing ${missing.join(', ')}` }, async () => {
      const slots = Object.fromEntries(
        Object.entries(c.slots ?? {}).map(([name, s]) => [name, { artworkPath: fixture(s.artwork), fit: s.fit, background: s.background }]),
      )
      const rendering = render({ templatePath: fixture(c.template), slots, hideLayers: c.hideLayers })
      if (c.expectError) {
        await assert.rejects(rendering, (e) => e instanceof PsdError && e.code === c.expectError)
        return
      }
      const r = await rendering
      const codes = new Set(r.warnings.map((w) => w.code))
      for (const w of c.expectWarnings ?? []) assert.ok(codes.has(w), `warning ${w} expected, got ${[...codes].join(', ') || 'none'}`)
      assert.ok(c.expected, 'the case names an expected image')
      assertGolden(c.name, r, readPng(fixture(c.expected)), { warp: c.warp })
    })
  }
})
