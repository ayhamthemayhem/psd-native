# Pinned vcpkg ports

`vcpkg.json` has no `builtin-baseline`. vcpkg therefore takes every port from the `ports/`
directory of the vcpkg checkout bundled with PhotoshopAPI (`deps/PhotoshopAPI/thirdparty/vcpkg`,
which the submodule pins at its own baseline, `e3ed418`). The overlay ports here replace four of
them with the versions PhotoshopAPI's `vcpkg.json` overrides to:

| Port | Version | Why |
| --- | --- | --- |
| `openimageio` | 3.0.9.1 | PhotoshopAPI's override |
| `fmt` | 11.2.0 | PhotoshopAPI overrides to 11.0.2, which doesn't compile under Apple Clang 21 (`docs/photoshopapi-notes.md`) |
| `libdeflate` | 1.22 | PhotoshopAPI's override |
| `eigen3` | 3.4.0#4 | PhotoshopAPI's override |

(`stduuid` 1.2.3, its fifth override, is what the checkout has.)

This resolves exactly what the baseline plus overrides did (same packages, same vcpkg ABI
hashes), but needs no git history: a baseline and overrides make vcpkg read old port versions
out of its git history. A shallow CI checkout lacks that history, and a Docker build would need
the history in its context, where it changes on every fetch and defeats the layer cache.

`CMakeLists.txt` passes this directory as `VCPKG_OVERLAY_PORTS`; `docker/Dockerfile.build` as
`--overlay-ports`.

## After bumping PhotoshopAPI

Compare the submodule's `vcpkg.json` overrides with the table above, then regenerate (needs the
vcpkg checkout's full history):

```sh
tools/vcpkg-ports.sh openimageio=3.0.9.1 fmt=11.2.0 libdeflate=1.22 eigen3=3.4.0#4
```

Drop a port here when the checkout's own version is the one wanted.
