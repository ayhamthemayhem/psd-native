// Runs the Node test suite with every test process preloading Clang's ASan runtime (used by
// tools/sanitize.sh). `node --test` can't do this: dyld removes DYLD_INSERT_LIBRARIES from a
// process's environment once it has used it, so the test runner's child processes would start
// without it and load the instrumented addon "too late". This script puts it back before the
// children are spawned.
//
//   PSD_ASAN_RUNTIME=<libclang_rt.asan_osx_dynamic.dylib> <unhardened node> tools/test-asan.mjs
import { createRequire } from 'node:module'
import { run } from 'node:test'
import { spec } from 'node:test/reporters'

const runtime = process.env.PSD_ASAN_RUNTIME
if (!runtime) throw new Error('PSD_ASAN_RUNTIME must name the ASan runtime dylib')
process.env.DYLD_INSERT_LIBRARIES = runtime

// Refuse to run against the ordinary build: node-gyp-build must resolve to the instrumented addon
// (tools/sanitize.sh points it there through <PACKAGE NAME>_PREBUILD), or "clean" would mean nothing.
const require = createRequire(import.meta.url)
const root = new URL('..', import.meta.url).pathname
const loaded = require('node-gyp-build').resolve(root)
if (!loaded.includes('/build-asan-node/')) throw new Error(`not the instrumented addon: node-gyp-build resolves ${loaded}`)
console.log(`instrumented addon: ${loaded}`)

const stream = run({ globPatterns: ['test/unit/**/*.test.ts', 'test/golden/**/*.test.ts', 'test/stress/**/*.test.ts'] })
stream.on('test:fail', () => {
  process.exitCode = 1
})
stream.compose(spec).pipe(process.stdout)
