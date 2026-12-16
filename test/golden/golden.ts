// Shared by the golden tests: compare a render() result with a reference image at the spec's
// thresholds, and on failure write <name>.actual.png and <name>.diff.png to test/output/golden/.
import assert from 'node:assert/strict'
import { fileURLToPath } from 'node:url'
import { join } from 'node:path'

import type { RenderResult } from '../../dist/index.js'
import { compareImages, MAX_MISMATCH_PERCENT, writePng } from './compare.mjs'
import type { Image } from './compare.mjs'

/** Warp cases may differ on 1.5% of pixels instead of 0.5% (warp interpolation differs slightly). */
export const WARP_MAX_MISMATCH_PERCENT = 1.5

export const OUTPUT_DIR = fileURLToPath(new URL('../output/golden/', import.meta.url))

export function asImage(r: RenderResult): Image {
  return { width: r.width, height: r.height, data: r.data }
}

/** Asserts `actual` is within the golden threshold of `expected`. Returns the mismatch in percent. */
export function assertGolden(name: string, actual: RenderResult, expected: Image, { warp = false } = {}): number {
  const limit = warp ? WARP_MAX_MISMATCH_PERCENT : MAX_MISMATCH_PERCENT
  const cmp = compareImages(asImage(actual), expected)
  const ok = !cmp.sizeMismatch && cmp.mismatchPercent <= limit
  if (!ok) {
    writePng(join(OUTPUT_DIR, `${name}.actual.png`), asImage(actual))
    if (cmp.diff) writePng(join(OUTPUT_DIR, `${name}.diff.png`), cmp.diff)
  }
  assert.ok(
    ok,
    cmp.sizeMismatch
      ? `${name}: rendered ${actual.width}x${actual.height}, expected ${expected.width}x${expected.height}`
      : `${name}: ${cmp.mismatchPercent.toFixed(3)}% of pixels differ (max ${limit}%). See ${OUTPUT_DIR}`,
  )
  return cmp.mismatchPercent
}
