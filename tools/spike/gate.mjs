// Step 1 gate: does PhotoshopAPI keep transforms and warps when a smart object is replaced?
//
// For every smart object layer in PhotoshopAPI's smart_objects_transformed.psd (made in Photoshop,
// with per-layer Photoshop exports in reference/), this:
//   1. extracts the layer's original content,
//   2. replaces the smart object with that content (a real replace() round trip),
//   3. renders the layer onto a document-sized canvas,
//   4. diffs it against Photoshop's export with pixelmatch (threshold 0.1, as in the golden tests).
// It also diffs the render without a replace, as a baseline for the warp engine itself.
//
//   node tools/spike/gate.mjs [path/to/psd_cli] [outdir]

import { execFileSync } from 'node:child_process'
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { PNG } from 'pngjs'
import pixelmatch from 'pixelmatch'

const cli = process.argv[2] ?? 'build-spike/psd_cli'
const out = process.argv[3] ?? 'test/output/gate'
mkdirSync(out, { recursive: true })

const dir = 'deps/PhotoshopAPI/PhotoshopTest/documents/SmartObjects'
const psd = join(dir, 'smart_objects_transformed.psd')
const layers = [
  'control',
  'rotation',
  'perspective_transform',
  'simple_warp/no_bbox_change',
  'simple_warp/bbox_change',
  'simple_warp/no_bbox_change_perspective_warp',
  'simple_warp/bbox_change_perspective_warp',
  'quilt_warp/no_bbox_change',
  'quilt_warp/bbox_change',
  'quilt_warp/no_bbox_change_perspective_transform',
  'quilt_warp/bbox_change_perspective_transform',
]

const run = (args) => execFileSync(cli, args, { encoding: 'utf8' })

function diff(actualPath, expectedPath, diffPath) {
  const a = PNG.sync.read(readFileSync(actualPath))
  const e = PNG.sync.read(readFileSync(expectedPath))
  if (a.width !== e.width || a.height !== e.height) throw new Error(`size mismatch ${actualPath}`)
  const d = new PNG({ width: a.width, height: a.height })
  const bad = pixelmatch(a.data, e.data, d.data, a.width, a.height, { threshold: 0.1 })
  writeFileSync(diffPath, PNG.sync.write(d))
  // Only count pixels covered by either image, so the percentage isn't diluted by empty canvas.
  let covered = 0
  for (let i = 3; i < a.data.length; i += 4) if (a.data[i] > 0 || e.data[i] > 0) covered++
  return { bad, covered, pctOfCovered: (100 * bad) / covered, pctOfImage: (100 * bad) / (a.width * a.height) }
}

const rows = []
for (const layer of layers) {
  const slug = layer.replace(/\//g, '__')
  const orig = join(out, `${slug}.original.png`)
  const base = join(out, `${slug}.render.png`)
  const repl = join(out, `${slug}.replaced.png`)
  run(['extract', psd, layer, orig, '--original'])
  run(['extract', psd, layer, base, '--canvas'])
  run(['replace', psd, orig, repl, layer, '--canvas'])
  const ref = join(dir, 'reference', `${layer}.png`)
  const b = diff(base, ref, join(out, `${slug}.render.diff.png`))
  const r = diff(repl, ref, join(out, `${slug}.replaced.diff.png`))
  rows.push({ layer, covered: r.covered, render_pct: b.pctOfCovered.toFixed(2), replaced_pct: r.pctOfCovered.toFixed(2), replaced_pct_image: r.pctOfImage.toFixed(2) })
}
console.table(rows)
