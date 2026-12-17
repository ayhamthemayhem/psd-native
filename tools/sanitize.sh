#!/usr/bin/env bash
# Sanitizer run (macOS): AddressSanitizer + UndefinedBehaviorSanitizer over the core tests, the
# PhotoshopAPI corpus through psd_cli, and the whole Node test suite against an instrumented addon.
# Any sanitizer report stops the run with a non-zero exit.
#
#   tools/sanitize.sh            # builds build-asan/ (psd_cli, core tests) and build-asan-node/ (addon)
#
# What is instrumented: our code, PhotoshopAPI and the libraries it builds from source (c-blosc2,
# compressed-image). vcpkg's prebuilt dependencies (OpenImageIO, libpng, libjpeg, ...) are not, and
# Node itself is not. Mixing instrumented and plain C++ gives false "container-overflow" reports
# from inlined std::vector code, so that one check is off; every other ASan check stays on.
set -euo pipefail
cd "$(dirname "$0")/.."

export ASAN_OPTIONS=halt_on_error=1:detect_stack_use_after_return=1:detect_container_overflow=0
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

echo "== build: core, psd_cli, core tests"
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSD_SANITIZE=ON > /dev/null
cmake --build build-asan

echo "== core tests"
./build-asan/psd_core_tests

echo "== PhotoshopAPI corpus through psd_cli (as-is, then every smart object re-rendered)"
# The corpus has 1 known compositing FAIL (see docs/photoshopapi-notes.md), so the script's exit
# code isn't used. A sanitizer report aborts psd_cli: a render error that isn't a clean
# "error: <code>: ..." exit.
out=$(mktemp -d)
for mode in "" --self-replace; do
  node test/golden/self-composite.mjs --cli build-asan/psd_cli --out "$out" --json "$out/r.json" $mode \
    deps/PhotoshopAPI/PhotoshopTest/documents | tail -1 || true
  node -e '
    const rows = [].concat(JSON.parse(require("fs").readFileSync(process.argv[1], "utf8")));
    const bad = rows.flat().filter((r) => r.status === "render-error" && !/^error: \w+:/.test(r.note ?? ""));
    for (const r of bad) console.error("not a clean error:", r.file, r.note);
    process.exit(bad.length ? 1 : 0);' "$out/r.json"
done
rm -rf "$out"

echo "== build: addon"
npx cmake-js compile -O build-asan-node/build --CDPSD_SANITIZE=ON --CDCMAKE_BUILD_TYPE=Release > /dev/null

echo "== Node test suite against the instrumented addon"
# The ASan runtime must be preloaded (DYLD_INSERT_LIBRARIES) into every test process. Node's
# official macOS binary has the hardened runtime, which ignores DYLD_* variables, so use a copy
# re-signed ad hoc. node-gyp-build loads <dir>/build/Release/*.node when
# <PACKAGE NAME>_PREBUILD names <dir>; tools/test-asan.mjs passes the runtime on to each test file.
asan_rt=$(dirname "$(xcrun -f clang)")/../lib/clang
asan_rt=$(find "$asan_rt" -name libclang_rt.asan_osx_dynamic.dylib | head -1)
cp "$(command -v node)" build-asan-node/node
codesign --force -s - build-asan-node/node 2> /dev/null
npm run build:ts > /dev/null
# The variable's name follows the package name (node-gyp-build: name upper-cased, '-' -> '_').
prebuild_var=$(node -p "require('./package.json').name.toUpperCase().replace(/-/g, '_') + '_PREBUILD'")
env "$prebuild_var=$PWD/build-asan-node" PSD_ASAN_RUNTIME="$asan_rt" PSD_NATIVE_SANITIZED=1 \
  build-asan-node/node tools/test-asan.mjs

echo "== sanitizers: clean"
