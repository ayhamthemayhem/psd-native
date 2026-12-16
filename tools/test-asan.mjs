// Runs the Node test suite with every test process preloading Clang's ASan runtime (used by
// tools/sanitize.sh). `node --test` can't do this: dyld removes DYLD_INSERT_LIBRARIES from a
// process's environment once it has used it, so the test runner's child processes would start
// without it and load the instrumented addon "too late". This script puts it back before the
// children are spawned.
//
//   PSD_ASAN_RUNTIME=<libclang_rt.asan_osx_dynamic.dylib> <unhardened node> tools/test-asan.mjs
import { run } from 'node:test'
import { spec } from 'node:test/reporters'

const runtime = process.env.PSD_ASAN_RUNTIME
if (!runtime) throw new Error('PSD_ASAN_RUNTIME must name the ASan runtime dylib')
process.env.DYLD_INSERT_LIBRARIES = runtime

const stream = run({ globPatterns: ['test/unit/**/*.test.ts', 'test/golden/**/*.test.ts', 'test/stress/**/*.test.ts'] })
stream.on('test:fail', () => {
  process.exitCode = 1
})
stream.compose(spec).pipe(process.stdout)
