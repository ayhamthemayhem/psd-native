# psd-native: Node.js addon spec for PhotoshopAPI

Dec 13, 2026 · @Ayham

## Goal and scope

Build `@yourshop/psd-native`, a Node.js native addon that renders product mockups from PSD/PSB templates. It wraps the C++ library [PhotoshopAPI](https://github.com/EmilDohne/PhotoshopAPI) (BSD-3-Clause) with Node-API, and exposes a small, Promise-based TypeScript API. The repository starts empty.

**In scope**

- `inspect(path)`: document size, bit depth, `@design` smart object slots, warnings.
- `render(request)`: replace one or more smart objects with artwork, composite all visible layers, return raw RGBA pixels.
- Async execution on background threads, so the Node event loop never blocks.
- Prebuilt binaries for `darwin-arm64` (development) and `linux-x64` glibc (Docker production).

**Out of scope**

- Mirroring PhotoshopAPI's full API in JavaScript.
- Writing PSD files.
- Layer effects, adjustment layers and text rendering (unsupported layers are reported as warnings and skipped).
- Image encoding and resizing: the caller does that with `sharp`.

**Instructions for the coding agent**

1. Work through the Work plan steps in order. Don't start a step until the previous step's done check passes.
2. Commit after each step, with the step number in the message (e.g. `step 3: inspect() async worker`).
3. Treat the C++ names in this spec as hints. PhotoshopAPI is early-stage and its API changes, so confirm every name against the headers and `PhotoshopExamples/` in the pinned submodule before using it. Record what you found in `docs/photoshopapi-notes.md`.
4. Never call Node-API from a background thread. Never let a C++ exception escape into Node.
5. If a step is blocked (a dependency won't build, a needed feature is missing), stop. Write the blocker, what you tried and the options into `docs/blockers.md`, and report back instead of working around it silently.
6. Keep the public API exactly as defined in Public TypeScript API. Propose changes in `docs/api-changes.md` rather than making them.

## Toolchain and machine setup (macOS)

Development happens on an Apple Silicon Mac; production runs in a Linux x64 Docker container. Both are built from the same CMake project.

| Tool | Version | Install |
| --- | --- | --- |
| Xcode Command Line Tools (Apple Clang, C++20) | Latest | `xcode-select --install` |
| CMake | ≥ 3.20 | `brew install cmake` |
| Ninja | Latest | `brew install ninja` |
| Node.js | 24 LTS (the Adonis 7 minimum) | `brew install node@24` or nvm |
| pkg-config, autoconf, automake, libtool | Latest | `brew install pkg-config autoconf automake libtool` (vcpkg ports need them) |
| Docker Desktop | Latest | For the Linux build and tests |

**Getting PhotoshopAPI.** It is added as a git submodule at `deps/PhotoshopAPI`, pinned to one commit, and cloned with `--recurse-submodules`. Its own bundled dependencies come with it.

**CMake options to set** before `add_subdirectory`, based on [PhotoshopAPI's build docs](https://photoshopapi.readthedocs.io/en/latest/building.html):

| Option | Value | Why |
| --- | --- | --- |
| `PSAPI_BUILD_STATIC` | ON | Link statically into the `.node` file, so there are no extra `.dylib`/`.so` files to ship |
| `PSAPI_BUILD_TESTS` | OFF | Not needed |
| `PSAPI_BUILD_EXAMPLES` | OFF | Not needed (but read them for API usage) |
| `PSAPI_BUILD_BENCHMARKS` | OFF | Not needed |
| `PSAPI_BUILD_DOCS` | OFF | Not needed |
| `PSAPI_BUILD_PYTHON` | OFF | Not needed |
| `PSAPI_USE_VCPKG` | ON at first | Pulls extra dependencies such as OpenImageIO. Step 1 finds out whether the smart object features need them; if not, turn it OFF to cut build time and size |

The docs don't name the CMake target to link against or list required compiler versions. Step 1 finds the target name in the submodule's `CMakeLists.txt` and records it in `docs/photoshopapi-notes.md`.

**Position-independent code.** A static library linked into a shared `.node` module must be compiled with `-fPIC`. Set `CMAKE_POSITION_INDEPENDENT_CODE ON` globally before `add_subdirectory`, otherwise the Linux link step fails.

## Repository layout

The repo is a single npm package. C++ sources, the TypeScript wrapper and tests live side by side.

```text
psd-native/
  package.json
  tsconfig.json
  CMakeLists.txt
  .gitmodules                 # deps/PhotoshopAPI
  .nvmrc                      # 24
  deps/
    PhotoshopAPI/             # git submodule, pinned commit
  src/                        # C++ (namespace psdnative)
    addon.cc                  # NODE_API_MODULE: registers inspect, render, version
    inspect_worker.{h,cc}     # Napi::AsyncWorker for inspect()
    render_worker.{h,cc}      # Napi::AsyncWorker for render()
    psd_document.{h,cc}       # load PSD, walk layers, find slots (the only file that includes PhotoshopAPI)
    fit.{h,cc}                # fit artwork into a slot: cover / contain / stretch
    composite.{h,cc}          # layer stacking, masks, opacity, clipping
    blend.{h,cc}              # blend mode functions
    errors.h                  # PsdError with a code enum
    convert.{h,cc}            # JS object <-> C++ struct conversion
  lib/
    index.ts                  # public API, input validation, loading the binary
    types.ts                  # exported types
  test/
    fixtures/                 # templates + artwork + Photoshop reference PNGs (git LFS)
    unit/                     # node:test, API behaviour
    golden/                   # pixel-diff tests against reference PNGs
  tools/
    spike/                    # step 1: plain C++ CLI, no Node
    render-cli.ts             # node tools/render-cli.ts template.psd art.png out.png
  docker/
    Dockerfile.build          # linux-x64 build + tests
  docs/
    photoshopapi-notes.md     # confirmed API names, quirks, target name
    blockers.md
  .github/workflows/
    prebuild.yml
```

**package.json essentials**

```json
{
  "name": "@yourshop/psd-native",
  "version": "0.1.0",
  "type": "module",
  "main": "dist/index.js",
  "types": "dist/index.d.ts",
  "engines": { "node": ">=24" },
  "os": ["darwin", "linux"],
  "cpu": ["arm64", "x64"],
  "files": ["dist", "prebuilds"],
  "scripts": {
    "build:native": "cmake-js compile --CDCMAKE_BUILD_TYPE=Release",
    "build:debug": "cmake-js compile -D",
    "build:ts": "tsc -p tsconfig.json",
    "build": "npm run build:native && npm run build:ts",
    "test": "node --test test/unit test/golden",
    "package:prebuild": "cmake-js compile --CDCMAKE_BUILD_TYPE=Release && node tools/copy-prebuild.js"
  },
  "dependencies": { "node-gyp-build": "^4.8.0" },
  "devDependencies": {
    "cmake-js": "^7.3.0",
    "node-addon-api": "^8.0.0",
    "typescript": "^5.6.0",
    "sharp": "^0.33.0",
    "pixelmatch": "^6.0.0",
    "pngjs": "^7.0.0"
  },
  "binary": { "napi_versions": [9] }
}
```

Versions are minimums to start from; the agent should install the current releases. `node-gyp-build` loads `prebuilds/<platform>-<arch>/psd_native.node` when present, and falls back to `build/Release/` in development.

## Public TypeScript API

Three functions and one error class. Every function returns a Promise and does its work off the main thread. Files are passed as paths, not Buffers, so a 500 MB PSD is never copied into the V8 heap.

```ts
// lib/types.ts
export type FitMode = 'cover' | 'contain' | 'stretch'

export interface Slot {
  name: string            // 'default' for a layer named exactly '@design', else the part after '@design:'
  layerPath: string       // e.g. 'Mockup/Shirt/@design:front'
  width: number           // smart object's original content size, px
  height: number
}

export interface TemplateWarning {
  code:
    | 'layer_effects_ignored'
    | 'adjustment_layer_skipped'
    | 'blend_mode_unsupported'
    | 'text_layer_rasterized'
    | 'group_options_ignored'
  layerPath: string
  message: string         // plain-language, safe to show a store owner
}

export interface InspectResult {
  width: number
  height: number
  bitDepth: 8 | 16 | 32
  colorMode: 'rgb'
  slots: Slot[]
  warnings: TemplateWarning[]
}

export interface SlotInput {
  artworkPath: string     // PNG, JPEG or WebP
  fit?: FitMode           // default 'cover'
  background?: [number, number, number, number] // RGBA 0-255, default transparent
}

export interface RenderRequest {
  templatePath: string
  slots: Record<string, SlotInput> // key = Slot.name
  hideLayers?: string[]           // extra layer paths to skip
}

export interface RenderResult {
  width: number
  height: number
  channels: 4
  data: Buffer            // RGBA, 8-bit, sRGB, straight (non-premultiplied) alpha
  warnings: TemplateWarning[]
  timings: { loadMs: number; replaceMs: number; compositeMs: number }
}

export type PsdErrorCode =
  | 'file_not_found'
  | 'not_a_psd'
  | 'unsupported_color_mode'
  | 'too_large'
  | 'no_design_slot'
  | 'slot_not_found'
  | 'artwork_invalid'
  | 'smart_object_linked'
  | 'internal'
```

```ts
// lib/index.ts (public surface)
export function inspect(templatePath: string, opts?: { maxBytes?: number; maxEdge?: number }): Promise<InspectResult>
export function render(request: RenderRequest, opts?: { maxBytes?: number; maxEdge?: number }): Promise<RenderResult>
export function version(): { addon: string; photoshopApi: string; napi: number }

export class PsdError extends Error {
  readonly code: PsdErrorCode
  readonly layerPath?: string
}
```

**Behaviour rules**

- Default limits: `maxBytes` 500 MB, `maxEdge` 10,000 px. Exceeding them rejects with `too_large` before any pixel data is decoded.
- `render` with a slot name that isn't in the template rejects with `slot_not_found`. Slots in the template that the request doesn't fill keep their original contents.
- Layers named `@hide` or starting with `@hide` are never drawn.
- Input validation (types, paths are strings, fit is valid) happens in `lib/index.ts` before calling native code, and throws `TypeError`.
- Native errors arrive as plain `Error` objects with a `code` property; `lib/index.ts` converts them into `PsdError`.

**Usage from the Adonis worker**

```ts
import { render } from '@yourshop/psd-native'
import sharp from 'sharp'

const out = await render({
  templatePath: '/cache/templates/tee-front.psd',
  slots: { default: { artworkPath: '/tmp/art.png', fit: 'contain' } },
})
const webp = await sharp(out.data, { raw: { width: out.width, height: out.height, channels: 4 } })
  .resize({ width: 2000, height: 2000, fit: 'inside' })
  .webp({ quality: 88 })
  .toBuffer()
```

## C++ architecture

The addon has a strict split: the Node-API glue (`addon.cc`, `*_worker.cc`, `convert.cc`) never includes PhotoshopAPI, and the rendering core (`psd_document`, `fit`, `composite`, `blend`) never includes `napi.h`. The core can then be tested as plain C++ and reused in the spike CLI.

**CMakeLists.txt**

```cmake
cmake_minimum_required(VERSION 3.20)
project(psd_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

set(PSAPI_BUILD_STATIC ON CACHE BOOL "" FORCE)
foreach(opt TESTS EXAMPLES BENCHMARKS DOCS PYTHON)
  set(PSAPI_BUILD_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(deps/PhotoshopAPI EXCLUDE_FROM_ALL)

# Sanitizers must be set before any of our targets are created
option(PSD_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
if(PSD_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Rendering core: plain C++, no Node
add_library(psd_core STATIC
  src/psd_document.cc src/fit.cc src/composite.cc src/blend.cc)
target_include_directories(psd_core PUBLIC src)
target_link_libraries(psd_core PUBLIC PhotoshopAPI)   # confirm target name in step 1

# Node addon
execute_process(COMMAND node -p "require('node-addon-api').include"
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE NAPI_INC OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REPLACE "\"" "" NAPI_INC ${NAPI_INC})

add_library(psd_native SHARED
  src/addon.cc src/inspect_worker.cc src/render_worker.cc src/convert.cc ${CMAKE_JS_SRC})
set_target_properties(psd_native PROPERTIES PREFIX "" SUFFIX ".node")
target_include_directories(psd_native PRIVATE ${CMAKE_JS_INC} ${NAPI_INC})
target_link_libraries(psd_native PRIVATE psd_core ${CMAKE_JS_LIB})
target_compile_definitions(psd_native PRIVATE NAPI_VERSION=9 NODE_ADDON_API_CPP_EXCEPTIONS)

if(APPLE)
  target_link_options(psd_native PRIVATE -undefined dynamic_lookup)
endif()

# Spike / debug CLI, no Node
add_executable(psd_cli tools/spike/main.cc)
target_link_libraries(psd_cli PRIVATE psd_core)
```

**Threading model**

- Each `inspect()` and `render()` call creates one `Napi::AsyncWorker`. `Execute()` runs on a libuv pool thread and calls only the core. `OnOK()`/`OnError()` run on the main thread and build the JS result.
- Inputs are copied out of JS values into plain C++ structs (`RenderRequestData`) in the constructor, on the main thread. `Execute()` never touches `Napi::` types.
- libuv's pool has 4 threads by default, shared with `fs`, `crypto` and `sharp`. The README must tell users to set `UV_THREADPOOL_SIZE` (e.g. 8) and to cap concurrent renders in their queue.
- If PhotoshopAPI uses its own internal thread pool, document it in the notes. Total threads = libuv workers × library threads, so the caller may need lower concurrency.

**Returning pixels without a second copy**

The worker owns a `std::vector<uint8_t>` of RGBA pixels. `OnOK()` moves it to the heap and hands it to `Napi::Buffer<uint8_t>::New(env, ptr, size, finalizer)`. The finalizer deletes the vector when V8 garbage-collects the Buffer. Call `Napi::MemoryManagement::AdjustExternalMemory(env, size)` so V8 knows about the memory, and adjust it back in the finalizer.

**Rendering core pipeline** (`render_worker` → core)

1. `PsdDocument::open(path, limits)`: check file size, read the header for size, bit depth and colour mode, reject early. Then load with PhotoshopAPI.
2. `PsdDocument::slots()`: walk all layers; a smart object whose name is `@design` or starts with `@design:` is a slot. Reject smart objects linked to external files (`smart_object_linked`).
3. For each requested slot: decode the artwork (via the image reader PhotoshopAPI already links, or `stb_image` if it has none), fit it into the slot's original size with `fit.cc`, write it to a temp PNG, and call the smart object's replace function. It must keep the transform and warp.
4. `composite.cc`: allocate a float32 RGBA canvas at document size, transparent. Walk visible layers bottom to top. For each layer, get its rendered pixels and position, apply the pixel mask and opacity, apply clipping (a clipped layer's alpha is multiplied by its base layer's alpha), blend with `blend.cc`, then do source-over alpha compositing.
5. Convert the canvas to 8-bit straight-alpha RGBA. 16-bit and 32-bit documents are composited in float and converted at the end.

**Blend modes** (b = layer, a = backdrop, both 0–1, applied per channel before alpha compositing)

| Mode | Formula |
| --- | --- |
| normal | b |
| multiply | a × b |
| screen | 1 − (1 − a)(1 − b) |
| overlay | a < 0.5 ? 2ab : 1 − 2(1 − a)(1 − b) |
| soft light | Photoshop's formula: b < 0.5 ? a − (1 − 2b)a(1 − a) : a + (2b − 1)(D(a) − a), with D(a) = a ≤ 0.25 ? ((16a − 12)a + 4)a : √a |
| darken / lighten | min(a, b) / max(a, b) |
| linear dodge (add) | min(a + b, 1) |
| color burn / color dodge | v1.1 |

Any other mode renders as normal and adds a `blend_mode_unsupported` warning. Blending happens in gamma-encoded sRGB values, which matches Photoshop's default.

**Groups.** v1 treats every group as pass-through: its children composite directly onto the canvas, and only the group's visibility is respected. A group with opacity below 100%, a mask or a non-pass-through blend mode adds a `group_options_ignored` warning. v1.1: composite such groups into their own buffer first.

**Errors**

- The core throws `psdnative::PsdError{code, message, layerPath}`; it never returns error codes silently.
- `Execute()` wraps everything in `try { … } catch (const PsdError&) { … } catch (const std::exception&) { … } catch (...) { … }` and stores the code. `OnError` creates a JS `Error` with `code` and `layerPath` properties.
- Out-of-memory (`std::bad_alloc`) maps to `too_large`.
- A crash (segfault) inside PhotoshopAPI cannot be caught. Note this in the README: run the addon in a worker process that can restart, not in a web server process.

## Testing

Output quality is the main risk, so most of the test effort goes into golden image tests: real templates rendered by the addon, compared pixel by pixel with Photoshop's own export of the same file.

**Fixtures** (`test/fixtures/`, stored with git LFS). I provide these; the agent creates the folder structure and a placeholder README listing what is needed.

| Fixture | Tests |
| --- | --- |
| `flat-poster.psd` | One smart object, no warp, normal blend |
| `perspective-box.psd` | Smart object with a perspective transform |
| `mug-warp.psd` | Smart object with a warp (mesh or arc) |
| `tshirt-shading.psd` | Multiply + screen shading layers over the design, clipping mask |
| `two-slots.psb` | `@design:front` and `@design:back`, PSB format |
| `masks-opacity.psd` | Pixel masks, 50% opacity layer, hidden layer, `@hide` layer |
| `16bit.psd` | 16-bit document |
| `effects.psd` | Drop shadow + adjustment layer (expects warnings) |
| `linked-so.psd` | Smart object linked to an external file (expects `smart_object_linked`) |
| `not-a-psd.psd` | A renamed JPEG (expects `not_a_psd`) |
| `art-square.png`, `art-wide.png`, `art-transparent.png` | Artwork with known shapes and colours |

For each template there is a `<name>.expected.png`: open the template in Photoshop, replace the smart object with the named artwork, export PNG at 100%. A `fixtures.json` maps template + artwork + fit to its expected file.

**Golden tests** (`test/golden/`)

- Render each case, compare with [pixelmatch](https://github.com/mapbox/pixelmatch) at `threshold: 0.1`.
- Pass: at most 0.5% of pixels differ. Warp cases: at most 1.5%, because warp interpolation differs slightly.
- On failure, write `actual.png` and `diff.png` to `test/output/` so a person can look.

**Unit tests** (`test/unit/`, `node:test`)

- `inspect()` returns the right slots, sizes and warnings for each fixture.
- Every error code is reachable and arrives as `PsdError` with the right `code`.
- Input validation throws `TypeError` for bad arguments.
- 20 parallel `render()` calls all resolve; while they run, a `setInterval` timer still fires on time (the event loop isn't blocked).
- Memory: 200 sequential renders of `flat-poster.psd` keep process RSS within 150 MB of where it started.

**Core tests** (C++, no Node): blend functions against hand-calculated values, `fit.cc` output sizes for each mode. A small doctest or Catch2 binary is enough.

**Sanitizers.** Before each milestone's done check, build with `-DPSD_SANITIZE=ON` on macOS and run the full test suite. On macOS, run Node with `DYLD_INSERT_LIBRARIES` pointing at Clang's ASan runtime, or run the sanitizer build through the `psd_cli` binary instead. Any ASan or UBSan report fails the step.

**Linux.** `docker/Dockerfile.build` builds the addon in `node:24-bookworm` and runs the whole test suite there. Both platforms must pass.

## Packaging and CI

The package ships prebuilt binaries, so installing it in the Adonis project never compiles C++. Because the addon uses Node-API, one binary per platform works on Node 24 and every later version.

| Target | Built on | Used for |
| --- | --- | --- |
| `darwin-arm64` | GitHub `macos-14` runner (Apple Silicon) or locally | Development on the Mac |
| `linux-x64` (glibc) | `node:24-bookworm` Docker image | Production Docker image |
| `linux-arm64` (glibc) | Optional, `ubuntu-24.04-arm` runner | Only if production moves to ARM servers |

Alpine (musl) is not supported. The Adonis production image must be Debian-based (`node:24-bookworm-slim`).

**Loading the binary** (`lib/index.ts`):

```ts
import { createRequire } from 'node:module'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const require = createRequire(import.meta.url)
const root = join(dirname(fileURLToPath(import.meta.url)), '..')
const native = require('node-gyp-build')(root)  // prebuilds/<platform>-<arch>/ or build/Release/
```

**`docker/Dockerfile.build`**

```dockerfile
FROM node:24-bookworm AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build git pkg-config \
    autoconf automake libtool curl zip unzip tar \
  && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN npm ci && npm run build && npm test
RUN npm run package:prebuild
```

`bookworm` ships GCC 12, which supports the C++20 features PhotoshopAPI needs. If the build needs a newer compiler, install `g++-13` from a backport and note it in `docs/photoshopapi-notes.md`.

**GitHub Actions** (`.github/workflows/prebuild.yml`)

- Triggers on pull requests (build + test) and on tags `v*` (build + test + publish).
- Jobs: `macos-14` (darwin-arm64) and `ubuntu-24.04` running `Dockerfile.build` (linux-x64). Each uploads `prebuilds/<platform>-<arch>/psd_native.node` as an artifact.
- Checkout uses `submodules: recursive` and `lfs: true`.
- Cache the vcpkg binary cache and CMake build directory keyed on the submodule commit. The first PhotoshopAPI build with vcpkg can take a long time.
- A final job on tags downloads all artifacts into `prebuilds/` and runs `npm publish` to the private registry (GitHub Packages or npm private scope). Pass the token as `NODE_AUTH_TOKEN`.

**Using it in the Adonis project**

- `npm install @yourshop/psd-native` (with `.npmrc` pointing the `@yourshop` scope at the private registry).
- Import only in the queue worker process, never in the HTTP server process.
- Set `UV_THREADPOOL_SIZE=8` in the worker's environment, and queue concurrency to 2 at first.

**README must cover:** install, the platform table, the API with an example, threading and `UV_THREADPOOL_SIZE`, template authoring rules (`@design`, `@hide`, what is unsupported), the crash caveat, and how to update the PhotoshopAPI submodule safely (bump commit → run golden tests → update notes).

## Work plan

Ten steps, in order. Step 1 is a gate: if PhotoshopAPI can't build or can't replace a warped smart object, the agent stops and reports before any Node code is written.

1. **Step 0: Bootstrap the repo.** `git init`, `package.json`, `tsconfig.json` (ES2023, NodeNext, strict), `.nvmrc`, `.gitignore` (`build/`, `dist/`, `test/output/`), `.gitattributes` with LFS for `test/fixtures/**`, PhotoshopAPI as a submodule at `deps/PhotoshopAPI` pinned to the latest tagged release (or latest `master` commit if there are no tags), stub README and the `docs/` files.
   - *Done when:* `npm install` succeeds and `git submodule status` shows a pinned commit.
2. **Step 1: Spike with no Node (GATE).** Build PhotoshopAPI with plain CMake + Ninja. Write `tools/spike/main.cc` that loads a PSD, prints every layer (path, type, blend mode, opacity, visibility, bounds), replaces the `@design` smart object with an image, and writes that layer's pixels to a PNG.
   - Fill `docs/photoshopapi-notes.md`: CMake target name, exact C++ names for read / find layer / smart object replace / get image data / layer position / clipping flag / mask, whether `PSAPI_USE_VCPKG` is needed, build time, and any library-internal threading.
   - *Done when:* `psd_cli` prints all fixture layers, and the replaced layer PNG for `mug-warp.psd` shows the artwork following the warp.
   - *Stop and report if:* the build fails after reasonable attempts, or `replace` drops the warp or transform.
3. **Step 2: Rendering core in C++.** Implement `psd_document`, `fit`, `blend`, `composite` and C++ core tests. Add `psd_cli render <template> <art> <out.png>`.
   - *Done when:* core tests pass, and `psd_cli render` output passes the golden threshold for `flat-poster`, `masks-opacity` and `tshirt-shading`.
4. **Step 3: Node-API skeleton.** `CMakeLists.txt` with the `psd_native` target, `addon.cc` exporting `version()`, `lib/index.ts` loading the binary with `node-gyp-build`.
   - *Done when:* `npm run build && node -e "import('./dist/index.js').then(m => console.log(m.version()))"` prints the versions.
5. **Step 4: `inspect()`.** `InspectWorker`, `convert.cc`, types, input validation, `PsdError` mapping, unit tests for inspect.
   - *Done when:* inspect unit tests pass for every fixture, including the error and warning cases.
6. **Step 5: `render()`.** `RenderWorker`, zero-copy Buffer with finalizer and external memory accounting, golden tests through the Node API.
   - *Done when:* every golden test passes on macOS.
7. **Step 6: Robustness.** Limits (`maxBytes`, `maxEdge`), all error codes, the 20-parallel event-loop test, the 200-render memory test, a full sanitizer run.
   - *Done when:* all tests pass, and the sanitizer run reports nothing.
8. **Step 7: Linux build.** `docker/Dockerfile.build`, full test suite inside the container.
   - *Done when:* `docker build -f docker/Dockerfile.build .` succeeds with all tests passing, and the same golden thresholds hold on Linux.
9. **Step 8: CI, prebuilds and README.** The GitHub Actions workflow, prebuild collection, private-registry publish on tags, full README.
   - *Done when:* a pull request run is green on both platforms, and `npm pack` contains `dist/` plus both prebuilds and nothing else.
10. **Step 9: Integration helpers.** `tools/render-cli.ts` (render + encode with sharp), and `examples/adonis-job.ts` showing a queue job that calls `render()` and uploads a WebP.
    - *Done when:* `node tools/render-cli.ts test/fixtures/tshirt-shading.psd test/fixtures/art-square.png out.webp` produces a correct image in under 5 s on the Mac.

**Hand-off back to me after each step:** what was done, test results, anything added to `docs/photoshopapi-notes.md` or `docs/blockers.md`, and any decision that went beyond this spec.
