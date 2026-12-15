# Blockers

Problems that stopped a work-plan step, what was tried, and the options.

## Step 2: spec fixtures missing (partly blocking)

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

**Ready for the fixtures.** `test/fixtures/fixtures.json` lists the spec's cases and
`node test/golden/fixtures.mjs` runs them through `psd_cli` (0.5% limit, 1.5% for warp cases,
`actual` and `diff` PNGs to `test/output/golden/` on failure); missing fixtures show as skipped.
The runner was checked on stand-in fixtures (a pass, a wrong-artwork failure, an expected-error
case).

**Options.**

1. Provide the fixtures (templates, `art-*.png`, `*.expected.png`) and adjust the artwork/fit per
   case in `fixtures.json`; then run `node test/golden/fixtures.mjs`. *(Recommended; the step-2
   check is one command once they're in.)*
2. Accept the corpus results above as step 2's check and continue; the fixture runner joins the
   step 5 golden tests and runs as soon as the files land.
