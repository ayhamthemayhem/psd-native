# PhotoshopAPI notes

Confirmed names, quirks and build facts for the pinned PhotoshopAPI submodule
(`deps/PhotoshopAPI`). Every PhotoshopAPI name used by `src/psd_document.cc` is listed here.

Pinned: **v0.9.1**, commit `055cad5` (2026-05-01), the latest tag when step 0 ran.

## Build

| Fact | Value |
| --- | --- |
| CMake target | `PhotoshopAPI` (static), defined in `deps/PhotoshopAPI/PhotoshopAPI/CMakeLists.txt`. PUBLIC include dirs `include/` and `src/`. |
| Umbrella header | `PhotoshopAPI.h`. Namespace macro `NAMESPACE_PSAPI` (= `PhotoshopAPI`). It does **not** include `AdjustmentLayer.h`, `ShapeLayer.h`, `SectionDividerLayer.h` or `TextLayer/TextLayer.h`; include those explicitly or `dynamic_pointer_cast` to them fails to compile. |
| Required packages | OpenImageIO, libdeflate, Eigen3, fmt, stduuid: `find_package(... REQUIRED)` regardless of `PSAPI_USE_VCPKG`. OpenImageIO is not optional: smart object content is decoded with it. `PSAPI_USE_VCPKG=OFF` only means "find them on the system". |
| How we build it | Our top-level `CMakeLists.txt` sets the submodule's vcpkg toolchain **before `project()`** and sets `PSAPI_USE_VCPKG=OFF` so the submodule doesn't include the toolchain a second time (it has an include guard anyway). The manifest is our own `vcpkg.json`. |
| Why our own `vcpkg.json` | (1) **fmt 11.0.2 (the submodule's pin) does not compile under Apple Clang 21**: OpenImageIO links `fmt::fmt-header-only`, which sets `FMT_HEADER_ONLY=1`, and `fmt/format-inl.h` then fails with "call to consteval function ... is not a constant expression". fmt 11.2.0 compiles. (2) `openimageio[webp]` so artwork can be WebP (the default port reads PNG, JPEG, TIFF, EXR, not WebP). Otherwise the same versions as the submodule: its vcpkg checkout's ports (baseline `e3ed418`, 2025-10-31) and its overrides, which `cmake/vcpkg-ports/` pins as overlay ports (no `builtin-baseline`: see "vcpkg without git history" under step 8). **Re-check both when bumping the submodule.** |
| Triplets | `cmake/triplets/{arm64-osx,x64-linux,arm64-linux}-psd.cmake`: static, release-only (halves the dependency build), macOS deployment target 15.0 (13.5 until step 8). Picked from `uname -m` in `CMakeLists.txt`. |
| Flags it adds (PUBLIC) | `-O3`; `-fexperimental-library` on AppleClang (for `std::execution`); **`-mavx2` on x86-64 when the compiler accepts it**, so the linux-x64 binary needs an AVX2 CPU (Intel Haswell / AMD Excavator, 2013+). |
| `libc++experimental.a` (macOS) | `-fexperimental-library` links Xcode's static `libc++experimental.a` (the PSTL / libdispatch backend), which the linker reports as "built for newer macOS (27.2) than being linked". Step 8: GitHub has no Apple Silicon runner older than macOS 14, so 13.5 couldn't be tested; the deployment target is now **15.0**, what CI runs (`macos-15`) and what PhotoshopAPI's own macOS wheels target. The darwin-arm64 binary is for development Macs only. The warning stays when the SDK is newer than 15.0. |
| PIC | The target sets `POSITION_INDEPENDENT_CODE` on itself and on `blosc2_static`; we also set `CMAKE_POSITION_INDEPENDENT_CODE ON` globally. |
| Build time (Apple M5 Pro, 18 cores) | vcpkg dependencies cold: **86 s** with the release-only triplet (148 s with the default debug+release triplet). PhotoshopAPI + spike: ~25 s. vcpkg's binary cache (`~/.cache/vcpkg/archives`) makes later configures take seconds. |
| Noise | CMake 4 deprecation warning from `thirdparty/mio`; libc++ PSTL "loop not vectorized" warnings. Harmless. |

## Node addon build (step 3)

| Fact | Value |
| --- | --- |
| How | `npm run build` = `cmake-js compile --CDCMAKE_BUILD_TYPE=Release` (cmake-js 9, Ninja, into `build/`) then `tsc`. cmake-js passes `CMAKE_JS_INC` (`node-api-headers` + `node-addon-api`, no Node download), and adds `-D_FILE_OFFSET_BITS=64 -DBUILDING_NODE_EXTENSION` to every target's `CMAKE_CXX_FLAGS` and `-undefined dynamic_lookup` to shared links. |
| Plain CMake builds | The `psd_native` target is only configured when `CMAKE_JS_INC` is set, so `build-spike/` (core, `psd_cli`, core tests) builds as before. |
| Time (M5 Pro) | 22 s from an empty `build/` (vcpkg dependencies come from its binary cache in seconds; the rest is PhotoshopAPI and the core). |
| Binary | `build/Release/psd_native.node`, 22.9 MB, everything static. macOS dependencies: system only (`libSystem`, `libc++`, `libcompression`, CoreFoundation, Security, ColorSync, CoreGraphics, IOKit). |
| Exports | Only `napi_register_module_v1` and `node_api_module_get_api_version_v1` (`-exported_symbol` on macOS, `cmake/psd_native.map` version script on Linux). Without this the module exported 11,605 symbols (libpng, libjpeg, zlib, TIFF, OpenImageIO, …), which can clash with other native modules in the process, such as sharp. Loading both in one process was checked. |
| Exceptions | `NODE_ADDON_API_CPP_EXCEPTIONS` plus `NODE_ADDON_API_CPP_EXCEPTIONS_ALL`: node-addon-api turns any C++ exception a synchronous callback throws (not only `Napi::Error`) into a JS error. |
| `version()` | `addon` from `package.json` (read at configure time), `photoshopApi` from `PhotoshopAPI_VERSION` in the submodule's `CMakeLists.txt` (it has no version header; read with `get_directory_property` and returned by the core's `photoshopapi_version()`, so the glue doesn't include PhotoshopAPI), `napi` = the `NAPI_VERSION` the binary is built for (9; the running Node's is `process.versions.napi`). |
| `npm test` | Node 24's `node --test` doesn't expand directory arguments ("Cannot find module …/test/unit"), so the script uses globs: `node --test 'test/unit/**/*.test.ts' 'test/golden/**/*.test.ts'` (Node 24 runs `.ts` directly). Helper scripts in `test/golden/` aren't picked up as tests. Then `test/stress/` (the 20-parallel and 200-render tests) runs with `--test-concurrency=1`: run alongside the other test files, which `node --test` runs side by side, the timer test measured their CPU load too (72 ms gaps in the emulated Linux build, 13-15 ms alone). |

## Node glue (step 4)

| Fact | Value |
| --- | --- |
| Async pattern | `src/promise_worker.h`: an `AsyncWorker` that settles a `Promise`. The constructor copies the inputs; `Run()` (libuv pool thread) only calls the core; `Result()` builds the JS value on the main thread. `inspect_worker.cc` is a thin subclass. |
| Exceptions on the pool thread | node-addon-api's `AsyncWorker::OnExecute` only catches `std::exception` (anything else would escape into libuv and terminate), and treats an **empty** `SetError` message as success. So `Run()` is wrapped in `catch (...)`, the exception kept as an `exception_ptr`, and classified on the main thread by `describe()` (`errors.cc`): `PsdError` keeps its code, `std::bad_alloc` is `too_large`, anything else `internal`. If building the result throws, the promise is rejected, not left pending. |
| JS errors | A plain `Error` with `code` and (when known) `layerPath`; `lib/index.ts` turns it into a `PsdError` with the native error as `cause`. Unknown codes become `internal`. |
| Validation | `lib/index.ts` checks arguments first (`TypeError`); the binary checks them again (`limits_from_js`, `TypeError`), so calling the `.node` directly can't pass garbage into the core. `inspect()`/`render()` are `async`, so a bad argument is a rejected promise, not a synchronous throw. |
| `inspect()` behaviour | No `@design` layers is **not** an error: `slots` is empty (`render()` rejects with `no_design_slot`). Warnings come from building the layer tree plus `collect_blend_warnings()` (the `blend_mode_unsupported` warnings compositing would add; before step 4 inspect missed them). `group_options_ignored` is never emitted: groups with opacity, masks or a blend mode are composited properly. |
| Error messages | PhotoshopAPI's exception text is its padded log line; `tidy_library_message()` turns it into "Couldn't parse the template: [Component] message". |

