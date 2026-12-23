# Proposed API changes

Changes to the public TypeScript API are proposed here instead of being made directly. Nothing
below is implemented in the public API.

## 1. Slots in templates that don't use the `@design` naming

**Why.** The first real templates tested (12 production frame mockups, see
`docs/photoshopapi-notes.md`, "Real mockups against Photoshop's own renders") name the design layer
"Change Poster" (one uses "Rectangle 1"). They fail with `no_design_slot`. Bought mockup packs
use names like these too, and the batch script these templates were made for finds the layer with a
name pattern.

**Options.**

1. No API change: rename the layer to `@design` in each template once. Fine for a small set of
   templates you own. *(Recommended for now.)*
2. An optional mapping from slot name to layer path, on both calls:

   ```ts
   export function inspect(templatePath: string, opts?: { maxBytes?: number; maxEdge?: number;
     slotLayers?: Record<string, string> }): Promise<InspectResult>
   export interface RenderRequest {
     templatePath: string
     slots: Record<string, SlotInput>
     hideLayers?: string[]
     slotLayers?: Record<string, string>   // e.g. { default: 'Change Poster' }; a layer path or name
   }
   ```

   A named layer that isn't an embedded smart object rejects with `slot_not_found`. The core
   already has this for one slot (`RenderRequest::slot_layer`, used by `psd_cli --slot-layer`).

## 2. Artwork as decoded pixels (bulk renders)

**Why.** In a bulk run each artwork goes into many templates (12 per artwork in the run above).
Decoding the artwork is about 95% of a render: replace ≈ 390 ms of ≈ 415 ms for 65–200 MP JPEGs.
With only `artworkPath`, every template decodes the same file again.

**Proposal.** `SlotInput` takes either a path or raw RGBA:

```ts
export interface SlotInput {
  artworkPath?: string
  artwork?: { data: Uint8Array; width: number; height: number }   // RGBA, straight alpha, sRGB
  fit?: FitMode
  background?: readonly [number, number, number, number]
}
```

Exactly one of `artworkPath` / `artwork` is required (a `TypeError` otherwise, like other invalid
arguments). The caller
decodes once (sharp, or a previous render) and passes the same pixels to every template. An
alternative with no API change is an internal decoded-artwork cache keyed by path + mtime, with a
memory cap.

## 3. Artwork limits separate from template limits

**Why.** Print-resolution artwork is routinely larger than the template. In the collection these
mockups were made for (990 JPEGs, mean 80 MP, largest 11,880 × 16,820 = 200 MP), 195 have a
longest edge over the 10,000 px `maxEdge` default, which also applies to artwork. Raising `maxEdge`
per call also lifts the template limit.

Since step 6 the artwork is decoded in strips and resampled as it streams, so its memory no longer
grows with its size (JPEG and PNG; WebP keeps one 8-bit copy, and EXIF-rotated artwork is still
decoded whole): a 10,000 × 10,000 PNG used 3.3 GB
before and 186 MB of process RSS now, a real 65 MP JPEG 2.3 GB before and 186 MB now (see
`photoshopapi-notes.md`, "Artwork decoding"). What a large artwork costs now is decode time
(about 4.5 ms per megapixel for JPEG on an M5 Pro), not memory.

**Proposal.** Add `maxArtworkPixels` (default 250 MP) to the `opts` of `render`, and stop applying
`maxEdge` / `maxBytes` to artwork, so print files go through without lifting the template limits.
The pixel cap stays as a bound on decode time and on WebP's buffer.

The large "canvas" templates in the same set (750–950 MB PSDs) exceed the 500 MiB `maxBytes` default;
that is what `opts.maxBytes` is for, so no change is proposed there.
