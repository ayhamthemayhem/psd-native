// A worker thread that is terminated, or exits, while its renders and inspects are still running
// must not take the process down. (Settling their promises then fails because the worker's
// environment is gone; an exception out of that used to reach std::terminate and abort the whole
// process: Piscina, Vitest's thread pool and any recycled worker hit it.) The scenario runs in a
// child process, so a regression fails this test instead of killing the test runner.
import assert from 'node:assert/strict'
import { execFile } from 'node:child_process'
import { rmSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { after, before, test } from 'node:test'
import { fileURLToPath } from 'node:url'
import { promisify } from 'node:util'

import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const DIST = fileURLToPath(new URL('../../dist/index.js', import.meta.url))
const run = promisify(execFile)
/** Under tools/sanitize.sh the child needs the ASan runtime too (see tools/test-asan.mjs). */
const env = { ...process.env, ...(process.env.PSD_ASAN_RUNTIME ? { DYLD_INSERT_LIBRARIES: process.env.PSD_ASAN_RUNTIME } : {}) }

// The worker: starts renders and inspects, then (mode 'exit') calls process.exit while they run.
const WORKER = `
import { parentPort, workerData as w } from 'node:worker_threads'
const m = await import(w.dist)
for (let i = 0; i < 4; i++) {
  m.render({ templatePath: w.poster, slots: { default: { artworkPath: w.art } } }).catch(() => {})
  m.inspect(w.poster).catch(() => {})
}
parentPort.postMessage('started')
if (w.exitAfter !== undefined) setTimeout(() => process.exit(0), w.exitAfter)
`

// The child process: runs workers and ends them at different points of their renders.
const MAIN = `
import { Worker } from 'node:worker_threads'
const [workerFile, dist, poster, art] = process.argv.slice(2)
for (const delay of [0, 20, 60]) {
  for (const mode of ['terminate', 'exit']) {
    const exitAfter = mode === 'exit' ? delay : undefined
    const worker = new Worker(workerFile, { workerData: { dist, poster, art, exitAfter } })
    const exited = new Promise((resolve) => worker.once('exit', resolve))
    await new Promise((resolve) => worker.once('message', resolve))
    if (mode === 'terminate') {
      await new Promise((resolve) => setTimeout(resolve, delay))
      await worker.terminate()
    }
    await exited
  }
}
console.log('alive')
`

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

test('a worker thread terminated or exiting mid-render leaves the process running', async () => {
  const workerFile = join(f.dir, 'render-worker.mjs')
  const mainFile = join(f.dir, 'terminate-workers.mjs')
  writeFileSync(workerFile, WORKER)
  writeFileSync(mainFile, MAIN)
  const { stdout } = await run(process.execPath, [mainFile, workerFile, DIST, f.poster, f.artPoster], { env })
  assert.equal(stdout.trim(), 'alive')
})
