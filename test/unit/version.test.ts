import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import test from 'node:test'

import { version } from '../../dist/index.js'

test('version() reports the package, PhotoshopAPI and Node-API versions', () => {
  const pkg = JSON.parse(readFileSync(new URL('../../package.json', import.meta.url), 'utf8'))
  const v = version()
  assert.deepEqual(Object.keys(v).sort(), ['addon', 'napi', 'photoshopApi'])
  assert.equal(v.addon, pkg.version)
  assert.match(v.photoshopApi, /^\d+\.\d+\.\d+$/)
  assert.equal(v.napi, 9)
  assert.ok(v.napi <= Number(process.versions.napi), 'this Node provides the Node-API version the binary needs')
})
