# Maintaining @auxiox/psd-node

Building, testing and releasing the package, the tools in this repository that aren't part of the
package (the render CLI and the Adonis job example), and updating PhotoshopAPI. The user-facing
documentation is the [README](../README.md).

- [Building from source](#building-from-source) · [Tests](#tests) ·
  [Command line](#rendering-from-the-command-line) · [Adonis example](#adonis-queue-job-example) ·
  [CI and releases](#ci-and-releases) · [Updating PhotoshopAPI](#updating-photoshopapi) ·
  [Third-party notices](#third-party-notices) · [Other documents](#other-documents)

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
  `npm test` sets `MALLOC_ARENA_MAX=2` for them, so memory glibc keeps after it is freed doesn't
  count as growth (see `docs/photoshopapi-notes.md`).
- Most test templates are generated at test time from PhotoshopAPI's test files
  (`test/helpers/fixtures.ts`), so the suite needs nothing outside the repo.

## Rendering from the command line

`tools/render-cli.ts` inspects a document, or fills its slots and renders it, from a checkout of this
repository (after `npm run build`; it isn't part of the package). Use it to check a document or to
script renders. It needs an image for at least one slot; to render a document as it is, call
`render()` with `slots: {}`.

```sh
node tools/render-cli.ts poster.psd art.png out.webp               # the document's only slot
node tools/render-cli.ts two-slots.psb front=a.png back=b.jpg out.png --fit contain
node tools/render-cli.ts poster.psd art.png out.jpg --max-size 2000 --quality 85
node tools/render-cli.ts poster.psd --inspect                      # size, slots, warnings
```

The output format follows the extension (`.webp`, `.png`, `.jpg`, `.avif`, `.tiff`; JPEG turns
transparency white). It prints the size and where the time went, plus any template warnings:

```
out.webp: 2000×1600 webp, 228 KB | load 10 ms, replace 329 ms, composite 21 ms, encode 132 ms | 562 ms since the process started
```

Other options: `--slot <name>` (where a bare image goes), `--hide <layerPath>` (repeatable), `--max-edge`/`--max-bytes` (the limits; artwork
over 10,000 px a side needs `--max-edge`), `--json` for a machine-readable result. Exit code 1 means
the render or the output failed (`error <code>: ...` when the template or artwork was rejected), 2
bad arguments. `--help` lists everything.

## Adonis queue job example

`examples/adonis-job.ts` is a complete job for [`@adonisjs/queue`](https://docs.adonisjs.com/guides/digging-deeper/queues)
(AdonisJS 7.6+; the package is experimental, so pin its version) that shows how to render in a
queue worker. Its use case is a mockup: it puts an image into a template's slot and uploads the result
as WebP with [Drive](https://docs.adonisjs.com/guides/digging-deeper/drive). It goes in the app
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

- **psd-node is imported inside `execute()`**, not at the top of the file. Dispatching imports the
  job file in the HTTP process, which must never load the addon (see "Render in a worker process" in the README).
- **Templates are kept on local disk** between jobs (`render()` reads files), named by the
  storage key and its etag, so a template replaced in storage is fetched again. Downloads land in a
  temporary file that is renamed into place, so parallel jobs never read half a template. Old copies
  stay: clear the folder (`MOCKUP_TEMPLATE_CACHE`, default under the OS temp dir) on deploy.
- **Template and artwork problems are not retried**: a `PsdError` other than `internal` fails the
  same way every time, so the job logs it and finishes (that is where to mark the mockup as failed
  and show the user `error.code`). Storage, network and `internal` errors are thrown, and the
  queue retries them (`maxRetries: 2`).
- Output: WebP, quality 88, at most 2000 px a side.

## CI and releases

**GitHub Actions is paused**: the workflow only runs when started by hand, and releases are made from
the maintainer's Mac.

### Releasing from this computer

Needs Docker running, for the Linux binary. Bump `version` in `package.json` first; it is compiled into
both binaries.

```sh
npm ci
npm run build && build/psd_core_tests && npm test       # macOS: build and test
npm run package:prebuild                                # prebuilds/darwin-arm64
docker build --platform linux/amd64 -f docker/Dockerfile.build \
  --output type=local,dest=prebuilds .                  # Linux: build, test, prebuilds/linux-x64
npm run build:ts
node tools/check-pack.mjs                               # both binaries are there, nothing else is
npm login                                               # an npm account in the auxiox org
npm publish --access public
```

On an Apple Silicon Mac the Linux build runs under emulation, so it is slow and heavy. Versions
published this way have no provenance statement.

### The paused workflow

With its automatic triggers restored, `.github/workflows/prebuild.yml` runs on every pull request and every push to `main` (the runs on
`main` fill the caches that pull requests start from):

- `darwin-arm64` on `macos-15`: build, core tests, `npm test`, prebuild.
- `linux-x64` on `ubuntu-24.04`: `docker/Dockerfile.build` (build and every test inside
  `node:24-bookworm`), exporting the prebuild.
- Both check that `THIRD_PARTY_NOTICES.md` lists every vcpkg library they built
  (`tools/third-party-notices.mjs --check`).
- `package`: puts both prebuilds next to `dist/`, checks the package holds only `dist/`, the
  two binaries, `package.json`, `README.md`, `LICENSE` and `THIRD_PARTY_NOTICES.md` (`tools/check-pack.mjs`), loads the Linux
  binary from that layout and uploads the `.tgz`.

The package is published to npmjs.com as `@auxiox/psd-node` (public, MIT). To release: bump
`version` in `package.json`, merge, then tag `v<version>` on `main` and push the tag. The same
workflow runs, and the `package` job publishes the `.tgz` it checked. It publishes through npm's
**trusted publishing**: npm accepts the job's GitHub OIDC token, so there is no npm token in the
repository. That needs a trusted publisher on the package's settings page on npmjs.com (GitHub
Actions; user `ayhamthemayhem`, repository `psd-node`, workflow `prebuild.yml`), or
`npm trust github @auxiox/psd-node --repo ayhamthemayhem/psd-node --file prebuild.yml`. A
trusted publisher that hasn't published within 2 days of being added expires, so add it just before
the release that will use it.

A version can also be published by hand, from the `.tgz` the `package` job built on `main`; then don't
push its tag, or the workflow tries to publish it again and fails. The first version under a new name
has to be published this way, because trusted publishing only works for a package that already exists:

```sh
gh run download <run id> -n package                         # auxiox-psd-node-<version>.tgz
npm login                                                    # an npm account in the auxiox org
npm publish ./auxiox-psd-node-<version>.tgz --access public
```

The repository is public, so npm adds a provenance statement to versions the workflow publishes; ones
published by hand have none. Up to 0.1.0 the package was called `@auxiox/psd-native`; the C++ code and
the binary's file name (`psd_native.node`) keep that name.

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
6. **Regenerate `THIRD_PARTY_NOTICES.md`** (next section). CI fails when a library it builds is
   missing from it.
7. Commit the submodule pointer, patches, `vcpkg.json`, the pinned ports, notes and notices together.

## Third-party notices

The prebuilt binaries statically link PhotoshopAPI and everything it uses; their licences require
their notices to ship with the binaries, so the package carries `THIRD_PARTY_NOTICES.md`.
`tools/third-party-notices.mjs` generates it from PhotoshopAPI's source tree, node-addon-api and the
licence files vcpkg installs for each platform (how to get the Linux build's files is in the comment
at its top). The platforms differ slightly: OpenSSL (through minizip-ng) is only in the Linux
binary, sse2neon only in the macOS one.

## Other documents

- `docs/photoshopapi-notes.md`: everything confirmed about PhotoshopAPI, the build, the quirks the
  core works around and how they were measured.
- `docs/api-changes.md`: proposed changes to the public API (not made).
- `docs/blockers.md`: open problems.
- `psd-native Node.js addon spec for PhotoshopAPI.md`: the original specification, kept as
  written. It is out of date in places (the placeholder scope `@yourshop`, the mockup-only scope, the
  CI runner); the README and `docs/photoshopapi-notes.md` say how things are now.
