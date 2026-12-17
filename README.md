# @auxiox/psd-native

Renders product mockups from Photoshop templates in Node.js. Give it a PSD or PSB with a smart
object named `@design` and a piece of artwork; it puts the artwork in the smart object (with the
template's transform, perspective or warp), composites the document the way Photoshop does and
returns the pixels as RGBA. It is a Node-API addon over the C++ library
[PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI) (BSD-3-Clause); no Photoshop needed.

```ts
import { render } from '@auxiox/psd-native'
import sharp from 'sharp'

const out = await render({
  templatePath: '/cache/templates/tee-front.psd',
  slots: { default: { artworkPath: '/tmp/art.png', fit: 'contain' } },
})
await sharp(out.data, { raw: { width: out.width, height: out.height, channels: 4 } })
  .resize({ width: 2000, height: 2000, fit: 'inside' })
  .webp({ quality: 85 })
  .toFile('/tmp/tee-front.webp')
```

- [Install](#install) · [Platforms](#platforms) · [API](#api) · [Templates](#template-authoring-rules) ·
  [Command line](#trying-templates-from-the-command-line) ·
  [Threads and memory](#threads-memory-and-the-worker-process) · [Crashes](#crashes) ·
  [Adonis queue job](#in-an-adonis-queue-job) · [Production image](#production-docker-image)
- Maintainers: [Building](#building-from-source) · [Tests](#tests) · [Releases](#ci-and-releases) ·
  [Updating PhotoshopAPI](#updating-photoshopapi) · [Licences](#licences)

## Install

```sh
npm install @auxiox/psd-native
```

The package carries prebuilt binaries, so installing it never compiles C++. Node.js 24 or later
(Node-API 9; one binary works on every later Node version).

## Platforms

| Platform | Binary | Notes |
| --- | --- | --- |
| macOS 15 or later, Apple Silicon (`darwin-arm64`) | included | For development. Built and tested on GitHub's `macos-15` runner. |
| Linux x64, glibc (`linux-x64`) | included | Production. Built in `node:24-bookworm`; needs glibc 2.35 or newer (Debian 12+, Ubuntu 22.04+) and **a CPU with AVX2** (Intel Haswell / AMD Excavator, 2013 or later). |
| Linux arm64 | not built | Possible later (the Dockerfile takes `--build-arg PSD_PLATFORM=linux/arm64`), untested. |
| Alpine / musl, Windows, Intel Macs | not supported | |

## API

```ts
import { inspect, render, version, PsdError } from '@auxiox/psd-native'
```

All three functions are safe to call from any number of places at once. `inspect` and `render` run
on libuv's thread pool and never block the event loop.

### `inspect(templatePath, opts?)`

Reads a template's size, its `@design` slots and anything it can't draw faithfully. Use it when a
template is uploaded, to validate it and show the warnings to whoever made it.

```ts
const info = await inspect('/cache/templates/tee-front.psd')
// {
//   width: 3000, height: 3000, bitDepth: 8, colorMode: 'rgb',
//   slots: [{ name: 'default', layerPath: 'Shirt/@design', width: 1800, height: 2400 }],
//   warnings: [{ code: 'layer_effects_ignored', layerPath: 'Logo', message: 'Layer effects (shadows, strokes, overlays...) aren\'t drawn.' }],
// }
```

A template with no `@design` layer is not an error for `inspect` (`slots` is empty); `render`
rejects it.

### `render(request, opts?)`

```ts
const out = await render({
  templatePath: '/cache/templates/mug.psb',
  slots: {
    front: { artworkPath: '/tmp/art.png' },                                    // fit: 'cover'
    back: { artworkPath: '/tmp/logo.webp', fit: 'contain', background: [255, 255, 255, 255] },
  },
  hideLayers: ['Props/Spoon'],   // extra layers to leave out, by path
})
// out: { width, height, channels: 4, data: Buffer, warnings, timings: { loadMs, replaceMs, compositeMs } }
```

- **`slots`** is keyed by slot name: `default` for a layer named exactly `@design`, otherwise the
  part after `@design:`. Slots the request doesn't name keep what the template has in them. A name
  the template doesn't have rejects with `slot_not_found`.
- **Artwork** is PNG, JPEG or WebP. It is fitted to the smart object's own canvas (the size you see
  when you open the smart object in Photoshop), then placed with the template's transform and warp:
  - `cover` (default): fill the canvas, keep the aspect ratio, crop the overflow, centred.
  - `contain`: fit inside, keep the aspect ratio, fill the rest with `background` (RGBA 0–255,
    default transparent).
  - `stretch`: fill the canvas exactly, ignoring the aspect ratio.
- **`data`** is 8-bit RGBA, sRGB, straight (not premultiplied) alpha, `width × height × 4` bytes. It
  is the native buffer itself, not a copy; it is freed when the Buffer is garbage collected.
- **`warnings`** are the same kind as `inspect`'s.

### `version()`

`{ addon: '0.1.0', photoshopApi: '0.9.1', napi: 9 }`: this package, the PhotoshopAPI release it was
built with, and the Node-API version the binary needs.

### Limits

Both functions take `{ maxBytes, maxEdge }`, checked from file headers before any pixel data is
decoded. Defaults: **500 MB** file size and **10,000 px** for any template or artwork edge. Larger
files reject with `too_large`. Big Photoshop documents can pass 500 MB (6000×4000 mockups with
several smart objects are 750–950 MB): raise `maxBytes` for templates you trust.

### Errors

Rejections are `PsdError`s with a `code` and, when a layer is to blame, its `layerPath`. Bad
arguments (wrong types, empty paths, unknown fit) throw `TypeError` before any native code runs.

| `code` | Meaning |
| --- | --- |
| `file_not_found` | The template or artwork path doesn't exist. |
| `not_a_psd` | The template isn't a PSD or PSB file. |
| `unsupported_color_mode` | Not RGB (CMYK, grayscale, indexed, Lab...), or not 8, 16 or 32 bits per channel. |
| `too_large` | Over `maxBytes` / `maxEdge`, or the machine ran out of memory. |
| `no_design_slot` | `render`: the template has no `@design` smart object. |
| `slot_not_found` | `render`: the request names a slot the template doesn't have. |
| `artwork_invalid` | The artwork can't be decoded (not PNG/JPEG/WebP, truncated, empty). |
| `smart_object_linked` | A `@design` smart object links to an external file; it must be embedded. |
| `internal` | Anything else, including templates PhotoshopAPI can't parse ("Couldn't parse the template: ..."). |

```ts
try {
  await render(request)
} catch (err) {
  if (err instanceof PsdError && err.code === 'slot_not_found') { /* tell the user */ }
  throw err
}
```

### Warnings

| `code` | What happens |
| --- | --- |
| `layer_effects_ignored` | Drop shadows, strokes, glows, overlays... aren't drawn. |
| `adjustment_layer_skipped` | Adjustment layers (curves, levels, hue/saturation...) aren't applied. Fill layers are drawn when Photoshop stored their pixels. |
| `text_layer_rasterized` | Text is drawn as Photoshop last saved it; fonts aren't rendered, so the text can't be changed here. |
| `blend_mode_unsupported` | The layer is drawn with the normal blend mode (only *dissolve* is affected). |
| `group_options_ignored` | Never emitted: group opacity, masks and blend modes are supported. Kept for the API. |

Each warning has a `message` in plain language, safe to show to a store owner.

## Template authoring rules

- **Name the replaceable smart object `@design`.** For several on one template, name them
  `@design:front`, `@design:back`, ... The smart object must be **embedded** ("Convert to Smart
  Object" or Place Embedded), not linked.
- **Size the smart object's canvas to the artwork's shape.** Artwork is fitted to that canvas
  (`cover` / `contain` / `stretch`) and then follows the smart object's transform: scale, rotation,
  perspective and warps (including custom warps) are all rendered.
- **`@hide` layers are never drawn.** Any layer or group whose name starts with `@hide` (guides,
  notes, the placeholder's label) is left out. `hideLayers` in the request does the same per render.
- **RGB documents only**, 8, 16 or 32 bits per channel, PSD or PSB.
- **Supported:** pixel and vector masks (with feather and density), clipping masks, layer and fill
  opacity, groups (pass-through and isolated, with their opacity, masks and blend modes), artboards,
  every blend mode except dissolve, shape and fill layers, text as last saved.
- **Not supported** (reported as warnings, see above): layer effects, adjustment layers, re-rendering
  text, the dissolve blend mode. To keep their look, rasterise or merge them into pixel layers before
  uploading the template: for example a shadow as its own multiply layer.
- **Check every new template with `inspect()`** and look at its warnings and slots before using it.

Results were measured against the composites Photoshop stores in its files (golden tests, see
`docs/photoshopapi-notes.md` for the details and the known differences).

## Trying templates from the command line

`tools/render-cli.ts` renders one mockup from a checkout of this repository (after `npm run build`;
it isn't part of the package). Use it to check a template before it goes live, or to script
renders:

```sh
node tools/render-cli.ts tee-front.psd art.png out.webp            # the template's only slot
node tools/render-cli.ts two-slots.psb front=a.png back=b.jpg out.png --fit contain
node tools/render-cli.ts tee-front.psd art.png out.jpg --max-size 2000 --quality 85
node tools/render-cli.ts tee-front.psd --inspect                   # size, slots, warnings
```

The output format follows the extension (`.webp`, `.png`, `.jpg`, `.avif`, `.tiff`; JPEG turns
transparency white). It prints the size and where the time went, plus any template warnings:

```
out.webp: 2000×1600 webp, 228 KB | load 10 ms, replace 329 ms, composite 21 ms, encode 132 ms | 562 ms since the process started
```

Other options: `--hide <layerPath>` (repeatable), `--max-edge`/`--max-bytes` (the limits; artwork
over 10,000 px a side needs `--max-edge`), `--json` for a machine-readable result. Exit code 1 means
the render or the output failed (`error <code>: ...` when the template or artwork was rejected), 2
bad arguments. `--help` lists everything.

## Threads, memory and the worker process

- **Run it in the queue worker process, never in the HTTP server process** (see [Crashes](#crashes)).
- `render` and `inspect` run on **libuv's thread pool**: 4 threads by default, shared with `fs`,
  `crypto`, `zlib`, DNS lookups and sharp. A render holds one pool thread for its whole duration
  (tenths of a second to seconds), so set the pool size in the worker's environment (it is read when
  the process starts) and cap how many renders run at once in the queue:

  ```sh
  UV_THREADPOOL_SIZE=8 node build/bin/worker.js   # queue concurrency: start at 2
  ```

- Inside a render PhotoshopAPI uses more threads: on macOS its parallel loops use every core
  (Grand Central Dispatch); on Linux they run on the render's own thread, plus c-blosc2's
  compression threads. More concurrent renders than cores doesn't help: on a Mac, 20 renders at
  once finished sooner with the pool at 4 threads than at 8.
- **Memory** grows with the template: the canvas alone is width × height × 16 bytes (float RGBA;
  a 6000×4000 template needs 384 MB for it), plus the layers and smart objects being drawn. Artwork
  is decoded in strips, so its size barely matters (WebP and EXIF-rotated JPEGs are decoded whole).
  A 1200×1600 poster render peaks around 190 MB in total; over 200 renders in a row nothing
  accumulates (Linux RSS +30–60 MB; macOS physical footprint flat). On Linux the addon hands freed
  memory back to the OS after every render (`malloc_trim`), because glibc would otherwise keep
  image-sized buffers. On macOS, watch the footprint (Activity Monitor's "Memory") rather than
  RSS: RSS also counts freed pages the system hasn't reclaimed yet.

## Crashes

A crash (segmentation fault) inside PhotoshopAPI or an image decoder can't be caught: it takes the
whole Node process down. The addon is tested against damaged and truncated files (fuzzing under
AddressSanitizer found two such crashes, both fixed) and turns everything it can into a
`PsdError`, but it can't promise that for every file a user uploads. So:

- run renders in a worker process that the queue (or a process manager) restarts when it dies;
- treat a job whose worker died as failed for that template, and don't retry it forever.

## In an Adonis queue job

`examples/adonis-job.ts` is a complete job for [`@adonisjs/queue`](https://docs.adonisjs.com/guides/digging-deeper/queues)
(AdonisJS 7.6+; the package is experimental, so pin its version) that renders a mockup and uploads
it as WebP with [Drive](https://docs.adonisjs.com/guides/digging-deeper/drive). It goes in the app
as `app/jobs/render_mockup.ts`, with `examples/mockup-renderer.ts` (render + WebP encode, no Adonis)
as `app/services/mockup_renderer.ts`.

```ts
await RenderMockup.dispatch({
  templateKey: 'templates/tee-front.psd',   // Drive keys
  artworkKey: 'uploads/art-123.png',
  outputKey: 'mockups/123/tee-front.webp',
})
```

```sh
UV_THREADPOOL_SIZE=8 node ace queue:work --queue=mockups --concurrency=2
```

What it does, and why:

- **psd-native is imported inside `execute()`**, not at the top of the file. Dispatching imports the
  job file in the HTTP process, which must never load the addon ([Crashes](#crashes)).
- **Templates are kept on local disk** between jobs (`render()` reads files), named by the
  storage key and its etag, so a template replaced in storage is fetched again. Downloads land in a
  temporary file that is renamed into place, so parallel jobs never read half a template. Old copies
  stay: clear the folder (`MOCKUP_TEMPLATE_CACHE`, default under the OS temp dir) on deploy.
- **Template and artwork problems are not retried**: a `PsdError` other than `internal` fails the
  same way every time, so the job logs it and finishes (that is where to mark the mockup as failed
  and show the store owner `error.code`). Storage, network and `internal` errors are thrown, and the
  queue retries them (`maxRetries: 2`).
- Output: WebP, quality 88, at most 2000 px a side.

## Production Docker image

Use a Debian-based image, `node:24-bookworm-slim` or newer. **No extra packages are needed**: the
binary only links glibc, libstdc++ and libgcc (image libraries are built in). Checked by rendering
in a bare `node:24-bookworm-slim`. Set `UV_THREADPOOL_SIZE` there, and give the container memory for
the largest template you accept.

## Building from source

Needed: Xcode Command Line Tools (macOS) or GCC 12+ (Linux), CMake ≥ 3.20, Ninja, Node.js 24,
pkg-config, autoconf, automake, libtool (some vcpkg ports use them).

```sh
git clone --recurse-submodules <repo>     # or: git submodule update --init --recursive
npm ci
npm run build          # cmake-js (C++ → build/Release/psd_native.node) + tsc (lib/ → dist/)
```

PhotoshopAPI's own dependencies (OpenImageIO, fmt, ...) come from the vcpkg checkout inside its
submodule, driven by this repo's `vcpkg.json`; the first build compiles them (about 1.5 minutes on
an M5 Pro; cached afterwards in `~/.cache/vcpkg`). The local patches in `patches/` are applied to
the submodule automatically at configure time (`patches/README.md`).

In development `node-gyp-build` loads `build/Release/psd_native.node` before `prebuilds/`. Don't
mount a checkout that has a macOS build into a Linux container: Linux would pick up the Mac binary.

## Tests

```sh
npm test                   # unit tests (with the CLI and the Adonis example's renderer), golden tests, then the stress tests
build/psd_core_tests       # C++ core tests (blending, fitting, warps, error mapping)
npm run typecheck
tools/sanitize.sh          # macOS: AddressSanitizer + UBSan over the core, the corpus and npm test
docker build -f docker/Dockerfile.build .   # linux-x64: build + all tests in node:24-bookworm
```

- **Golden tests** compare renders with what Photoshop produced: the composites Photoshop stored in
  PhotoshopAPI's test files (`test/golden/corpus.test.ts`), and the cases in
  `test/fixtures/fixtures.json` once their files are added (`test/fixtures/README.md`; skipped
  until then). Up to 0.5% of pixels may differ, 1.5% for warps. When a comparison fails, the render
  and a diff image are written to `test/output/golden/`.
- **Stress tests** (`test/stress/`): 20 renders at once must all match their sequential results
  while a 10 ms timer keeps firing (longest gap under 50 ms), and 200 renders in a row must stay
  within 150 MB of where they started: RSS on Linux, the physical footprint on macOS.
- Most test templates are generated at test time from PhotoshopAPI's test files
  (`test/helpers/fixtures.ts`), so the suite needs nothing outside the repo.

## CI and releases

`.github/workflows/prebuild.yml`, on every pull request and every push to `main` (the runs on
`main` fill the caches that pull requests start from):

- `darwin-arm64` on `macos-15`: build, core tests, `npm test`, prebuild.
- `linux-x64` on `ubuntu-24.04`: `docker/Dockerfile.build` (build and every test inside
  `node:24-bookworm`), exporting the prebuild.
- Both check that `THIRD_PARTY_NOTICES.md` lists every vcpkg library they built
  (`tools/third-party-notices.mjs --check`).
- `package`: puts both prebuilds next to `dist/`, checks the package holds exactly `dist/`, the
  two binaries, `LICENSE` and `THIRD_PARTY_NOTICES.md` (`tools/check-pack.mjs`), loads the Linux
  binary from that layout and uploads the `.tgz`.

The package is published to npmjs.com as `@auxiox/psd-native` (public, MIT). To release: bump
`version` in `package.json`, merge, then tag `v<version>` on `main` and push the tag. The same
workflow runs, and the `package` job publishes the `.tgz` it checked. It publishes through npm's
**trusted publishing**: npm accepts the job's GitHub OIDC token, so there is no npm token in the
repository. That needs a trusted publisher on the package's settings page on npmjs.com (GitHub
Actions; user `ayhamthemayhem`, repository `psd-native`, workflow `prebuild.yml`), or
`npm trust github @auxiox/psd-native --repo ayhamthemayhem/psd-native --file prebuild.yml`.

Trusted publishing only works for a package that already exists, so the first version (0.1.0) is
published by hand, from the `.tgz` the `package` job built on `main`:

```sh
gh run download <run id> -n package          # auxiox-psd-native-0.1.0.tgz
npm login                                     # an npm account that is a member of the auxiox org
npm publish ./auxiox-psd-native-0.1.0.tgz     # public: package.json's publishConfig.access
```

The repository is private, so npm adds no provenance statement to the published versions.

## Updating PhotoshopAPI

The submodule is pinned to a release (`deps/PhotoshopAPI`, currently 0.9.1) and patched at build
time. To move to a new release:

1. **Bump the commit.**
   `git -C deps/PhotoshopAPI checkout -- . && git -C deps/PhotoshopAPI fetch --tags && git -C deps/PhotoshopAPI checkout <tag> && git submodule update --init --recursive`
   (the first command drops the applied patches).
2. **Re-apply the patches.** `git -C deps/PhotoshopAPI apply --check ../../patches/<patch>` in order.
   Drop the ones the release fixed, refresh the rest, and update `patches/README.md`.
3. **Sync the dependencies** with the submodule's `vcpkg.json`: the same dependencies in ours
   (plus `openimageio[webp]`), and its overrides as pinned ports in `cmake/vcpkg-ports/` (keeping
   fmt 11.2.0 unless the new pin compiles). Regenerate them with `tools/vcpkg-ports.sh`; see
   `cmake/vcpkg-ports/README.md`.
4. **Rebuild from scratch and run every test:** `rm -rf build && npm run build`,
   `build/psd_core_tests`, `npm test` (the golden tests are the gate), `tools/sanitize.sh`, and the
   Linux build. A golden test that newly fails means the release changed rendering: find out why
   before accepting it.
5. **Update `docs/photoshopapi-notes.md`**: the confirmed API names, the quirks the core works around
   (some may be fixed upstream), build facts.
6. **Regenerate `THIRD_PARTY_NOTICES.md`** with `tools/third-party-notices.mjs` (how to get the Linux
   build's licence files is in the comment at its top). CI fails when a library it builds is missing
   from it.
7. Commit the submodule pointer, patches, `vcpkg.json`, the pinned ports, notes and notices together.

## Licences

MIT (`LICENSE`). The prebuilt binaries contain, statically linked:
[PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI) (BSD-3-Clause) with compressed-image,
c-blosc2, nlohmann/json, simdutf and mio; node-addon-api; and from vcpkg OpenImageIO (Apache-2.0),
OpenColorIO, OpenEXR, Imath, OpenJPH, libtiff, libjpeg-turbo, libpng, libwebp, zlib, bzip2,
liblzma, zstd, minizip-ng, expat, yaml-cpp, pystring, robin-map, fmt, Eigen (MPL-2.0, unmodified),
libdeflate and stduuid, plus OpenSSL (Apache-2.0) in the Linux binary and sse2neon in the macOS
one. Each is under its own permissive licence; their notices are in `THIRD_PARTY_NOTICES.md`,
which ships in the package. Anyone redistributing the binaries must keep that file with them.

## More

- `docs/photoshopapi-notes.md`: everything confirmed about PhotoshopAPI, the build, the quirks the
  core works around and how they were measured.
- `docs/api-changes.md`: proposed changes to the public API (not made).
- `docs/blockers.md`: open problems.
