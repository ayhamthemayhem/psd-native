// Public API of @yourshop/psd-native: loads the native binary and wraps it.
import { createRequire } from 'node:module'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

export type * from './types.js'

// What the binary exports (src/addon.cc).
interface NativeAddon {
  version(): { addon: string; photoshopApi: string; napi: number }
}

const require = createRequire(import.meta.url)
const root = join(dirname(fileURLToPath(import.meta.url)), '..')
const native = require('node-gyp-build')(root) as NativeAddon // prebuilds/<platform>-<arch>/ or build/Release/

/** Versions of this package, the PhotoshopAPI release it was built with, and the Node-API version it needs. */
export function version(): { addon: string; photoshopApi: string; napi: number } {
  return native.version()
}
