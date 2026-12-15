# Patches to deps/PhotoshopAPI

CMake applies every `photoshopapi-*.patch` here, in file-name order, to the submodule at configure time (and skips any that are already applied). The submodule is set to `ignore = dirty` so the patched working tree doesn't show as a change.

| Patch | Why |
|---|---|
| `photoshopapi-0001-quiet-logger.patch` | `PSAPI_LOG_ERROR` always prints to stdout before it throws, and some errors are expected and caught inside the library (for example unknown tagged blocks like `vmsk`). An addon must not write to the host's stdout. The patch adds `Logger::setQuiet(bool)`; error throwing is unchanged. |
| `photoshopapi-0002-safe-parallel.patch` | An exception that escapes a `std::for_each(std::execution::par…)` body calls `std::terminate`. PhotoshopAPI throws inside such loops on damaged data (e.g. `DecompressRLE` "Size of compressed data is not what was expected"), which aborted the whole process (30 psd-tools test files did this). The patch adds `Util/SafeParallel.h` (`psapi_safe::for_each`: runs under `par`, keeps the first exception, rethrows it on the calling thread) and routes all 38 call sites through it. Remaining risk: the nested `thirdparty/compressed-image` still has 4 parallel loops over in-memory buffers; only `std::bad_alloc` could escape there. |
| `photoshopapi-0003-mask-records.patch` | Two layer-mask bugs. (1) Channel -2 was always decoded with `m_LayerMask`'s rectangle, so a layer whose only mask is a vector mask (its rectangle is in `m_VectorMask`) was decoded with the layer's size: an RLE size error, i.e. the template wouldn't open. (2) `LayerMaskData::read` only read mask parameters when `size() <= 28` (that size includes the 4-byte length), so a mask with a feather lost its parameters, and with both masks the parameter and "real mask" blocks were read in the wrong order for some files. Now reads in psd-tools' order (rect, color, flags, real block if length >= 36, parameters if flag bit 4, padding) and always ends at the section end. Fixed 30 psd-tools test files that wouldn't open. |
| `photoshopapi-0004-artboard-group.patch` | Artboards were parsed as a plain `Layer`, not as a group, so everything after an artboard in the layer list was lost from the tree. Makes `GroupLayer` non-`final` and adds `ArtboardLayer : GroupLayer` (constructors inherited), so artboards keep their children and `dynamic_pointer_cast<GroupLayer>` matches them. |
| `photoshopapi-0005-tsly-key.patch` | Maps the `tsly` tagged block ("Transparency Shapes Layer") to a new `TaggedBlockKey::lrTransparencyShapesLayer`, so its value can be read. With the option off, a clipping base's clip shape is its mask alone, not its pixels' alpha. |

Each patch is a diff on top of all the patches before it. To refresh patch N after a submodule bump:

1. Reset the submodule: `git -C deps/PhotoshopAPI checkout -- .` and delete files the patches added (`PhotoshopAPI/src/Util/SafeParallel.h`).
2. Apply patches 1 to N-1 (`git -C deps/PhotoshopAPI apply ../../patches/<patch>`), then stage them: `git -C deps/PhotoshopAPI add -A`.
3. Apply patch N with `git apply --3way` and fix the conflicts. `git add -N` any new file, then write the patch with `git -C deps/PhotoshopAPI diff > patches/<patch N>`. The diff is against the staged tree, so it holds patch N only.
4. Unstage (`git -C deps/PhotoshopAPI reset`) and re-apply the later patches the same way.
5. Check the chain: extract the pristine submodule (`git -C deps/PhotoshopAPI archive HEAD | tar -x -C <empty dir>`), `git apply` every patch there in order, and compare with the working tree.
