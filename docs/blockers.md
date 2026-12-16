# Blockers

Problems that stopped a work-plan step, what was tried, and the options.

## Step 2: spec fixtures missing (partly blocking; real templates tested instead)

**What's blocked.** Step 2 is done when "the core tests pass and the golden threshold passes for
flat-poster, masks-opacity and tshirt-shading". Those templates, the artwork and their
Photoshop exports (`*.expected.png`) are to be provided by the spec owner and aren't in
`test/fixtures/` yet, so that check can't run.

**What was done instead.** Photoshop's own output is in every PSD saved with "Maximize
compatibility": the stored composite. The core was checked against it on two public corpora
(details and numbers in `docs/photoshopapi-notes.md`, "Step 2 results"):

- PhotoshopAPI's `PhotoshopTest/documents` (71 files, BSD-3) and psd-tools' test files (655 files,
  MIT). 51 and 222 pass at ≤ 0.5%. Everything that fails is understood: mostly layer effects and
  adjustment layers (out of v1 scope; warned about), plus one known compositing gap ("fill-scaled"
  special blend modes).
- The replacement path: every smart object re-rendered from its own content through the core's
  warp renderer (`--self-replace`), and an end-to-end `@design` render on a template derived from
  `smart_objects_transformed.psd` (11 transformed and warped instances): 0.003% mismatch.

This covers what the three fixtures test (an unwarped smart object, masks/opacity/hidden layers,
multiply/screen shading with clipping), but not with the spec owner's own templates.

**Update: the spec owner's real mockups.** In place of the fixtures, the spec owner pointed to their
production set: 12 frame mockups (perspective smart object in multiply over a photo) with the
WebP renders Photoshop made from them in bulk. Rendered with the same artwork and fit, 36 renders
compared over the whole image (`docs/photoshopapi-notes.md`, "Real mockups against Photoshop's own
renders"):

- Every template as is (stored pixels): 0%.
- With artwork: 14/36 pass at ≤ 0.5%; flat artwork passes, detailed artwork fails at 0.53–5.5%
  (median 1.46%). Side by side the renders are the same: same position to ≤ 0.5 px, same detail.
  The references are lossy (WebP q90, about a third of the remaining error on its own), so the
  0.5% threshold, written for lossless `*.expected.png` exports, is stricter here than it would be
  on the spec fixtures.
- This run found and fixed three real differences from Photoshop: perspective geometry (quirk
  13), artwork placement rounding, and softer warp sampling.

The files are the owner's and private, so they aren't in the repository; neither is the scratch
script that ran the comparison (it is tied to that folder layout).

**Ready for the fixtures.** `test/fixtures/fixtures.json` lists the spec's cases and
`test/golden/fixtures.test.ts` (part of `npm test` since step 5) renders them through `render()`
(0.5% limit, 1.5% for warp cases, `actual` and `diff` PNGs to `test/output/golden/` on failure);
missing fixtures show as skipped. Until step 5 the same runner used `psd_cli`; it was checked on
stand-in fixtures (a pass, a wrong-artwork failure, an expected-error case).

**Options.**

1. Accept the corpus and real-mockup results as step 2's check and continue to step 3. The fixture
   runner joins the step 5 golden tests and runs as soon as any fixtures land. *(Recommended: the
   corpora cover the three fixtures' features, and the real templates check the owner's actual
   workflow end to end.)*
2. Make lossless fixtures from the real templates: in Photoshop, export 2–3 of the batch renders
   as PNG (same artwork), keep them outside the repo, and point
   `PSD_FIXTURES_DIR=<dir> node --test test/golden/fixtures.test.ts` at them. This gives a strict golden check on
   the owner's own templates.
3. Provide the spec's fixtures (templates, `art-*.png`, `*.expected.png`) and adjust the
   artwork/fit per case in `fixtures.json`; then run `npm test`.

## Steps 4 to 6: spec fixtures still missing (not blocking)

The unit tests build stand-ins at test time (`test/helpers/fixtures.ts`): Photoshop-made files
from the PhotoshopAPI submodule's corpus, some with layers renamed to `@design` names (same-length
byte edits), plus small ag-psd files for cases the corpus lacks (two slots with one in a group, an
`@hide` layer, a hidden layer, adjustment layer, dissolve, linked smart object, flattened
document) and artwork made with sharp. Every `inspect()` and `render()` warning and error code is
covered this way. When the spec fixtures land, add them to the same tests.

Step 6's load and memory tests (20 parallel renders, 200 sequential renders) name `flat-poster.psd`;
they use a generated stand-in of poster size instead (1200x1600, one 1000x1400 slot, a multiply
shading layer and a frame: about 100 ms per render). Swap in the real file when it lands.

**Step 5's done check ("every golden test passes on macOS")** runs on what exists:

- `test/golden/corpus.test.ts`, 5 cases, all pass. Corpus templates rendered through `render()`
  against the composite Photoshop saved in each file. With each slot filled with the image its
  smart object embeds (`uv_grid_512.jpg`), our replace path (fit, transform, warp) has to
  reproduce Photoshop's own rendering of it. 10 smart objects (none, perspective, warp, quilt warp,
  with and without bounding-box changes): 0.0031% of pixels differ; as-is: 0%; a 512 px image
  into a 32 px PSD and PSB: 0%.
- `test/golden/fixtures.test.ts`, the 10 spec cases: **skipped**, the files don't exist yet.

So the spec's golden check is ready but has not run on its own fixtures. The step 2 real-mockup
comparison (14/36 at the strict threshold against lossy WebP references) is still the only check on
the owner's own templates.

## Step 9: done check run on real templates (not blocking)

The check is `node tools/render-cli.ts test/fixtures/tshirt-shading.psd test/fixtures/art-square.png
out.webp` (correct, under 5 s). Those two files are still missing, so it ran on the spec owner's 6
landscape production mockups instead (`docs/photoshopapi-notes.md`, "Integration helpers (step 9)"):
0.56–0.59 s per run, 0.001–0.15% of pixels differing from Photoshop's own renders. Re-run the exact
command when the fixtures land.
