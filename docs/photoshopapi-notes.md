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
| Why our own `vcpkg.json` | (1) **fmt 11.0.2 (the submodule's pin) does not compile under Apple Clang 21**: OpenImageIO links `fmt::fmt-header-only`, which sets `FMT_HEADER_ONLY=1`, and `fmt/format-inl.h` then fails with "call to consteval function ... is not a constant expression". fmt 11.2.0 compiles. (2) `openimageio[webp]` so artwork can be WebP (the default port reads PNG, JPEG, TIFF, EXR, not WebP). Same baseline (`e3ed418`, 2025-10-31) and other overrides as the submodule. **Re-check both when bumping the submodule.** |
| Triplets | `cmake/triplets/{arm64-osx,x64-linux,arm64-linux}-psd.cmake`: static, release-only (halves the dependency build), macOS deployment target 13.5. Picked from `uname -m` in `CMakeLists.txt`. |
| Flags it adds (PUBLIC) | `-O3`; `-fexperimental-library` on AppleClang (for `std::execution`); **`-mavx2` on x86-64 when the compiler accepts it**, so the linux-x64 binary needs an AVX2 CPU (Intel Haswell / AMD Excavator, 2013+). |
| PIC | The target sets `POSITION_INDEPENDENT_CODE` on itself and on `blosc2_static`; we also set `CMAKE_POSITION_INDEPENDENT_CODE ON` globally. |
| Build time (Apple M5 Pro, 18 cores) | vcpkg dependencies cold: **86 s** with the release-only triplet (148 s with the default debug+release triplet). PhotoshopAPI + spike: ~25 s. vcpkg's binary cache (`~/.cache/vcpkg/archives`) makes later configures take seconds. |
| Noise | CMake 4 deprecation warning from `thirdparty/mio`; libc++ PSTL "loop not vectorized" warnings. Harmless. |

## Library-internal threading

- 16 source files use `std::execution::par` / `par_unseq` (channel compression, warp rendering,
  OpenImageIO decode). On macOS, libc++'s PSTL backend is **libdispatch (GCD)**, which uses every
  core and isn't capped by us. On Linux, libstdc++ uses TBB if its headers are present, otherwise
  runs serially (to confirm in step 7).
- Channels are stored compressed in memory with blosc2 (`compressed-image`), which has its own
  `nthreads` setting per channel.
- So total threads ≈ libuv workers × the GCD pool. Keep render concurrency low (README).

## Logging

`Logger::getInstance()` is a singleton that prints to **`std::cout`** and defaults to severity
`Debug`, so file loads print lines like `Unknown tagged block key extn encountered`.
`PSAPI_LOG_ERROR` prints the message **and then throws `std::runtime_error(message)`**; this is how
most library errors surface. `PSAPI_SET_SEVERITY_ERROR` (call once) silences info and warnings;
errors are still echoed to stdout once before the throw. Setting a severity above `Error` would
also stop the throw, so don't.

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
| `replace(path, link_externally = false)` | Inserts the file as new linked data and **keeps transform and warp**. It rescales the warp points by new-size ÷ old-size, so **fit the artwork to `original_width()` × `original_height()` first** to keep the slot geometry exact. Reads the whole file into memory, so the temp file can be deleted right after. |
| `original_width()`, `original_height()` | Size of the linked content. |
| `linked_externally()` | true when the content is a file on disk (`LinkedLayerType::external`), not embedded. |
| `filename()`, `hash()`, `filepath()` | `filename()` is empty for layers read from a file. |
| `get_image_data()` / `get_channel()` | **Re-renders through PhotoshopAPI's warp engine**, layer-sized (`width() × height()`) at `top_left_x/y()`. See quirks. |
| `get_original_image_data()` | Full-resolution content. |
| `warp()`, `move()`, `rotate()`, `scale()`, `transform(Eigen::Matrix3d)`, `reset_transform()`, `reset_warp()` | |

Supported transforms: affine, perspective (non-affine), Edit → Transform → Warp (simple and
quilt). **Not supported:** Puppet Warp and Edit → Perspective Warp (stored as smart filters).

Embedded `.psd`/`.psb` content (Photoshop's default when you convert a layer to a smart object) is
read by PhotoshopAPI's own mini reader; it throws if the embedded file's bit depth differs from the
document's.

## Quirks the core works around

1. **Fill ambiguity.** `fill()` = 0 when the `iOpa` block is missing. The core checks the raw
   layer record for the block itself.
2. **Smart object pixels are re-rendered, not read.** On load PhotoshopAPI throws away the
   pixels Photoshop stored for each smart object, so even untouched smart objects go through its
   warp engine (close to Photoshop, but not exact; see the gate table). The core captures the
   stored pixels from the raw records before the layered view is built, and uses them for every
   smart object it doesn't replace.
3. **Warp edge colour.** The warp averages 4×4 bilinear samples per pixel and counts misses as 0,
   in every channel separately. Edge pixels therefore get colour × coverage *and*
   alpha × coverage, which composites too dark. The core writes **premultiplied** colour into the
   replacement file and divides by alpha after the render, which is exactly right.
4. **uint8 truncation.** The warp casts with `static_cast<T>`, not rounding (≈ −0.5 LSB bias in
   8-bit).
5. **Text / shape / fill-layer pixels** are only in the protected `m_UnparsedImageData`. Read via
   the standard member-pointer access idiom from a derived helper (no library patch).
6. **Indexed colour** files fail to load ("does not contain any layers"). Map to
   `unsupported_color_mode` from the header before loading.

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
16 mesh lookups per pixel). It will dominate `replaceMs` for large warped slots.
