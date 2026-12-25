# @auxiox/psd-node

[![npm version](https://img.shields.io/npm/v/@auxiox/psd-node.svg)](https://www.npmjs.com/package/@auxiox/psd-node)
[![license: MIT](https://img.shields.io/npm/l/@auxiox/psd-node.svg)](#license)
[![node](https://img.shields.io/node/v/@auxiox/psd-node.svg)](#install)

Render, edit and create Photoshop documents in Node.js, without Photoshop.

`@auxiox/psd-node` reads PSD and PSB files, composites their layers following Photoshop's rules
(blend modes, masks, clipping, groups) and gives you the pixels. It can also swap the contents of
smart objects for your own images, following the smart object's transform, perspective and warp, so
one document can be rendered again and again with different pictures in it. And it can edit: change,
add, move and remove layers, then save a PSD that keeps everything else in the file.

It is a Node-API addon over the C++ library [PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI),
with prebuilt binaries: nothing to compile and no system libraries to install. The pixels come back
as raw RGBA, ready for [sharp](https://sharp.pixelplumbing.com) or any other image library.

```ts
import { render } from '@auxiox/psd-node'
import sharp from 'sharp'

const image = await render({ templatePath: 'poster.psd', slots: {} })

await sharp(image.data, { raw: { width: image.width, height: image.height, channels: 4 } })
  .png()
  .toFile('poster.png')
```

## Features

- **Composite PSD and PSB files** (RGB, 8, 16 or 32 bits per channel) into 8-bit RGBA.
- **Layer compositing modelled on Photoshop's**: every blend mode except dissolve, pixel and vector
  masks (with feather and density), clipping masks, layer and fill opacity, groups (pass-through and
  isolated), artboards, shape and fill layers. The test suite compares renders of sample documents
  with the composites Photoshop saved in them, and allows at most 0.5% of pixels to differ (1.5% with
  warps). Documents that use something under [Limitations](#limitations) can differ more.
- **Replace smart object contents** with PNG, JPEG or WebP images, fitted to the smart object's
  canvas and placed with its scale, rotation, perspective and warp (custom warps included).
- **Hide layers** for a single render, by path or by naming convention.
- **Edit and create documents**: layer names, opacity, fill, visibility, blend modes, clipping and
  position; new image layers and groups; reordering and removing. Saving rewrites only what you
  changed, so text, effects, adjustment layers, vector shapes, guides and metadata stay editable in
  Photoshop.
- **Inspect documents**: size, bit depth, replaceable smart objects, and warnings for unsupported
  features such as layer effects and adjustment layers.
- **Async and non-blocking**: work runs on libuv's thread pool; every call returns a Promise.
- **Careful with files you didn't make**: file size and dimensions are checked before pixels are
  decoded, the parser has been fuzzed under AddressSanitizer, and problems with a file reject with
  a `PsdError` that has a stable `code`.
- **TypeScript types** included. ES module; `require()` works too.

## Contents

[Install](#install) · [Examples](#examples) · [API](#api) · [Errors](#errors) ·
[Warnings](#warnings) · [Preparing documents](#preparing-documents) ·
[Running in production](#running-in-production) · [Performance](#performance) ·
[Limitations](#limitations) · [License](#license)

## Install

```sh
npm install @auxiox/psd-node
```

Requires **Node.js 24 or later** on one of these platforms. The package carries prebuilt binaries
(Node-API 9, so one binary serves every later Node version); installing never compiles anything.

| Platform | Supported | Requirements |
| --- | --- | --- |
| macOS, Apple Silicon (`darwin-arm64`) | ✅ | macOS 15 or later |
| Linux x64, glibc (`linux-x64`) | ✅ | glibc 2.35 or later (Debian 12+, Ubuntu 22.04+) and a CPU with AVX2 (Intel Haswell, AMD Excavator, or later) |
| Linux arm64, Alpine (musl), Intel Macs | ❌ | Installs, but importing throws an error that names the supported platforms |
| Windows | ❌ | npm refuses to install it |

## Examples

The examples use [sharp](https://sharp.pixelplumbing.com) to encode the RGBA pixels; any encoder
that takes raw RGBA works.

```ts
import sharp from 'sharp'

/** Encode a render's pixels; the format follows the file extension. */
const save = (image: { data: Buffer; width: number; height: number }, file: string) =>
  sharp(image.data, { raw: { width: image.width, height: image.height, channels: 4 } }).toFile(file)
```

### Export a PSD as PNG, WebP or JPEG

Render with no `slots` to composite the document as it is.

```ts
const image = await render({ templatePath: 'artwork.psb', slots: {} })
await save(image, 'artwork.webp')
```

### Make a thumbnail

```ts
const image = await render({ templatePath: 'artwork.psd', slots: {} })
await sharp(image.data, { raw: { width: image.width, height: image.height, channels: 4 } })
  .resize({ width: 400, height: 400, fit: 'inside' })
  .jpeg({ quality: 80 })
  .toFile('artwork-thumb.jpg')
```

### Inspect a document

```ts
const info = await inspect('layout.psd')
console.log(`${info.width}×${info.height}, ${info.bitDepth}-bit`)
for (const slot of info.slots) console.log(`replaceable: ${slot.name} (${slot.width}×${slot.height})`)
for (const w of info.warnings) console.log(`${w.layerPath}: ${w.message}`)
```

### Leave layers out

`hideLayers` takes layer paths (group names and the layer name, joined with `/`). Hiding a group hides
everything in it.

```ts
// The same document with and without its watermark and background.
await save(await render({ templatePath: 'cover.psd', slots: {} }), 'cover-proof.png')
await save(await render({ templatePath: 'cover.psd', slots: {}, hideLayers: ['Watermark', 'Background'] }), 'cover-clean.png')
```

### Replace a smart object's image

Name the smart object `@design` in Photoshop (see [Preparing documents](#preparing-documents)); its
slot is then called `default`.

```ts
// A framed-photo layout: put a new photo in the frame, keeping its perspective.
const image = await render({
  templatePath: 'frame-on-wall.psd',
  slots: { default: { artworkPath: 'photos/beach.jpg' } },
})
await save(image, 'beach-on-wall.png')
```

### Fill several smart objects at once

Smart objects named `@design:front` and `@design:back` are the slots `front` and `back`.

```ts
const image = await render({
  templatePath: 'book-cover.psd',
  slots: {
    front: { artworkPath: 'covers/front.png' },
    back: { artworkPath: 'covers/back.png', fit: 'contain', background: [255, 255, 255, 255] },
  },
})
```

### Render one document with many images

For example, to make mockups: here a t-shirt document is rendered with every image in a folder, at
most two at a time.

```ts
import { readdir } from 'node:fs/promises'

const designs = (await readdir('designs')).filter((f) => /\.(png|jpe?g|webp)$/i.test(f))
const queue = [...designs]

async function worker() {
  for (let file = queue.shift(); file; file = queue.shift()) {
    const mockup = await render({
      templatePath: 'templates/tshirt.psd',
      slots: { default: { artworkPath: `designs/${file}` } },
    })
    await sharp(mockup.data, { raw: { width: mockup.width, height: mockup.height, channels: 4 } })
      .resize({ width: 2000, height: 2000, fit: 'inside' })
      .webp({ quality: 85 })
      .toFile(`mockups/${file.replace(/\.\w+$/, '.webp')}`)
  }
}

await Promise.all([worker(), worker()])
```

### Edit a document and save it

```ts
import { openPsd } from '@auxiox/psd-node'

const doc = await openPsd('poster.psd')

doc.layer('Header/Logo').set({ opacity: 0.8, blendMode: 'multiply' })
doc.layer('Draft notes').remove()
await doc.addImage({ path: 'photo.png', name: 'Photo', x: 100, y: 80 })

await doc.save('poster-final.psd')
```

### Create a document, with drawn shapes

`addImage` takes pixels as well as files, so anything that can draw RGBA can fill a layer. Here sharp
draws an SVG (the layer holds pixels: the shape isn't an editable vector in Photoshop).

```ts
import { createPsd } from '@auxiox/psd-node'

const doc = createPsd({ width: 800, height: 600 })
const badge = Buffer.from(
  '<svg width="300" height="120"><rect width="300" height="120" rx="16" fill="#ff3366"/></svg>',
)
const { data, info } = await sharp(badge).ensureAlpha().raw().toBuffer({ resolveWithObject: true })

const group = doc.addGroup({ name: 'Badges' })
await doc.addImage({ data, width: info.width, height: info.height, name: 'Badge', x: 40, y: 40, parent: group })
await doc.save('badges.psd')
```

### Handle bad files

```ts
import { PsdError } from '@auxiox/psd-node'

async function preview(path: string) {
  try {
    return { image: await render({ templatePath: path, slots: {} }) }
  } catch (err) {
    if (err instanceof PsdError && err.code !== 'internal') {
      // A problem with this file (not a PSD, CMYK, too large, ...): retrying won't help.
      return { error: err.code, message: err.message }
    }
    throw err
  }
}
```

## API

```ts
import { inspect, render, openPsd, createPsd, version, PsdError } from '@auxiox/psd-node'
```

`inspect` and `render` can be called concurrently from anywhere; each runs on libuv's thread pool.

### `inspect(templatePath, options?)`

Reads a document's size, its replaceable smart objects and the unsupported features it uses (see
[Warnings](#warnings)), without compositing anything. A document with no `@design` smart objects isn't
an error: `slots` is empty.

```ts
const info = await inspect('layout.psd')
// {
//   width: 3000, height: 3000, bitDepth: 8, colorMode: 'rgb',
//   slots: [{ name: 'default', layerPath: 'Frame/@design', width: 1800, height: 2400 }],
//   warnings: [{ code: 'layer_effects_ignored', layerPath: 'Logo', message: 'Layer effects (shadows, strokes, overlays...) aren\'t drawn.' }],
// }
```

`slots[].width` and `height` are the size of the smart object's own canvas: the shape an image
should have to fill it.

### `render(request, options?)`

```ts
const out = await render({
  templatePath: 'book-cover.psd',
  slots: {
    front: { artworkPath: 'covers/front.png' },                                   // fit: 'cover'
    back: { artworkPath: 'covers/back.webp', fit: 'contain', background: [255, 255, 255, 255] },
  },
  hideLayers: ['Guides/Bleed'],
})
// { width, height, channels: 4, data: Buffer, warnings, timings: { loadMs, replaceMs, compositeMs } }
```

- **`templatePath`**: the PSD or PSB file.
- **`slots`** maps slot names to images; `{}` renders the document as it is. A slot is a smart
  object named `@design` (slot `default`) or `@design:<name>` (slot `<name>`). Slots the request
  leaves out keep what the document has in them. Naming a slot the document doesn't have rejects
  with `slot_not_found`, or `no_design_slot` if it has none at all. Smart objects with the same slot
  name are all filled, and so are other instances of a slot's smart object (copies that share its
  contents), as in Photoshop.
- **`artworkPath`**: a PNG, JPEG or WebP file. The image is fitted to the smart object's canvas,
  then placed with the smart object's transform and warp. `fit` says how:
  - `cover` (default): fill the canvas, keep the aspect ratio, crop the overflow (centered);
  - `contain`: fit inside the canvas, keep the aspect ratio, fill the rest with `background`
    (RGBA, 0–255; default transparent);
  - `stretch`: fill the canvas exactly, ignoring the aspect ratio.
- **`hideLayers`**: layer paths to leave out of this render. They must match exactly; a path that
  matches no layer is ignored.

The result:

- **`data`** is 8-bit RGBA, straight (not premultiplied) alpha, `width × height × 4` bytes,
  row by row from the top left. It is the native buffer itself, not a copy, freed when the Buffer
  is garbage collected. Because it is memory owned by the addon, it can't be transferred to another
  thread (`postMessage(data.buffer, [data.buffer])` throws); post it without the transfer list to
  copy it. The colors are sRGB when the document and the images are; ICC profiles aren't applied
  (see [Limitations](#limitations)).
- **`warnings`** are like `inspect`'s, without those for layers in `hideLayers`.
- **`timings`** is how long loading the document, replacing the smart objects and compositing
  took, in milliseconds.

### `openPsd(path, options?)` and `createPsd(options)`

`openPsd` resolves to a `PsdDocument`; `options` are the [limits](#options). `createPsd` returns an
empty, transparent one: `{ width, height, bitDepth?: 8 | 16 | 32, format?: 'psd' | 'psb' }`. A document
that holds only a flattened image opens with it as a `Background` layer.

The whole file is held in memory while the document is in use.

**`PsdDocument`**

| | |
| --- | --- |
| `width`, `height`, `bitDepth`, `format` | Read-only. |
| `layers` | The top-level layers, top of the panel first. |
| `layer(path)` | The layer at a path such as `'Header/Logo'` (the topmost, if several match). Throws `layer_not_found`; `findLayer(path)` returns `undefined` instead. |
| `addImage(options)` | Promise of a new pixel layer, from `path` (PNG, JPEG, WebP) or from `data`, `width` and `height` (8-bit RGBA, straight alpha, sRGB), at its own size. |
| `addGroup(options?)` | A new, empty group. |
| `render()` | Draws the document as it is now; the result is like [`render()`](#renderrequest-options)'s. `@design` and `@hide` names have no special meaning here. |
| `save(path)` | Writes the document, replacing the file if there is one, and resolves to `{ warnings }`. |

`addImage` and `addGroup` also take the layer properties below, and `parent` (a group) and `index`
(0, the default, is the top).

**`Layer`**

| | |
| --- | --- |
| `name`, `opacity`, `fill` (0–1), `visible`, `clipped`, `locked`, `blendMode` | Read, assign, or change several at once with `set({ ... })`. Blend modes are named like `'multiply'` and `'color-dodge'`; groups also have `'pass-through'`. |
| `x`, `y` | The top left corner in document pixels. Can only be changed on pixel layers without a vector mask; a pixel mask moves along. |
| `type`, `width`, `height`, `path`, `parent`, `index`, `children` | Read-only. `type` is `'pixel'`, `'group'`, `'artboard'`, `'text'`, `'shape'`, `'fill'`, `'smart-object'` or `'adjustment'`. |
| `moveTo({ parent?, index? })` | Moves the layer; `parent: null` is the top level. |
| `remove()` | Removes the layer, and everything in it if it's a group. |

About saving:

- A document you didn't change is copied byte for byte. In one you did, only the changed layers are
  rewritten. Photoshop's thumbnail is dropped (Photoshop makes a new one when it saves).
- The merged preview other programs show is drawn again by this library, so it lacks what `render()`
  doesn't draw, such as layer effects; `warnings` lists that. The layers themselves keep it all, and
  Photoshop draws from the layers.
- The file is written under a temporary name and moved into place when it is complete.
- The format stays what it was: a PSB can't be saved as `.psd`, or the reverse.

### `version()`

```ts
version() // { addon: '0.2.0', photoshopApi: '0.9.1', napi: 9 }
```

This package's version, the PhotoshopAPI release it was built with, and the Node-API version it
needs.

### Options

`inspect` and `render` both take `{ maxBytes, maxEdge }`. They are checked against the file headers
before any pixel data is decoded, for the document and for every image placed in it:

| Option | Default | Rejects with `too_large` |
| --- | --- | --- |
| `maxBytes` | 500 MiB | a file larger than this |
| `maxEdge` | 10,000 px | an image wider or taller than this |

Inside a document, layers and masks are only drawn where they fall on the canvas, and a smart
object you replace is held to `maxEdge` too. The limits don't cap the memory PhotoshopAPI uses
while it reads a document's layers, though: a small, highly compressed file can declare very large
ones. Render files from users in a worker with a memory limit (see
[Running in production](#running-in-production)).

Large Photoshop documents can exceed 500 MiB (a 6000 × 4000 document with several smart objects is
often 750–950 MB). Raise `maxBytes` for files you trust:

```ts
await render(request, { maxBytes: 2 * 1024 ** 3 })
```

## Errors

Failures reject with a `PsdError` that has a `code` and, when one layer is to blame, its
`layerPath`. Invalid arguments (wrong types, empty paths, an unknown `fit`) reject with a
`TypeError` before any native code runs.

| `code` | Meaning |
| --- | --- |
| `file_not_found` | The document or an image file doesn't exist. |
| `not_a_psd` | The document isn't a PSD or PSB file. |
| `unsupported_color_mode` | The document isn't RGB (CMYK, grayscale, indexed, Lab, ...), or isn't 8, 16 or 32 bits per channel. |
| `too_large` | Over `maxBytes` or `maxEdge`, or the machine ran out of memory. |
| `no_design_slot` | `render` was asked to fill slots, but the document has no `@design` smart object; or the document has no layers at all (see [Limitations](#limitations)). |
| `slot_not_found` | `render` was asked to fill a slot the document doesn't have. |
| `artwork_invalid` | An image file can't be decoded (not PNG, JPEG or WebP; truncated; empty). |
| `smart_object_linked` | A `@design` smart object links to an external file; it must be embedded. |
| `layer_not_found` | The document has no such layer, or it was removed. |
| `unsupported_edit` | The document or layer can't be changed that way: moving a text layer, for example. |
| `write_failed` | `save` couldn't write the file. |
| `internal` | Anything else, including documents PhotoshopAPI can't parse ("Couldn't parse the template: ..."). |

## Warnings

Features a document uses that aren't rendered the way Photoshop would. `inspect` and `render` both
report them, for visible layers only; each has a `message` in plain language that's safe to show to
end users. They don't cover every difference: [Limitations](#limitations) lists the ones that come
without a warning.

| `code` | What happens |
| --- | --- |
| `layer_effects_ignored` | Drop shadows, strokes, glows, overlays, ... aren't drawn. |
| `adjustment_layer_skipped` | Adjustment layers (curves, levels, hue/saturation, ...) aren't applied; layers clipped to one are still drawn, inside its mask. Fill layers are drawn when Photoshop stored their pixels. |
| `text_layer_rasterized` | Text is drawn as Photoshop last saved it; fonts aren't rendered, so the text can't be changed. |
| `blend_mode_unsupported` | The layer is drawn with the normal blend mode instead (only *dissolve*). |
| `group_options_ignored` | Not currently emitted: group opacity, masks and blend modes are all supported. |

## Preparing documents

A layered RGB document needs no preparation to be rendered as it is. To make parts of it replaceable
or optional:

- **Name a replaceable smart object `@design`**, or `@design:front`, `@design:back`, ... for several
  in one document. The smart object must be **embedded** (Convert to Smart Object, or Place
  Embedded), not linked.
- **Give the smart object's canvas the shape of the images that will go in it.** Images are fitted
  to that canvas (`cover`, `contain` or `stretch`), then follow the smart object's transform: scale,
  rotation, perspective and warps, including custom warps.
- **Name layers `@hide...` to keep them out of every render**: guides, notes, a placeholder's label.
  Any layer or group whose name starts with `@hide` is skipped.
- **Flatten what isn't supported** (see [Limitations](#limitations)): to keep the look of a layer
  effect or an adjustment layer, rasterize or merge it into a pixel layer, for example a shadow as
  its own layer in multiply mode.
- **Check new documents with `inspect()`**: its slots show what can be replaced, and its warnings which
  layers use unsupported features. Then compare a first render with Photoshop.

## Running in production

### Render in a worker process

A crash (segmentation fault) inside PhotoshopAPI or an image decoder can't be caught: it takes the
whole Node process down. The addon has been tested against damaged and truncated files (fuzzing
under AddressSanitizer found two such crashes, both fixed) and turns every problem it can detect
into a `PsdError`, but no parser of a format as large as PSD can promise that for every file. So
when you render files from users:

- render in a queue worker or child process, **not in your HTTP server process**, and have the
  queue or a process manager restart it when it dies;
- if your job module is also imported by the web process (to dispatch jobs, for example), import
  `@auxiox/psd-node` lazily inside the job's handler, so only the worker loads it;
- treat a job whose worker died as failed for that file, and don't retry it forever.

Worker threads (`worker_threads`, Piscina) work too, and can be terminated mid-render; they share
the process, though, so a crash still takes everything down.

### Retries

A `PsdError` with any code other than `internal` fails the same way every time: report it instead
of retrying. Retry `internal` errors and your own storage or network errors.

### Threads and concurrency

`render` and `inspect` run on **libuv's thread pool**: 4 threads by default, shared with `fs`,
`crypto`, `zlib`, DNS lookups and sharp. A render holds one pool thread for its whole duration
(tenths of a second to seconds), so give the process a bigger pool and limit how many renders run
at once:

```sh
UV_THREADPOOL_SIZE=8 node worker.js   # read at startup; start with 2 concurrent renders
```

Each render also starts threads of its own. Fitting images, warping and compositing use up to 8 (or
the number of cores, if lower); set the `PSD_NODE_THREADS` environment variable before the first
render to change that. PhotoshopAPI adds its own while it reads the document: across every core on
macOS, compression threads on Linux. So a few renders at once can already keep every core busy.

### Memory

Memory grows with the document. The canvas alone takes width × height × 16 bytes (float RGBA: a
6000 × 4000 document needs 384 MB for it), plus the layers and smart objects being drawn. Images
placed in smart objects are decoded in strips, so their size barely matters (WebP and EXIF-rotated
JPEGs are decoded whole). Rendering a 1200 × 1600 document over and over, the
whole process peaks at about 190 MB on macOS and 290–375 MB on Linux. Nothing accumulates across
renders: memory levels off after the first few dozen, tested with hundreds of renders in a row. On macOS, judge memory by the physical footprint (Activity Monitor's
"Memory" column) rather than RSS, which also counts freed pages the system hasn't reclaimed yet.

On Linux the addon asks glibc to return freed memory after every render (`malloc_trim`), but glibc
still keeps some for each thread. Where memory is tight, start the process with fewer of these
pools:

```sh
MALLOC_ARENA_MAX=2 node worker.js   # read at startup; applies to the whole process
```

In our tests on 4-core servers, memory grew by 7–61 MB over 100–200 renders with this setting and by
68–153 MB without it, with renders taking about as long. The addon doesn't set it for you, because it affects
everything in the process.

For files from users, give the worker a memory limit (a container limit, for example) so that a
file asking for more memory than you planned for stops that worker, not the machine.

### Docker

Use a Debian-based image such as `node:24-bookworm-slim`. No extra packages are needed: the binary
only links glibc, libstdc++ and libgcc, and the image libraries are built in.

### Keep documents on local disk

`render` reads files. If your documents live in object storage, keep a local copy between jobs
(keyed by the object's ETag, so a replaced document is fetched again) and download to a temporary
file that you rename into place, so concurrent jobs never read half a file.

## Performance

Measured on an Apple M5 Pro: a 2000 × 1600 document with one smart object in perspective, blended in
multiply over a photo. A 9,600 × 6,800 px JPEG is placed in the smart object, and the result is
encoded to WebP with sharp.

| Step | Time |
| --- | --- |
| Load the document | 10 ms |
| Decode, fit and place the image in the smart object | 329 ms |
| Composite the document | 21 ms |
| Encode the WebP (sharp) | 132 ms |

Renders don't block the event loop: with 20 running at once, the test suite requires a 10 ms timer to
keep firing with no gap over 50 ms.

## Limitations

- **Not rendered:** layer effects (shadows, strokes, glows, overlays), adjustment layers, the
  dissolve blend mode. `inspect` reports each as a warning.
- **Blend modes with Fill below 100%:** color burn, color dodge, linear burn, linear dodge (add) and
  vivid light come out weaker than in Photoshop when the layer's Fill (not its Opacity) is reduced.
  There is no warning for this. Use Opacity instead where you can.
- **Text** is drawn as Photoshop last saved it; it can't be edited or re-rendered.
- **Documents with no layers at all**, only a flattened image, aren't supported yet: `inspect` and
  `render` reject them with `no_design_slot` or `internal`, depending on how the file was written. If
  the program that saved the file added an empty layer to it, the render is blank instead.
- **Smart objects** to replace must be embedded, not linked. Puppet Warp, Perspective Warp and other
  smart filters aren't applied to the new contents; smart objects you don't replace keep the pixels
  Photoshop saved.
- **Color:** RGB documents only, 8-bit output. ICC profiles are ignored, in documents and in the images
  placed in them: color values are treated as sRGB (linear light in 32-bit documents). For a document in
  Adobe RGB or Display P3, the output is still in that color space: convert it, or tag it with the
  profile, yourself. Convert images to the document's color space before placing them.
- **Some files can't be parsed**, among them some written by GIMP or very old software. They reject with
  `internal`.
- **Editing** doesn't cover text contents, vector shapes, layer effects, adjustment settings, masks or
  smart object contents yet: they are kept as they are. `render()`'s `slots` only affect that render.
- **Platforms:** macOS on Apple Silicon and Linux x64 with glibc (see [Install](#install)).

## License

[MIT](LICENSE) © Ayham Kteash.

The prebuilt binaries include [PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI) (BSD-3-Clause)
and the open-source libraries it builds on, among them OpenImageIO, OpenEXR, libtiff,
libjpeg-turbo, libpng, libwebp, zlib and zstd. Their licenses and copyright notices are in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), which ships with the package; keep it with the
binaries if you redistribute them.

Built on [PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI) by Emil Dohne.
