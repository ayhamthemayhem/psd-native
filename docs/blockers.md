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
`node test/golden/fixtures.mjs` runs them through `psd_cli` (0.5% limit, 1.5% for warp cases,
`actual` and `diff` PNGs to `test/output/golden/` on failure); missing fixtures show as skipped.
The runner was checked on stand-in fixtures (a pass, a wrong-artwork failure, an expected-error
case).

**Options.**

1. Accept the corpus and real-mockup results as step 2's check and continue to step 3. The fixture
   runner joins the step 5 golden tests and runs as soon as any fixtures land. *(Recommended: the
   corpora cover the three fixtures' features, and the real templates check the owner's actual
   workflow end to end.)*
2. Make lossless fixtures from the real templates: in Photoshop, export 2–3 of the batch renders
   as PNG (same artwork), keep them outside the repo, and point
   `node test/golden/fixtures.mjs --fixtures <dir>` at them. This gives a strict golden check on
   the owner's own templates.
3. Provide the spec's fixtures (templates, `art-*.png`, `*.expected.png`) and adjust the
   artwork/fit per case in `fixtures.json`; then run `node test/golden/fixtures.mjs`.

## Steps 4 and 5: spec fixtures still missing (not blocking)

The unit tests build stand-ins at test time (`test/unit/helpers/fixtures.ts`): Photoshop-made
files from the PhotoshopAPI submodule's corpus, some with layers renamed to `@design` names
(same-length byte edits), plus small ag-psd files for cases the corpus lacks (adjustment layer,
dissolve, linked smart object, flattened document). Every `inspect()` warning and error case is
covered this way. When the spec fixtures land, add them to the same tests.
