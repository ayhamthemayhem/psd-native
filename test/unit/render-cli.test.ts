// tools/render-cli.ts, run as a separate process the way it is used.
import assert from 'node:assert/strict'
import { execFile } from 'node:child_process'
import { mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { after, before, describe, test } from 'node:test'

import sharp from 'sharp'

import { render } from '../../dist/index.js'
import { fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const CLI = fileURLToPath(new URL('../../tools/render-cli.ts', import.meta.url))

interface Run {
  code: number
  stdout: string
  stderr: string
}

// Under tools/test-asan.mjs the addon is instrumented, and the CLI needs the ASan runtime preloaded.
// dyld drops DYLD_INSERT_LIBRARIES from this process's environment once used, so put it back.
const env = process.env.PSD_ASAN_RUNTIME ? { ...process.env, DYLD_INSERT_LIBRARIES: process.env.PSD_ASAN_RUNTIME } : process.env

function cli(...args: string[]): Promise<Run> {
  return new Promise((resolve) => {
    execFile(process.execPath, [CLI, ...args], { env }, (error, stdout, stderr) => {
      resolve({ code: error ? (typeof error.code === 'number' ? error.code : -1) : 0, stdout, stderr })
    })
  })
}

let f: Fixtures
let out: string
before(async () => {
  f = await fixtures()
  out = mkdtempSync(join(tmpdir(), 'psd-native-cli-'))
})
after(() => rmSync(out, { recursive: true, force: true }))

describe('render-cli', () => {
  test('renders into the template\'s only slot and writes WebP', async () => {
    const file = join(out, 'poster.webp')
    const r = await cli(f.poster, f.artPoster, file)
    assert.equal(r.code, 0, r.stderr)
    assert.match(r.stdout, /poster\.webp: 1200×1600 webp, .* \| load \d+ ms, replace \d+ ms, composite \d+ ms, encode \d+ ms/)
    const meta = await sharp(file).metadata()
    assert.deepEqual([meta.format, meta.width, meta.height], ['webp', 1200, 1600])
  })

  test('PNG output holds exactly the pixels render() returns', async () => {
    const file = join(out, 'poster.png')
    const r = await cli(f.poster, f.artPoster, file)
    assert.equal(r.code, 0, r.stderr)
    const expected = await render({ templatePath: f.poster, slots: { default: { artworkPath: f.artPoster } } })
    const { data, info } = await sharp(file).ensureAlpha().raw().toBuffer({ resolveWithObject: true })
    assert.deepEqual([info.width, info.height, info.channels], [expected.width, expected.height, 4])
    assert.ok(data.equals(expected.data), 'pixels differ from render()')
  })

  test('slot=artwork fills named slots; --fit, --hide and --max-size apply', async () => {
    const file = join(out, 'sub', 'dir', 'two.jpg') // missing folders are created
    const r = await cli(f.twoSlots, `left=${f.artWide}`, `right=${f.artJpeg}`, file, '--fit', 'contain', '--hide', 'Shirt', '--max-size', '50', '--json')
    assert.equal(r.code, 0, r.stderr)
    const summary = JSON.parse(r.stdout)
    assert.deepEqual(summary.slots, ['left', 'right'])
    assert.deepEqual([summary.width, summary.height, summary.format], [50, 25, 'jpeg'])
    for (const key of ['loadMs', 'replaceMs', 'compositeMs', 'encodeMs', 'totalMs']) assert.equal(typeof summary.timings[key], 'number')
    const meta = await sharp(file).metadata()
    assert.deepEqual([meta.format, meta.width, meta.height], ['jpeg', 50, 25])
  })

  test('a bare artwork needs --slot when the template has several slots', async () => {
    const r = await cli(f.twoSlots, f.artWide, join(out, 'x.png'))
    assert.equal(r.code, 2)
    assert.match(r.stderr, /2 slots \((right, left|left, right)\): pick one with --slot/)
    const ok = await cli(f.twoSlots, f.artWide, join(out, 'right.png'), '--slot', 'right')
    assert.equal(ok.code, 0, ok.stderr)
  })

  test('--inspect lists slots and warnings', async () => {
    const r = await cli(f.design, '--inspect', '--json')
    assert.equal(r.code, 0, r.stderr)
    const info = JSON.parse(r.stdout)
    assert.deepEqual(info.slots.map((s: { name: string }) => s.name).sort(), ['back-of-shirt', 'default', 'front-warped-artwork'])
    const text = await cli(f.effects, '--inspect')
    assert.equal(text.code, 0, text.stderr)
    assert.match(text.stdout, /warning layer_effects_ignored: /)
  })

  test('template and artwork problems exit 1 with the error code', async () => {
    const cases: Array<[string[], RegExp]> = [
      [[f.poster, f.missing, join(out, 'x.webp')], /^error file_not_found: /],
      [[f.poster, f.artText, join(out, 'x.webp')], /^error artwork_invalid: /],
      [[f.flat, f.artJpeg, join(out, 'x.webp')], /^error no_design_slot: /],
      [[f.poster, `back=${f.artJpeg}`, join(out, 'x.webp')], /^error slot_not_found: /],
      [[f.poster, f.artBig, join(out, 'x.webp'), '--max-edge', '100'], /^error too_large: /],
    ]
    for (const [args, message] of cases) {
      const r = await cli(...args)
      assert.equal(r.code, 1, `${args.join(' ')}: ${r.stderr}`)
      assert.match(r.stderr, message)
    }
  })

  test('bad arguments exit 2', async () => {
    const cases: string[][] = [
      [f.poster, f.artPoster, join(out, 'x.gif')],
      [f.poster, f.artPoster, join(out, 'x.webp'), '--fit', 'fill'],
      [f.poster, f.artPoster, join(out, 'x.webp'), '--quality', '0'],
      [f.poster, f.artPoster, join(out, 'x.webp'), '--bogus'],
      [f.poster, join(out, 'x.webp')],
      [f.poster, f.artPoster, f.artWide, join(out, 'x.webp')],
    ]
    for (const args of cases) {
      const r = await cli(...args)
      assert.equal(r.code, 2, `${args.join(' ')}: ${r.stderr}`)
      assert.match(r.stderr, /Run with --help for usage/)
    }
    const help = await cli('--help')
    assert.equal(help.code, 0)
    assert.match(help.stdout, /^Usage:/)
  })
})
