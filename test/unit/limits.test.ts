// The default limits (500 MB, 10,000 px) for templates and artwork, checked before any pixel data
// is decoded. The over-limit files here are headers only (or sparse), so decoding them would fail
// differently: too_large shows the check came first.
import assert from 'node:assert/strict'
import { closeSync, openSync, rmSync, statSync, writeFileSync, ftruncateSync } from 'node:fs'
import { join } from 'node:path'
import { after, before, describe, test } from 'node:test'
import { crc32, deflateSync } from 'node:zlib'

import { inspect, PsdError, render } from '../../dist/index.js'
import type { PsdErrorCode } from '../../dist/index.js'
import { corpus, fixtures } from '../helpers/fixtures.ts'
import type { Fixtures } from '../helpers/fixtures.ts'

const MB = 1024 * 1024
const DEFAULT_MAX_BYTES = 500 * MB

let f: Fixtures
before(async () => {
  f = await fixtures()
})
after(() => rmSync(f.dir, { recursive: true, force: true }))

async function codeOf(promise: Promise<unknown>): Promise<PsdErrorCode | 'resolved'> {
  try {
    await promise
    return 'resolved'
  } catch (e) {
    assert.ok(e instanceof PsdError, String(e))
    return e.code
  }
}

/** A PSD (version 1) or PSB (version 2) file header and nothing else: 8-bit RGB, 3 channels. */
function headerOnly(name: string, version: 1 | 2, width: number, height: number): string {
  const b = Buffer.alloc(26)
  b.write('8BPS', 0, 'latin1')
  b.writeUInt16BE(version, 4)
  b.writeUInt16BE(3, 12)
  b.writeUInt32BE(height, 14)
  b.writeUInt32BE(width, 18)
  b.writeUInt16BE(8, 22)
  b.writeUInt16BE(3, 24)
  const path = join(f.dir, name)
  writeFileSync(path, b)
  return path
}

/** `head` followed by zeros up to `size` bytes, as a sparse file (no disk space used). */
function sparse(name: string, head: Buffer, size: number): string {
  const path = join(f.dir, name)
  writeFileSync(path, head)
  const fd = openSync(path, 'r+')
  ftruncateSync(fd, size)
  closeSync(fd)
  return path
}

/** A PNG that declares width x height (RGBA) but carries one row of pixel data: a decompression bomb. */
function pngHeader(name: string, width: number, height: number): string {
  const chunk = (type: string, data: Buffer) => {
    const len = Buffer.alloc(4)
    len.writeUInt32BE(data.length)
    const body = Buffer.concat([Buffer.from(type, 'latin1'), data])
    const crc = Buffer.alloc(4)
    crc.writeUInt32BE(crc32(body))
    return Buffer.concat([len, body, crc])
  }
  const ihdr = Buffer.alloc(13)
  ihdr.writeUInt32BE(width, 0)
  ihdr.writeUInt32BE(height, 4)
  ihdr[8] = 8 // bit depth
  ihdr[9] = 6 // RGBA
  const png = Buffer.concat([
    Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
    chunk('IHDR', ihdr),
    chunk('IDAT', deflateSync(Buffer.alloc(1 + Math.min(width, 1000) * 4))),
    chunk('IEND', Buffer.alloc(0)),
  ])
  const path = join(f.dir, name)
  writeFileSync(path, png)
  return path
}

describe('limits: templates', () => {
  test('over 10,000 px is too_large by default, before the file is parsed', async () => {
    const wide = headerOnly('wide.psd', 1, 10_001, 1)
    const tall = headerOnly('tall.psd', 1, 1, 10_001)
    const huge = headerOnly('huge.psb', 2, 300_000, 300_000)
    for (const path of [wide, tall, huge]) {
      assert.equal(await codeOf(inspect(path)), 'too_large')
      assert.equal(await codeOf(render({ templatePath: path, slots: {} })), 'too_large')
    }
    // At the limit, or with the limit raised, the header passes and parsing the empty body fails.
    const edge = headerOnly('edge.psd', 1, 10_000, 10_000)
    assert.notEqual(await codeOf(inspect(edge)), 'too_large')
    assert.notEqual(await codeOf(inspect(wide, { maxEdge: 20_000 })), 'too_large')
  })

  test('over 500 MB is too_large by default', async () => {
    const big = sparse('big.psd', Buffer.from('8BPS'), DEFAULT_MAX_BYTES + 1)
    assert.equal(statSync(big).size, DEFAULT_MAX_BYTES + 1)
    assert.equal(await codeOf(inspect(big)), 'too_large')
    assert.equal(await codeOf(render({ templatePath: big, slots: {} })), 'too_large')
  })

  test('a template within the limits renders', async () => {
    const r = await render({ templatePath: f.twoSlots, slots: {} }, { maxEdge: 200, maxBytes: statSync(f.twoSlots).size })
    assert.equal(r.width, 200)
  })
})

describe('limits: artwork', () => {
  const into = (artworkPath: string, opts?: { maxBytes?: number; maxEdge?: number }) =>
    codeOf(render({ templatePath: f.twoSlots, slots: { left: { artworkPath } } }, opts))

  test('declaring over 10,000 px is too_large by default, before decoding (a decompression bomb)', async () => {
    assert.equal(await into(pngHeader('bomb.png', 100_000, 100_000)), 'too_large')
    assert.equal(await into(pngHeader('wide.png', 10_001, 1)), 'too_large')
    // The same kind of file at 10,000 px gets past the check, then fails to decode.
    assert.equal(await into(pngHeader('edge.png', 10_000, 2)), 'artwork_invalid')
  })

  test('over 500 MB is too_large by default', async () => {
    const big = sparse('big.png', Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), DEFAULT_MAX_BYTES + 1)
    assert.equal(await into(big), 'too_large')
  })

  test('raising maxEdge lets large artwork through', async () => {
    assert.equal(await into(f.artBig, { maxEdge: 599 }), 'too_large')
    assert.equal(await into(f.artBig, { maxEdge: 600 }), 'resolved')
  })
})

test('an empty mask stored with a height of -1 costs no memory', async () => {
  // PhotoshopAPI took the height for 4 billion rows and cleared a 4 GB buffer on every load.
  await inspect(corpus('Masks/Masks_8bit.psd'))
  assert.ok(process.resourceUsage().maxRSS < 1024 * 1024, `peak ${Math.round(process.resourceUsage().maxRSS / 1024)} MB`)
})