## `render()` (step 5)

| Fact | Value |
| --- | --- |
| Request | `lib/index.ts` validates the request and hands the binary a normalised copy: slots as an array of `{ name, artworkPath, fit, background? }` (fit defaulted to `cover`), `hideLayers` as an array. `render_request_from_js()` (`convert.cc`) reads it into a `RenderRequest` on the main thread, so the pool thread never touches JS values. |
| Pixels | `Napi::Buffer::New` over the core's `std::vector<uint8_t>`: the vector moves onto the heap and the finalizer deletes it, so the RGBA is never copied. `data.buffer.byteLength === data.length` and `byteOffset === 0` (not a pool slice). The size is reported with `AdjustExternalMemory` (+ on creation, − in the finalizer), so V8 sees the memory and collects sooner under load. External buffers need a V8 without the memory sandbox: true of Node 24; Electron would need `Buffer::NewOrCopy` (a copy). |
| Order of checks | Template header limits → template parsed → `no_design_slot` → every requested slot exists (`slot_not_found`) → artwork read, one slot at a time (`file_not_found` / `too_large` / `artwork_invalid`). So a wrong slot name fails before any artwork is decoded. |
| Artwork decoding (step 6) | Streamed: `open_artwork()` checks the file, size, format and dimensions, then `fit_artwork()` reads rows top to bottom (`RowSource`), resamples each strip horizontally and keeps only the rows the vertical filter still needs. Memory follows the slot, not the artwork. Peak RSS of one poster render (1000x1400 slot), before → after: 1500x2000 PNG 262 → 186 MB; 5000x5000 JPEG 980 → 188 MB; 10000x10000 PNG 3.3 GB → 186 MB; a real 65 MP JPEG 2.3 GB → 186 MB. Also faster (that JPEG: replace 403 → 293 ms). Output is byte-identical (72 renders compared, 14 of them with the owner's real artwork). OIIO 3.0 decodes JPEG and PNG row by row; WebP is decoded whole into its own 8-bit buffer (an 8000x8000 WebP peaks at 360 MB, still a ninth of float RGBA). Artwork with an EXIF rotation or mirror is still decoded whole, as floats (its rows aren't the file's rows). |
| Artwork OIIO refuses | OpenImageIO rejects a header whose pixels would exceed `limits:imagesize_MB` (min(32 GB, physical memory)) before our edge check sees the size; that is `too_large` too ("exceeds the … limit" in its message). OIIO's own cap stays on: it still guards artwork when callers raise `maxEdge`. libpng refuses widths over 1,000,000 outright (`artwork_invalid`). |
| `hideLayers` | Full layer paths (`Group/Layer`), matched exactly; hiding a group hides everything in it. Paths that match nothing are ignored, not an error. |
| Layer names over 31 characters | The legacy layer-record name keeps only 31 characters; PhotoshopAPI reads the full Unicode name (`luni`), so long `@design:<name>` slot names work. |
| stderr noise | OpenImageIO's PNG reader uses libpng's default error handler, so a corrupt PNG prints one `libpng error: …` line to stderr before the render rejects with `artwork_invalid`. Nothing else prints (PhotoshopAPI's logger is quiet, patch 0001). |
| Timings | `loadMs` covers opening the template and checking the request's slots; `replaceMs` decoding and placing the artwork (mostly JPEG/PNG decode); `compositeMs` compositing plus conversion to 8-bit RGBA. |

## Editing and saving (`openPsd()`)

PhotoshopAPI isn't used to write files. Its load → save round trip loses data (checked on its own 71
sample files): layers without an `iOpa` block come back with Fill 0%, `vmsk` vector masks and most image
resources (guides, slices, XMP, saved paths) are dropped, and the merged image is blank. The losses
happen while reading, so patching its writer wouldn't be enough.

Instead `src/raw_psd.cc` splits the file into sections, layer records and tagged blocks, keeps each as
the bytes it was read from, and replaces only what an edit changes. PhotoshopAPI stays the renderer:
`doc.render()` serializes to memory and parses that; `save()` writes the layers to a temporary file,
renders it, and appends the merged image (the last section of a PSD), then renames the file into place.
So every edited file has been read back before it replaces anything.

| Topic | What it does |
| --- | --- |
| Check | `test/golden/save.test.ts`: for all 59 RGB files of the corpus, an unedited save is identical, and an edited one has the same structure (read by ag-psd) and pixels. Not checked in Photoshop itself. |
| Changed by an edit | Thumbnail (1033, 1036) dropped; `versionInfo` (1057) says the merged image is real; layer ID seed (1044) raised. When layers are added, moved or removed, 1024, 1026, 1069 and 1072 (one entry per layer) are dropped. |
| Merged image | RLE at 8/16 bits, raw at 32, colours blended onto white as Photoshop does. A document without transparency that becomes transparent gets a transparency channel, unless it has saved alpha channels, which are copied as they are. |
| New layers | RLE at 8 bits, ZIP without prediction at 16 and 32. |
| Removed smart objects | Their embedded file stays in the document's linked data. |
| Fuzzing | 41,000 damaged variants of the corpus parsed, edited and serialized under ASan + UBSan: no reports. |

## Library-internal threading

- 16 source files use `std::execution::par` / `par_unseq` (channel compression and decompression,
  OpenImageIO decode; also PhotoshopAPI's warp renderer, which the core no longer calls).
  **An exception thrown inside such a loop calls `std::terminate`**; patch 0002 makes them safe
  (see `patches/README.md`). On macOS, libc++'s PSTL backend is **libdispatch (GCD)**, which uses every
  core and isn't capped by us. On Linux, libstdc++ uses TBB if its headers are present, otherwise
  runs serially. **Confirmed in step 7: the Linux build has no TBB, so these loops run on the
  calling thread** (one thread per render; preprocessor check: `_PSTL_PAR_BACKEND_SERIAL`).
  See "Linux build (step 7)".
- Channels are stored compressed in memory with blosc2 (`compressed-image`), which has its own
  `nthreads` setting per channel.
- **c-blosc2 sets up global state lazily, with no synchronisation**, and PhotoshopAPI's first
  channel compressions run on many threads at once. Two places: `blosc2_init()` (called from its
  entry points as `if (!g_initlib) blosc2_init();`) resets and refills the codec and filter tables;
  and `shuffle.c` picks its SIMD routines on first use (`init_shuffle_implementation`: a plain
  `implementation_initialized = 1` after filling a struct of function pointers, which another core
  can see in the wrong order; its comment assumes concurrent init is harmless). The second one
  crashed: a call to address 0 from `blosc_c` (blosc2.c:1118, `shuffle()` tail-calling a null
  `host_implementation.shuffle`), on blosc worker threads, during the first render of a process.
  Under ASan with 8 processes at once: 1 in 1,000, then 3 in 2,500 renders of unmodified files.
  Fix: `init_libraries()` (`psd_document.cc`), under `std::call_once` before PhotoshopAPI first
  runs, calls `blosc2_init()` and does one small shuffled compression on that one thread. After it:
  0 in 2,500, plus the fuzz reruns below. (Calling only `blosc2_init()` didn't help: still 3 in 2,500.)
- The core's own loops (fitting, warping, compositing; `src/parallel.h`) use up to
  min(hardware threads, 8) threads per render on both platforms; `PSD_NODE_THREADS` overrides it.
- So total threads ≈ libuv workers × (the core's threads + the GCD pool) on macOS. On Linux it's
  libuv workers × the core's threads, plus blosc2's (`hardware_concurrency() / 2` per compression
  context). Keep render concurrency low (README).

## Linux build (step 7)

`docker build -f docker/Dockerfile.build .` builds in `node:24-bookworm` (GCC 12.2, CMake 3.25),
runs the whole test suite, and leaves `prebuilds/linux-x64/psd_native.node` in the image.

| Topic | Finding |
| --- | --- |
| Platform | `FROM --platform=${PSD_PLATFORM}`, default `linux/amd64`, so the same command builds linux-x64 on an Apple Silicon Mac. Docker Desktop runs it under Rosetta, which also runs PhotoshopAPI's AVX2 code. linux-arm64 (`PSD_PLATFORM=linux/arm64`) is untested. |
| Time (M5 Pro, emulated x64) | vcpkg dependencies cold: 5.8 min (26 packages), in a layer of their own that only reruns when `vcpkg.json`, the triplets, the pinned ports or the vcpkg checkout change. Build: ~1.5 min. Tests: ~1 min. |
| **GCC 12 has no `<format>`** | compressed-image calls `std::format` 65 times and PhotoshopAPI 6 times; `<format>` arrived in GCC 13 (PhotoshopAPI's own Linux CI uses GCC 13). **There is no g++-13 for bookworm, backports included** (`apt-cache` offers g++-11 and g++-12; Clang 13–22, but its libc++ would mean rebuilding every vcpkg dependency against libc++ and shipping that runtime). Instead `cmake/compat/format` forwards `std::format` to fmt (already a PhotoshopAPI dependency; nothing else from `<format>` is used). It is used only when `check_include_file_cxx(format)` fails: on the include path, and force-included (`-include`) into C++ files, because some compressed-image headers call `std::format` without including `<format>` (newer standard libraries bring it in through `<chrono>`). PhotoshopAPI's `Logger.h` already has a GCC < 13 branch for its one chrono format. macOS is unaffected. |
| No `.git` in the image | The build context leaves out every `.git` (`.dockerignore`), so `git apply` (the patches) runs outside any repository and works as a plain patch tool. (Until step 8 the context carried vcpkg's git history, which `vcpkg.json`'s baseline and overrides needed; overlay ports replaced that, see "vcpkg without git history" under step 8.) |
| The binary | Needs only `libc`, `libm`, `libstdc++`, `libgcc_s`; newest symbol version `GLIBC_2.35` (bookworm has 2.36). Exports the two Node-API entry points. 34 MB, not stripped. **Loads and renders in a bare `node:24-bookworm-slim`** (no image libraries installed there): checked with the step 5 design template and the poster. |
| Same output? | Corpus goldens: identical mismatch to macOS (0%, 0.0031%, 0.0031%, 0%, 0%). Linux x64 vs macOS arm64, same requests: at most 1 level in 0.02–0.04% of pixels (floating-point contraction and rounding differ). |
| Parallel loops | Serial (no TBB, see Library-internal threading). Several renders at once still use the cores; a single render is slower than it could be. Linking TBB would need `libtbb12` in the production image too; not done. The emulated build can't say how much slower: measure on native x64 in CI (step 8). |
| **Memory: glibc keeps freed memory** | 200 poster renders grew RSS by 250–400 MB (limit 150; macOS +50), still creeping at 400. Not a leak: glibc keeps freed memory in per-thread arenas, and its dynamic mmap threshold rises as large blocks are freed, so image-sized buffers stop being returned. Measured (emulated, 200 renders): default +307 MB; `MALLOC_MMAP_THRESHOLD_=131072` +35 MB but 14% slower and process-wide; jemalloc (`LD_PRELOAD`) +180 MB; `malloc_trim(0)` after each operation +59 MB, flat over 400 renders, ~3% slower (5–7 ms of ~205). `PromiseWorker::Execute` calls `malloc_trim(0)` after `Run()` on glibc: it only hands back memory already freed, and changes nothing for the rest of the process. |
| **Memory: glibc's arenas on GitHub's 4-core runners** (2026-12-23) | The 200-render test grew RSS by 93–153 MB there (18–41 MB on the runners before; why those differ is unknown). Not a leak: 15 thread arenas held about 16 MB in use at the end, the rest was freed memory. Limiting the process to 2 of the 4 cores didn't help (82–124 MB). Over 100 renders on four runners: default 68–150 MB, `MALLOC_ARENA_MAX=2` 7–9 MB at the same speed, `MALLOC_MMAP_THRESHOLD_=1048576` 8–10 MB but 14–27% slower. The 200-render test itself grew 61 MB with `MALLOC_ARENA_MAX=2` in its first CI run. So the stress tests run with `MALLOC_ARENA_MAX=2` and the README suggests it; the addon doesn't set it, because it applies to the whole process. Don't measure this under Rosetta: shrinking the heap there doesn't release memory. |
| Load test in the full suite | `node --test` runs test files side by side; in the emulated build the 20-parallel test then saw 39–72 ms timer gaps (13–15 ms alone). `test/stress/` now runs after the rest, one file at a time. |
| `node-gyp-build` order | It loads `build/Release/*.node` before `prebuilds/`. A Mac checkout with a Mac build, mounted into a Linux container, loads the Mach-O file and fails ("invalid ELF header"). The published package has no `build/`. |

## CI and packaging (step 8)

`.github/workflows/prebuild.yml`: `darwin-arm64` and `linux-x64` build and test on every pull
request and every push to `main`; `package` assembles and checks the npm package; on `v*` tags it
also publishes.

| Topic | Finding |
| --- | --- |
| macOS runner | **`macos-15`, not the spec's `macos-14`.** macos-14's default Xcode is 15.4; PhotoshopAPI relies on libc++'s parallel algorithms (`-fexperimental-library`) and its own CI only builds macOS on `macos-latest` (macos-15, Xcode 16). Xcode 15 couldn't be tried locally, and each failed macOS run costs 10× minutes on a private repo, so CI uses the configuration upstream tests. |
| **vcpkg without git history** | A `builtin-baseline` and version overrides make vcpkg read old port versions out of its own git history. `actions/checkout` clones submodules with depth 1, and in Docker the history had to be in the build context, where it changes on every fetch: the first Linux CI runs rebuilt the vcpkg layer (14 min) every time. Now `vcpkg.json` has no baseline or overrides; vcpkg takes ports from the bundled checkout (which sits at the submodule's baseline), and `cmake/vcpkg-ports/` holds the four overridden ports (openimageio 3.0.9.1, fmt 11.2.0, libdeflate 1.22, eigen3 3.4.0#4) as overlay ports, extracted from vcpkg's history by `tools/vcpkg-ports.sh`. Checked: the same 31 packages with the same vcpkg ABI hashes as before, so existing binary caches still hit. |
| Caching | macOS: vcpkg's binary cache (`~/.cache/vcpkg/archives`), keyed on the submodule commit plus `vcpkg.json`, the triplets and the pinned ports. **The CMake build directory isn't cached**, unlike the spec says: a fresh checkout gives every source a newer timestamp than the cached objects, so Ninja recompiles everything anyway. Linux: Docker layers in the Actions cache (`type=gha`, `mode=max`); the vcpkg layer only changes with `vcpkg.json`, the triplets, the pinned ports and the vcpkg checkout. **Pushes to `main` run the workflow too**, only to fill the caches: a pull request's caches are scoped to its merge ref and only that pull request can restore them, while caches saved on `main` can be restored by every pull request. Before that, each new pull request started cold (PR #2: Linux 33 min, of which the vcpkg layer was 20; macOS 6 min instead of 3). GitHub evicts caches nobody has restored for 7 days, so the first pull request after a quiet week starts cold again. |
| **Docker Hub refused the runners** | Twice in a row (2026-12-16), `setup-buildx-action` couldn't pull `moby/buildkit` from Docker Hub: "unauthorized: incorrect username or password", then "too many failed login attempts for username or IP address" (shared runner addresses). The Linux job now pulls through Google's Docker Hub mirror, `mirror.gcr.io`: the BuildKit image via `driver-opts`, and every `docker.io` image the build uses (`node:24-bookworm`) via a BuildKit registry mirror, which falls back to Docker Hub for images the mirror lacks. Checked: the mirror serves the same digests as Docker Hub. The Dockerfile is unchanged. |
| Linux prebuild out of Docker | The Dockerfile's last stage is `FROM scratch` + the prebuild, so `docker build --output type=local,dest=prebuilds` writes `prebuilds/linux-x64/psd_native.node` after the build and tests ran. A plain `docker build` also builds it, so the tests always run. |
| Fresh-checkout check | Before the first push, both jobs were run from a copy holding only what git tracks, with PhotoshopAPI unpatched: the patches apply (CMake's `git apply`, outside any repository there), build and all tests pass on macOS and in Docker. |
| Package contents | `tools/check-pack.mjs`: `dist/`, `prebuilds/darwin-arm64/psd_native.node`, `prebuilds/linux-x64/psd_native.node`, `THIRD_PARTY_NOTICES.md`, plus npm's own `package.json`, `README.md` and `LICENSE`. 12 files, 20.8 MB packed, 58.5 MB unpacked. Maintainer documentation lives in `docs/maintaining.md`, which isn't shipped; the README is written for the package's users. |
| Binaries not stripped | Neither has debug info. Their symbol tables (≈ 5.5 MB each) would save about 1 MB per platform compressed, and keep function names in crash stack traces, which matter for the crash caveat. Kept. |
| **Memory test on macOS: footprint, not RSS** | GitHub's `macos-15` runner failed the 200-render test twice (RSS +270, +353 MB; +50 MB on macOS 26 here, which couldn't reproduce it even with `MallocXzoneEnabled=0` / `MallocNanoZone=0`). `vmmap -summary` at the end: the main malloc zone (`MallocHelperZone`) held 427 MB resident but only 28 MB dirty and 38 MB allocated. Not a leak: the allocator had handed the pages back as reusable, and macOS counts them as resident until it needs them. `malloc_zone_pressure_relief()` after each render changed nothing (tried, removed). So on macOS the test measures the physical footprint (`vmmap`'s "Physical footprint", what Activity Monitor shows), sampled every 20 renders; Linux keeps RSS, as the spec says. The test also reports RSS after a full GC and, on macOS when over the limit, the malloc zone table. |
| Publishing | Superseded: see "Publishing on npmjs.com" below. (Step 8 targeted GitHub Packages, which only accepts a scope equal to the repository owner.) |

## Integration helpers (step 9)

`tools/render-cli.ts` (render + encode with sharp) and `examples/adonis-job.ts` (an
`@adonisjs/queue` job that renders and uploads a WebP), with the job's render-and-encode part in
`examples/mockup-renderer.ts` so it runs and is tested without Adonis.

| Topic | Finding |
| --- | --- |
| **Done check, on real templates** | The check names `tshirt-shading.psd` and `art-square.png`, which are still missing (`docs/blockers.md`). It ran instead on the spec owner's production mockups (private; scratch copies with the smart object, named "Change Poster", renamed to the same-length `@design:frame`): the 6 landscape frame templates (2000×1600, perspective smart object in multiply over a photo) with a 9591×6816 JPEG artwork, as `node tools/render-cli.ts <template> <art.jpg> out.webp`. **0.56–0.59 s per run**, process start to file written (load 10 ms, replace ≈ 330 ms, composite 21 ms, WebP encode 132 ms; the rest is starting Node and loading sharp and the addon). Against the WebP renders Photoshop made from the same templates and artwork: **0.001–0.15% of pixels differ** (golden threshold 0.5%); side by side they are the same. |
| CLI slots | `<slot>=<artwork>` names a slot; a bare artwork goes into `--slot`, or else into the template's only slot, found with one `inspect()` (≈ 10 ms). Several slots and a bare artwork: exit 2 with the slot names. A template without slots goes to `render()` as `default`, which rejects with `no_design_slot`. |
| CLI output | Format from the extension through sharp: WebP / JPEG / AVIF at `--quality` (88, the spec's example), PNG, TIFF (LZW). JPEG is flattened on white. `--max-size` shrinks with `fit: 'inside'` and never enlarges. The output folder is created. Exit 0 done, 1 render or write failed (`error <code>: …` for a `PsdError`), 2 bad arguments. |
| `@adonisjs/queue` | The official package (AdonisJS 7.6+, marked experimental). A job extends `Job<Payload>` and implements `execute()` (not `handle`); `static options: JobOptions` sets `queue`, `maxRetries`, `timeout`; `failed(error)` runs once retries are used up. There is no error type that skips retries, so the job **returns normally on a `PsdError` other than `internal`** (the same input fails the same way every time) and throws everything else. |
| Addon only in the worker | Dispatching (`RenderMockup.dispatch(...)`) imports the job file in the HTTP process, so the job imports the renderer (and with it the addon) inside `execute()`. Checked: importing the job file leaves `psd_native.node` unloaded; the first `execute()` loads it. |
| Template cache | `render()` reads files, so templates (large, reused) are kept on local disk, named by a hash of the Drive key and its `etag` (`disk.getMetaData`), with the key's extension. Downloads stream to a `.partial` file renamed into place. Artwork goes to a temporary file (extension kept: OIIO picks its reader by it first), removed afterwards. |
| How the job was checked | Not in a real Adonis app. Type-checked against stand-in declarations shaped on the documented APIs (Job, JobOptions, Drive's `use`/`put`/`getStream`/`getMetaData`, logger), and run end to end through a loader hook that swaps in fakes (queue, logger, a Drive disk over a folder): render + upload with `contentType: 'image/webp'`; a second job reuses the cached template (1 download for 2 renders); `artwork_invalid` and `slot_not_found` finish without a retry; artwork missing from storage throws (retried); no temporary files left. |
| Self-reference | The examples import `@auxiox/psd-node` by name, which Node and TypeScript resolve to this package's own `dist/` through `exports`. Renaming the package means changing these imports too. |
| Tests | `test/unit/render-cli.test.ts` (7 tests, runs the CLI as a process; its PNG output is byte-identical to `render()`'s pixels) and `test/unit/mockup-renderer.test.ts` (3). Both run in CI on both platforms. |

## Publishing on npmjs.com

The package is `@auxiox/psd-node` on npmjs.com: public, MIT. (The spec's `@yourshop` scope was a
placeholder; the spec file keeps it.)

| Topic | Finding |
| --- | --- |
| Trusted publishing | The `package` job publishes with npm's trusted publishing (OIDC, `id-token: write`; npm 11.5.1+, which Node 24 ships). No npm token is stored: npm's granular write tokens expire within 90 days, and npm has announced the end of direct publishing with them (January 2027). The publisher configuration on npmjs.com names the GitHub user, the repository and `prebuild.yml`; `package.json`'s `repository.url` must match the repository. |
| First version by hand | A trusted publisher can only be added to a package that already exists, so 0.1.0 was published from a logged-in machine, using the `.tgz` the `package` job built on `main` (both prebuilds, checked). A trusted publisher that hasn't published within 2 days of being added expires and has to be recreated. |
| Provenance | npm only generates provenance for public source repositories. This one was private until 2026-12-23; now it is public, and trusted publishing adds provenance without `--provenance`. |
| Licence notices | MIT, BSD, Apache-2.0 and the rest require their notices with binary distributions, so the package carries `THIRD_PARTY_NOTICES.md` (generated by `tools/third-party-notices.mjs`). What is linked, checked against the binaries: PhotoshopAPI with compressed-image, which bundles c-blosc2 (with its own BloscLZ, FastLZ, LZ4, Zstd and Bitshuffle; zlib is turned off by `DEACTIVATE_ZLIB`) and nlohmann/json; simdutf and mio; node-addon-api; and 23 vcpkg ports per platform. **The platforms differ:** minizip-ng's `openssl` feature pulls OpenSSL 3 into the Linux binary only (macOS uses the system Security framework), and sse2neon is only built for Apple Silicon. The licence files of the ports both platforms share are byte-identical. |
| Notices can't drift | Both CI builds run `tools/third-party-notices.mjs --check` on their vcpkg install tree: a port (name and version) missing from the committed file fails the build. |
| Eigen | MPL-2.0, header-only, unmodified. For binary distribution MPL-2.0 asks to tell recipients where the source is; the notice points to the upstream 3.4.0 tag. |

## Pre-release review (0.1.0)

Before the first npm release, the Node-API layer and the C++ core were reviewed for correctness and
error handling (two separate reviews). What changed:

| Finding | Fix |
| --- | --- |
| Terminating a `worker_threads` worker during a render aborted the process. The promise was settled after the worker's environment was gone; with `SetError`, node-addon-api builds the JS `Error` before `OnError` runs, and that can throw too. | `PromiseWorker` keeps the failure in C++ (`failure_`) and settles only in `OnOK`, catching anything settling throws. `NODE_API_SWALLOW_UNTHROWABLE_EXCEPTIONS` is defined. `test/unit/worker-threads.test.ts` terminates workers mid-render (and `process.exit`s inside them) in a child process. |
| `parallel_rows` called `std::terminate` when a thread couldn't be created or a row function threw (`bad_alloc` in a blur). | The first exception is kept and rethrown after every thread is joined; when thread creation fails, the remaining rows run on the calling thread. |
| Layer, mask and artboard rectangles come from the file and weren't checked: a small file could make the core allocate far more than the canvas (16 bytes a pixel). | `to_pixels` keeps only the part of a layer on the canvas; masks keep the canvas plus the feather's reach (3 x radius + 4 px); artboards are cut to the canvas. Covered by a render test with a layer and a mask that start off the canvas. |
| A replaced smart object's own canvas (`original_width/height`) wasn't held to a limit; the artwork is fitted at that size. | Over `maxEdge` rejects with `too_large`, with the layer path. |
| Mask feather was unbounded (an infinite or huge value overflowed the blur). | Finite values are held to 0–1000 px (Photoshop's range); anything else is 0. |
| NaN in 32-bit channels passed `std::clamp` and spread through everything composited over it. | Stored values go through `unit()`: NaN becomes 0. |
| `int32` overflow in rectangle arithmetic (`right - left` of records, `rect_of`, `mask_at`, `multiply_masks`), and an unchecked double-to-`int64` conversion of warp triangle bounds. | 64-bit arithmetic held to range; triangles with a non-finite corner are skipped and their bounds are held to just past the canvas before conversion. |
| A skipped adjustment layer was hidden, so layers clipped to it disappeared. | It is now a full-canvas layer with fill 0: it draws nothing but stays the clipping base, so clipped layers show inside its mask. That is how Photoshop clips to adjustment layers; not yet measured against a stored composite. The corpus results are unchanged (51 pass, the 1 known FAIL). A layer that draws nothing (opacity x fill = 0) is left out of clip groups, and `inspect`'s blend-mode warnings now follow `draw_stack()` exactly (clipped layers on a hidden base no longer warn). |
| `tools/sanitize.sh` set the old `PSD_NATIVE_PREBUILD`, so after the rename it silently tested the ordinary build. | The variable name is derived from `package.json`, and `tools/test-asan.mjs` stops unless the instrumented build would load. |
| Unsupported platforms got node-gyp-build's bare "No native build was found". | `lib/index.ts` names the supported platforms and keeps the original error as `cause`. |
| Request validation: objects from another realm and class instances were rejected; `fit: null`, sparse `background` arrays passed. | Fixed in `lib/index.ts`, with tests. |

Left as they are, with the reasoning:

- **ICC profiles** are ignored, in documents and in artwork: values are composited as they are stored
  and the output isn't converted. Checked for artwork: a PNG tagged Display P3 renders the same bytes as
  the same pixels untagged. The README says so under Limitations.
- **Soft light** follows the W3C formula. Photoshop's may differ slightly; checking needs a stored
  composite that uses it.
- **Memory while PhotoshopAPI reads a document** isn't bounded by the limits: it decodes every
  layer's channels at their declared size. The README tells users to render untrusted files in a
  worker with a memory limit.
- **Layerless documents** (only the merged image) reject with `no_design_slot`, or with `internal` when
  the layer and mask section has length 0 (PhotoshopAPI reads past it and fails to parse). ag-psd writes
  an empty layer into such files, so those open and render blank. PhotoshopAPI doesn't read the
  merged-image section. Its `FileSection` offsets would let the core read it later.
- **`render({ slots: {} })`** now composites any layered document, with or without `@design`
  layers (asked for during the review); asking for a slot the document doesn't have still rejects.

## Sanitizers (step 6)

`tools/sanitize.sh` builds with `-DPSD_SANITIZE=ON` (ASan + UBSan, `-g`) and runs the core tests,
the PhotoshopAPI corpus through `psd_cli` (as-is and `--self-replace`), and the whole Node test
suite against an instrumented addon (`<PACKAGE NAME>_PREBUILD`, now `@AUXIOX/PSD_NODE_PREBUILD`, points
`node-gyp-build` at `build-asan-node/`; `tools/test-asan.mjs` stops if the ordinary build would load,
which is what happened unnoticed after the package was renamed, until the pre-release review).

- Preloading Clang's ASan runtime into Node takes two workarounds. Node's official macOS binary is
  signed with the hardened runtime, which ignores `DYLD_INSERT_LIBRARIES`, so the script runs an
  ad hoc re-signed copy (`build-asan-node/node`). And dyld removes `DYLD_INSERT_LIBRARIES` from a
  process's environment once it has used it, so `node --test`'s child processes would start
  without it ("Interceptors are not working ... loaded too late"); `tools/test-asan.mjs` puts it
  back and starts the suite through `node:test`'s `run()`.

- The flags are set before `add_subdirectory(deps/PhotoshopAPI)`, so PhotoshopAPI and what it builds
  from source (c-blosc2, compressed-image) are instrumented. Until step 6 they were set after it and
  only our code was. vcpkg's prebuilt libraries (OpenImageIO, libpng, libjpeg, libwebp) and Node are not.
- `detect_container_overflow=0`: inlined `std::vector` code shared between instrumented and plain
  C++ (here OpenImageIO's plugin table) gives false container-overflow reports; ASan's own hint for
  mixed builds. Every other check stays on, with `halt_on_error=1` for both sanitizers.
- LeakSanitizer isn't available on macOS; leaks are covered by the 200-render RSS test instead.
  Under ASan that test still runs but doesn't check RSS (freed memory sits in ASan's quarantine).

Extra runs in step 6, through the ASan `psd_cli` (`render --self-replace`), 11 templates (corpus and
generated, PSD and PSB, 8/16/32-bit, linked, adjustment layers):

| Run | Result |
| --- | --- |
| Truncated at 70 points each (770 files) | All rendered (cut in the merged-image section) or failed with a clean error; no reports, no hangs. Rerun after both fixes below: 94 rendered, 671 `internal`, 5 `smart_object_linked`; no reports |
| 1–8 random bytes changed, 660 + 2,750 files (two seeds) | First run found a heap overflow in PackBits decoding (2 files), fixed by patch 0007, and the c-blosc2 init race (3 files), fixed in `init_libraries()`. Rerun of both seeds after the fixes: 3,002 rendered, 146 `internal`, 253 `smart_object_linked` (a damaged link record), 8 `no_design_slot`, 1 `too_large`; no reports, no signals, no hangs |
| The same unmodified files, 8 at once | Before the blosc2 fix: 1 crash in 1,000, then 3 in 2,500. After it: 0 in 2,500 |

## Logging

`Logger::getInstance()` is a singleton that prints to **`std::cout`** and defaults to severity
`Debug`, so file loads print lines like `Unknown tagged block key extn encountered`.
`PSAPI_LOG_ERROR` prints the message **and then throws `std::runtime_error(message)`**; this is how
most library errors surface. `PSAPI_SET_SEVERITY_ERROR` (call once) silences info and warnings;
errors are still echoed to stdout once before the throw. Setting a severity above `Error` would
also stop the throw, so don't. Patch 0001 adds `Logger::setQuiet(true)`, which stops the echo
(the throw is unchanged); the core calls it once before the first load.

## Confirmed API (v0.9.1)

### Document

| Name | Notes |
| --- | --- |
| `LayeredFile<T>::read(path)` | `T` is `bpp8_t` / `bpp16_t` / `bpp32_t` and must match the file's depth, or it throws. Read the 26-byte header first to choose `T`. |
| `PhotoshopFile::read(File&, ProgressCallback&)` + `LayeredFile<T>(std::unique_ptr<PhotoshopFile>, path)` | What `read()` does internally. Lets us look at raw layer records (`m_LayerMaskInfo.m_LayerInfo`) before the layered view is built. |
| `file.width()`, `height()`, `bitdepth()`, `colormode()`, `dpi()` | |
| `file.layers()` | Top-level layers, **top of the Layers panel first**. Composite in reverse. |
| `file.flat_layers()`, `find_layer(path)`, `find_layer_as<T, Type>(path, file)`, `linked_layers()` | |

### Every layer (`Layer<T>`, `MaskMixin<T>`)

| Name | Notes |
| --- | --- |
| `name()`, `blendmode()` (`Enum::BlendMode`), `visible()`, `clipping_mask()` | |
| `opacity()` | float 0..1 (stored as uint8). |
| `fill()` | float 0..1. **Returns 0 when the layer has no `iOpa` tagged block, but Photoshop's default is 100%.** Absent and a real 0% can't be told apart through this API. |
| `width()`, `height()`, `center_x()`, `center_y()`, `top_left_x()`, `top_left_y()` | Document pixels; floats for the position. |
| `has_mask()`, `get_mask()`, `mask_bbox()`, `mask_disabled()`, `mask_default_color()`, `mask_density()`, `mask_feather()`, `mask_relative_to_layer()` | Pixel (raster) mask. `get_mask()` is `mask_width() × mask_height()`, placed at `mask_bbox()` in document coordinates; `mask_default_color()` (0 or 255) applies outside it. |
| `m_UnparsedBlocks` (protected) | Tagged blocks without a parser, e.g. effects. |
| `m_UnparsedImageData` (protected) | **The stored pixels of text, shape and adjustment/fill layers.** No public getter. |

Layer types, from `_Impl::identify_layer_type` (`LayeredFile/Impl/LayeredFileImpl.cpp`):
section divider → `GroupLayer` / `ArtboardLayer` / `SectionDividerLayer`; `TySh`/`Txt2` →
`TextLayer`; `lrPlaced`/`lrPlacedData` → `SmartObjectLayer`; any `adj*` key → `AdjustmentLayer`
(this **includes Solid Color, Gradient and Pattern fill layers**); vector blocks → `ShapeLayer`;
anything else → `ImageLayer`.

Effects keys: `lfx2` → `TaggedBlockKey::lrObjectBasedFXInfo`, `lrFX` → `fxLayer`. `lmfx`
(multiple effects of one kind) is not mapped and arrives as `Unknown`.

### Groups and pixels

| Name | Notes |
| --- | --- |
| `GroupLayer<T>::layers()` | Children, top first. `collapsed()`. Blend mode `Passthrough` by default. |
| `ImageLayer<T>::get_image_data()` | `std::unordered_map<int, std::vector<T>>`: keys 0, 1, 2 = R, G, B; -1 = alpha; -2 = mask. Each channel is `width() × height()`. Also `get_channel(int)`. |
| 16-bit values | Stored 0..65535 in the file (Photoshop's internal 0..32768 is not what's on disk). OpenImageIO-decoded content is also 0..65535, so they agree. |
| 32-bit values | float, linear. |

### Smart objects (`SmartObjectLayer<T>`)

| Name | Notes |
| --- | --- |
| `replace(path, link_externally = false)` | Inserts the file as new linked data and keeps transform and warp (it rescales the warp points by new-size ÷ old-size). **No longer used**: the core renders the warp itself (see below), so nothing is written to disk. |
| `original_width()`, `original_height()` | Size of the linked content. Artwork is fitted to this size. |
| `linked_externally()` | true when the content is a file on disk (`LinkedLayerType::external`), not embedded. |
| `filename()`, `hash()`, `filepath()` | `filename()` is empty for layers read from a file. Instances of one content share `hash()`. |
| `get_image_data()` / `get_channel()` | Re-renders through PhotoshopAPI's warp engine, layer-sized (`width() × height()`) at `top_left_x/y()`. Slow (see quirks); not used by the core. |
| `get_original_image_data()` | Full-resolution content. Throws for externally linked content. For embedded `.psd`/`.psb` content it is the embedded file's composite, which is a **white placeholder** when that file was saved without "Maximize compatibility". |
| `warp()` → `SmartObject::Warp`; `warp().surface()` → `Geometry::BezierSurface` | The surface already includes the affine and perspective (non-affine) transforms (`get_transformed_source_points()`). `BezierSurface::bias_uv(u, v)` then `evaluate(u', v')` gives the canvas position of content UV (u, v); `bias_uv` handles quilt slices. Wrong for a perspective transform without a custom warp: see quirk 13. |
| `warp()`, `move()`, `rotate()`, `scale()`, `transform(Eigen::Matrix3d)`, `reset_transform()`, `reset_warp()` | |

Supported transforms: affine, perspective (non-affine), Edit → Transform → Warp (simple and
quilt). **Not supported:** Puppet Warp and Edit → Perspective Warp (stored as smart filters).

Embedded `.psd`/`.psb` content (Photoshop's default when you convert a layer to a smart object) is
read by PhotoshopAPI's own mini reader; it throws if the embedded file's bit depth differs from the
document's.

### Raw layer records (`PhotoshopFile`, read before the layered view)

| Name | Notes |
| --- | --- |
| `psapi::File(path)` / `psapi::File(std::vector<uint8_t>)` | Reader over a file or a byte buffer. `ReadBinaryData<T>(file)` reads one big-endian value. |
| `PhotoshopFile::m_LayerMaskInfo` → `m_LayerInfo` (`LayerInfo`) | `m_LayerRecords` and `m_ChannelImageData`, index-aligned, **top of the panel first**. 16- and 32-bit files: the records are in `m_AdditionalLayerInfo`'s `Lr16TaggedBlock` / `Lr32TaggedBlock` (`m_Data` is a `LayerInfo`). |
| `LayerRecord::m_Left/m_Top/m_Right/m_Bottom` | The colour and alpha channels' pixel rectangle. |
| `LayerRecord::m_LayerMaskData` → `m_LayerMask`, `m_VectorMask` (`LayerMask`) | Rectangles, default colour, disabled flag, density and feather (`m_UserMaskDensity` / `m_UserMaskFeather` for a pixel mask, `m_VectorMaskDensity` / `m_VectorMaskFeather` for a vector mask; `std::optional`). With a vector mask, `m_VectorMask` describes channel -2 and `m_LayerMask` the real mask (-3). |
| `AdditionalLayerInfo::getTaggedBlock<B>(Key)` / `get_tagged_block<B>()` | Look up a tagged block by key or by type. **`BlendFillTaggedBlock` (`iOpa`) is only found by type.** Used: `LrSectionTaggedBlock` (`m_Type == Enum::SectionDivider::BoundingSection` marks a group's end), `Key::lrTypeTool` (text), `lrPlaced`/`lrPlacedData` (smart object), `lrArtboard` (`artb`/`artd`/`abdd`, a descriptor), `lrTransparencyShapesLayer` (`tsly`, patch 0005), `lrBlendClippingElements` (`clbl`). Generic blocks come back as `TaggedBlock` with the raw bytes in `m_Data`. |
| `ChannelImageData::getChannelIndex(Enum::ChannelIDInfo)` / `extract_image_ptr(id)` | Take a channel (`std::unique_ptr<channel_wrapper>`, compressed in memory) out of the record before the layered view is built. `ChannelIDInfo{Enum::ChannelID::RealUserSuppliedLayerMask, -3}` is the real mask. |
| `Descriptors::Descriptor::read(file)`, `at<T>(key)`, `get<T>(key, default)`, `contains(key)` | Action descriptors (after a 4-byte version, 16). Artboards: `artboardRect` (`Top `, `Left`, `Btom`, `Rght`), `artboardBackgroundType`, `Clr ` (`Rd  `, `Grn `, `Bl  `). |
| `Layer::mask_position()` | Mask centre; see quirk 7. |
| `ImageLayer::channel_indices(bool include_mask)` | Indices present, for the per-channel fallback when `get_image_data()` refuses mismatched channel sizes. |

## Quirks the core works around

1. **Fill ambiguity.** `fill()` = 0 when the `iOpa` block is missing. The core checks the raw
   layer record for the block (`get_tagged_block<BlendFillTaggedBlock>()`, by type: the key-based
   lookup misses it).
2. **Smart object pixels are re-rendered, not read.** On load PhotoshopAPI throws away the pixels
   Photoshop stored for each smart object. The core captures the stored pixels (channels 0, 1, 2,
   -1) from the raw records before the layered view is built and uses them for every smart object
   it doesn't replace.
3. **PhotoshopAPI's warp renderer is slow and soft.** Per channel it decompresses the content,
   does 16 octree mesh lookups per pixel and recompresses the result: ~250 ms for a 320×320
   smart object, ~1.2 s for 1488×1339. It also blurs 1:1 placements, aliases past 4× shrinking and
   needs ≥ 40 px content (`mesh()` throws below 2 divisions). The core renders warps itself
   (`src/warp.cc`): it evaluates `warp().surface()` on a grid (about one cell per 8 canvas pixels),
   rasterises the triangles with 4×4 coverage samples per pixel and filters the content in
   premultiplied space — colour samples pulled towards the pixel centre by 1/scale (exact at 1:1),
   a sharp bicubic pre-shrink (Keys a = −1) when the content is shrunk, bicubic reads (same
   kernel) at full resolution, mip levels beyond that. 20–85× faster, and closer to Photoshop
   (see step 2 results).
4. **Text / shape / fill-layer pixels** are only in the protected `m_UnparsedImageData`, and
   `TextLayer` never takes its channels at all. The core reads the stored channels from the raw
   records (member-pointer access idiom, no patch).
5. **Indexed colour** files fail to load ("does not contain any layers"). Map to
   `unsupported_color_mode` from the header before loading.
6. **16- and 32-bit layer records** live in the `Lr16` / `Lr32` tagged block, not in the layer info
   section; read records from there for those depths.
7. **`mask_bbox()` is offset**: its minimum is the mask's centre. The core takes mask rectangles
   from the raw record (or centre − size / 2).
8. **Channel -2 vs -3.** With both a vector mask and a pixel mask, -2 is Photoshop's rendering of
   vector × pixel mask (what Photoshop composites) and -3 is the "real" user mask. The core
   composites -2 only (patch 0003 decodes both with the right rectangles). Density is not baked
   into -2; feather is applied by the core.
9. **Artboards** were parsed as plain layers, dropping everything after them (patch 0004).
10. **`tsly`** (Transparency Shapes Layer) had no key (patch 0005).
11. **Damaged channel data** threw inside parallel loops and aborted the process (patch 0002).
12. **Some files still fail to parse** (mapped to `internal`): psd-tools' `0layers.psd`,
    `1layer.psd`, `2layers.psd`, `transparentbg-gimp.psd` (GIMP/old writers),
    `mask-parameters-no-real-channel.psd`, `placedLayer.psd` (`originalPath`),
    `smart-object-slice.psd` (`nonAffineTransform` descriptor), `group-clipping.psd`
    (`unordered_map::at`, a clipped group as the clip base).
13. **`Warp::surface()` bends perspective transforms.** It runs the warp's Bézier control points
    through the perspective and evaluates the surface from them, which isn't a projective mapping:
    the content's middle lands several pixels off on a strong perspective. Photoshop maps content
    through the exact homography of the transform's corners when the warp grid is regular (no
    custom warp), and only projects the control points when there is a custom warp. The core does
    the same (`warp_mesh_of` in `src/psd_document.cc`: control points evenly spaced, tolerance
    1e-4 × size → `create_homography_matrix(affine, non_affine) ×
    create_homography_matrix(unit square, affine)`; otherwise `surface()`).
14. **Truncated or damaged files hung or aborted the process** (patch 0006). A file cut inside a
    tagged block made `AdditionalLayerInfo::read` retry the same block forever (it treats every
    exception as "unknown block, skip it"), and `PascalString::read` was `noexcept` while reading
    from the file, so a cut inside an image resource called `std::terminate`. Checked with 749
    truncation points over 7 corpus files: every `inspect` and `render` now ends in a result or
    `internal`.

## Photoshop behaviours measured against stored composites

Each was confirmed by rendering psd-tools' and PhotoshopAPI's test files and comparing with the
composite Photoshop stored in the file (`test/golden/self-composite.mjs`).

| Behaviour | What Photoshop does |
| --- | --- |
| Colour model | Straight-alpha compositing, W3C blend formula (backdrop alpha mixes blend result and source colour). 32-bit: linear light. |
| Clip groups | Default ("Blend Clipped Layers as Group", `clbl` = 1): clipped layers are composited atop the base inside an isolated group. `clbl` = 0: each clipped layer blends with the backdrop directly, limited to the base's shape. |
| Transparency Shapes Layer off (`tsly` = 0) | In independent clip mode the clip shape is the base's mask only (everywhere if it has none), not its alpha. |
| Pass-through group as a clip base | The group is drawn pass-through, then the clipped layers blend atop the result with weight min(1, w / backdrop alpha), w = source alpha × clipped opacity × shape × base opacity. |
| Group opacity, fill, mask | Pass-through groups lerp against the backdrop by opacity × fill × mask. Isolated groups fold fill × mask into alpha. Group fill multiplies like opacity. |
| Mask feather | Gaussian with sigma = feather radius (MAE < 0.11/255 against stored composites). Done as three box blurs. |
| Vivid light | At 0 and 1 the source wins (0 → 0, 1 → 1). |
| Hard mix | At 0 and 1 the backdrop wins; otherwise a + b ≥ 1. |
| Color dodge / burn | W3C order at the extremes. |
| Artboards | Background colour (type 1 white, 2 black, 3 transparent, 4 custom `Clr `) under the content, everything clipped to `artboardRect`. Outside all artboards stays transparent. |
| Smart object shrinking | Sharper than Catmull-Rom ("Bicubic Sharper"). Against 54 downscaled smart objects (8.4× smaller), Keys a = −1 gave alpha MAE 0.84/255 vs 1.07 for Lanczos-3. |
| Perspective transform, no custom warp | Exact homography of the four transform corners (quirk 13). Measured on 12 production frame mockups: region MAE 8–39 → 2.3–14.7 once the core matched it. |
| Placing and scaling artwork to fill a smart object's canvas | The art keeps its exact scale and centre (not snapped to whole pixels). Against 36 Photoshop renders: exact 7.23 region MAE, the earlier whole-pixel rounding 7.57, floor-snapped offsets 9.06. |

## Step 1 gate results

`psd_cli layers` loads every document in `PhotoshopTest/documents` (8/16/32-bit, PSD and PSB,
RGB, CMYK, grayscale, groups, masks, text, smart objects) in 0.5–30 ms, except the two indexed
files (expected).

**Warp and transform fidelity after `replace()`.** `tools/spike/gate.mjs` takes every smart object
in `PhotoshopTest/documents/SmartObjects/smart_objects_transformed.psd` (made in Photoshop, with
Photoshop's per-layer exports in `reference/`), extracts its original content, `replace()`s the
smart object with that content, renders the layer and diffs it against Photoshop's export
(pixelmatch, threshold 0.1, % of covered pixels):

| Layer | No replace | After replace |
| --- | ---: | ---: |
| control | 0.00% | 0.00% |
| rotation | 0.29% | 0.29% |
| perspective_transform | 0.21% | 0.21% |
| simple_warp/no_bbox_change | 0.20% | 0.20% |
| simple_warp/bbox_change | 0.03% | 0.05% |
| simple_warp/no_bbox_change_perspective_warp | 0.22% | 0.22% |
| simple_warp/bbox_change_perspective_warp | 0.00% | 0.00% |
| quilt_warp/no_bbox_change | 0.08% | 0.08% |
| quilt_warp/bbox_change | 0.11% | 0.10% |
| quilt_warp/no_bbox_change_perspective_transform | 0.00% | 0.00% |
| quilt_warp/bbox_change_perspective_transform | 0.14% | 0.01% |

All within the 0.5% golden threshold (warps are allowed 1.5%). Replacing the warped layer of
`PhotoshopExamples/SmartObjects/SmartObject.psd` (4096² content) with a 1024² labelled grid gives a
render whose grid follows the original warp cell for cell. `mug-warp.psd` itself isn't available
yet, so these Photoshop-made files stand in for it.

**Performance.** Rendering that warped 1488×1339 layer takes ~1.2 s on the M5 Pro (4 channels ×
16 mesh lookups per pixel). It will dominate `replaceMs` for large warped slots. *(Step 2 replaced
this renderer: the same layer now takes ~150 ms including the 4096² content decode.)*

## Step 2 results

**Ground truth.** The spec fixtures aren't available yet (see `docs/blockers.md`), so step 2 was
checked against Photoshop's own stored composites in two corpora: PhotoshopAPI's
`PhotoshopTest/documents` (71 files) and psd-tools' test files (655 files, MIT). Files without a real
composite (all transparent, or flat white / black / magenta placeholders) are skipped.
`node test/golden/self-composite.mjs <dir>` renders each template as is (`psd_cli render <psd> -`)
and compares; pixelmatch threshold 0.1, pass at ≤ 0.5%.

| Corpus | Pass | Fail | Not comparable |
| --- | ---: | ---: | --- |
| PhotoshopAPI (71) | 51 | 1 (pattern overlay effect) | 12 CMYK / grayscale / indexed (`unsupported_color_mode`, expected), 7 placeholders |
| psd-tools (655) | 222 | 320 | 84 errors (69 non-RGB, 7 `no_design_slot`, 8 parse failures, see quirk 12), 20 placeholders, 9 unreadable references |

The psd-tools failures, by cause:

- 165 layer effects and 42 adjustment layers: out of v1 scope; the warnings are emitted.
- 107 "fill-scaled" special blend modes: color burn, color dodge, linear burn, linear dodge and
  vivid light with fill < 100%. Photoshop's result is stronger than an alpha mix there. **Known
  gap**: not implemented, and no warning is emitted; the README lists it under
  Limitations.
- 1 dissolve (unsupported; warns).
- 5 others: `layer_mask_data.psd/.psb` (synthetic; its composite doesn't match its base colour),
  `mask-density-layervectormask.psd` (vector and pixel mask with different densities; channel -2
  can't express it), `mask-feather-fill-21.psd` and `mask-feather-fill-selection-21.psd`.

Every RGB blend-mode file passes at 0% except dissolve; every artboard file and every
clipping-order file without effects passes.

**Smart object replacement.** `--self-replace` re-renders every smart object from its own embedded
content through the core's warp renderer (the `replace()` path), so the composite must still match:

| File | Stored pixels | Self-replaced |
| --- | ---: | ---: |
| `smart_objects_transformed.psd` (11 instances: control, rotation, perspective, simple and quilt warps) | 0% | 0.003% |
| `PhotoshopExamples/SmartObjects/SmartObject.psd` (4096² content, strong warp) | — | 1.26% (warp limit 1.5%) |
| psd-tools `rgb-blend-modes.psd` (54 instances shrunk 8.4×, under amplifying modes) | 0.046% | 0.88% |

The other differences are embedded `.psb` content saved without "Maximize compatibility" (its
composite reads as white, so self-replace can't be compared). End to end: replacing the `@design`
slot of a renamed copy of `smart_objects_transformed.psd` with the smart object's own content gives
0.003% mismatch and MAE 0.23/255; artwork with a transparent margin shows no fringe.

**Speed (M5 Pro).** That 11-instance template renders in load 25 ms + replace 45 ms + composite
3 ms (replace was 2.8 s with PhotoshopAPI's renderer).

### Real mockups against Photoshop's own renders

A private set of 12 production frame mockups (2000×1600, one perspective-transformed smart object
in multiply over a photo) with about 10,800 WebP renders made by Photoshop from a batch
ExtendScript: it opens the smart object, places the artwork, scales it to fill the inner canvas
(scale = max, centred), saves, and exports WebP quality 90. 36 renders (3 artworks per template, 6
artworks, 6,782–11,880 px wide JPEGs) were rendered with `psd_cli render … --slot-layer <name>
--fit cover` and compared with Photoshop's WebP over the whole image. "Region" = pixels where
Photoshop's render differs from the bare template (the artwork area).

| Change | Pass (≤ 0.5%) | Region MAE /255 | High-frequency energy vs Photoshop |
| --- | ---: | ---: | ---: |
| Step 2 as committed (`surface()` mesh) | 0/36 | 8–39 | |
| Exact homography (quirk 13) | 6/36 | 7.57 | 61% |
| Artwork placed at exact (fractional) position | 7/36 | 7.23 | |
| Bicubic reads in the warp renderer (current) | **14/36** | **6.85** | 84% |

Flat artwork passes (5 of 6 renders of a woodblock print). Detailed artwork (engravings, stipple,
brushwork) fails at 0.53–5.5% (median 1.46%), but the renders look the same side by side; zoomed
crops show the same detail and position. What is left:

- WebP q90 alone costs region MAE 2.8 on these images (our render re-encoded vs itself), so even a
  perfect render would sit near 2.8. Ours vs Photoshop is 8.2 on the failing renders.
- Residual offsets of up to 0.5 px in mixed directions per template (best-fit shift of the
  artwork region), so not one rounding rule. Photoshop's resampling of the placed art is the
  likely source.
- Photoshop is still somewhat sharper (84% of its high-frequency energy).

Sweeps that didn't help (or helped less than noise): bilinear vs bicubic a = −0.5 / −1 reads,
pre-shrink to the mean / max / no on-canvas size, Lanczos-3 vs bicubic a = −1 for fitting the
artwork, floor-snapped placement. All six artworks are tagged sRGB IEC 61966-2.1 and the mean
colour bias is < 1/255 per channel (tone fit: Photoshop = 0.96–1.01 × ours), so colour management
isn't a factor here.

Timings per render: load ≈ 9 ms, replace ≈ 390 ms, composite ≈ 18 ms. Replace is almost all JPEG
decoding: a 11,880 × 16,820 artwork is 200 MP, 3.2 GB as float RGBA (step 6 should decode
artwork straight to the size it's needed at).

**Internal hooks used for this** (not public API): `RenderRequest::slot_layer` treats a smart
object with exactly that layer name as slot `default` (these templates name it "Change Poster", not
`@design`; see `docs/api-changes.md`). `psd_cli render` takes it as `--slot-layer NAME`, plus
`--max-edge px` and `--max-bytes n` for the limits (the artwork exceeds the 10,000 px default).
