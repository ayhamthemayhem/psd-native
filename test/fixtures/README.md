# Test fixtures

Stored with git LFS (see `.gitattributes`). Templates and artwork are provided by the
spec owner; each template needs a `<name>.expected.png` exported from Photoshop with the
smart object replaced by the named artwork (File → Export → PNG, 100%).

`fixtures.json` maps template + artwork + fit mode to its expected file.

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
