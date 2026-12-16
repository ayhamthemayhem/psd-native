# Test fixtures

Stored with git LFS (see `.gitattributes`). Templates and artwork are provided by the
spec owner; each template needs a `<name>.expected.png` exported from Photoshop with the
smart object replaced by the named artwork (File → Export → PNG, 100%).

`fixtures.json` maps template + artwork + fit mode to its expected file. Each case:

```json
{
  "name": "two-slots",
  "template": "two-slots.psb",
  "slots": { "front": { "artwork": "art-square.png", "fit": "cover" }, "back": { "artwork": "art-wide.png" } },
  "expected": "two-slots.expected.png",
  "warp": false,
  "hideLayers": [],
  "expectWarnings": [],
  "expectError": null
}
```

`fit` defaults to `cover`. `warp: true` allows 1.5% of pixels to differ instead of 0.5%. A case with
`expectError` passes when the render fails with that `PsdErrorCode`; `expectWarnings` lists warning
codes that must appear. The cases in `fixtures.json` are a first guess: **edit each case's artwork
and fit to match what was used for the Photoshop export.**

`npm test` runs them through `render()` (`test/golden/fixtures.test.ts`); cases whose files are
missing are reported as skipped. `PSD_FIXTURES_DIR=<dir>` points the runner at another folder with
the same layout.

## Needed

| File | Tests | Present |
| --- | --- | --- |
| `flat-poster.psd` | One smart object, no warp, normal blend | no |
| `perspective-box.psd` | Smart object with a perspective transform | no |
| `mug-warp.psd` | Smart object with a warp (mesh or arc) | no |
| `tshirt-shading.psd` | Multiply + screen shading layers over the design, clipping mask | no |
| `two-slots.psb` | `@design:front` and `@design:back`, PSB format | no |
| `masks-opacity.psd` | Pixel masks, 50% opacity layer, hidden layer, `@hide` layer | no |
| `16bit.psd` | 16-bit document | no |
| `effects.psd` | Drop shadow + adjustment layer (expects warnings) | no |
| `linked-so.psd` | Smart object linked to an external file (expects `smart_object_linked`) | no |
| `not-a-psd.psd` | A renamed JPEG (expects `not_a_psd`) | no |
| `art-square.png`, `art-wide.png`, `art-transparent.png` | Artwork with known shapes and colours | no |

Each `*.expected.png` is the template rendered by Photoshop with its `@design` smart
object(s) replaced by the artwork named in `fixtures.json`.

Until these land, `test/unit` builds stand-ins at test time from the PhotoshopAPI submodule's
corpus and ag-psd (`test/helpers/fixtures.ts`), and `test/golden/corpus.test.ts` checks
`render()` against the composites Photoshop saved in corpus files.
