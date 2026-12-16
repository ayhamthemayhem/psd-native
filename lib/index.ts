// Public API of @yourshop/psd-native: input validation, loading the native binary, error mapping.
import { createRequire } from 'node:module'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

import type { FitMode, InspectResult, PsdErrorCode, RenderRequest, RenderResult } from './types.js'

export type * from './types.js'

/** Limits checked before any pixel data is decoded. Defaults: 500 MB, 10,000 px. */
interface LimitOptions {
  maxBytes?: number
  maxEdge?: number
}

// The request as the binary takes it: slots as an array, defaults filled in.
interface NativeRenderRequest {
  templatePath: string
  slots: Array<{ name: string; artworkPath: string; fit: FitMode; background?: [number, number, number, number] }>
  hideLayers: string[]
}

// What the binary exports (src/addon.cc). Its errors are plain Errors with `code` / `layerPath`.
interface NativeAddon {
  version(): { addon: string; photoshopApi: string; napi: number }
  inspect(templatePath: string, opts: LimitOptions): Promise<InspectResult>
  render(request: NativeRenderRequest, opts: LimitOptions): Promise<RenderResult>
}

const require = createRequire(import.meta.url)
const root = join(dirname(fileURLToPath(import.meta.url)), '..')
const native = require('node-gyp-build')(root) as NativeAddon // prebuilds/<platform>-<arch>/ or build/Release/

const ERROR_CODES: ReadonlySet<string> = new Set<PsdErrorCode>([
  'file_not_found',
  'not_a_psd',
  'unsupported_color_mode',
  'too_large',
  'no_design_slot',
  'slot_not_found',
  'artwork_invalid',
  'smart_object_linked',
  'internal',
])

/** A template or artwork problem. `code` says which; `layerPath` names the layer when there is one. */
export class PsdError extends Error {
  readonly code: PsdErrorCode
  declare readonly layerPath?: string

  constructor(code: PsdErrorCode, message: string, options?: { layerPath?: string; cause?: unknown }) {
    super(message, options?.cause === undefined ? undefined : { cause: options.cause })
    this.name = 'PsdError'
    this.code = code
    if (options?.layerPath !== undefined) Object.defineProperty(this, 'layerPath', { value: options.layerPath, enumerable: true })
  }
}

/** Versions of this package, the PhotoshopAPI release it was built with, and the Node-API version it needs. */
export function version(): { addon: string; photoshopApi: string; napi: number } {
  return native.version()
}

/** Size, bit depth, `@design` slots and warnings of a template. Reads the file off the main thread. */
export async function inspect(templatePath: string, opts?: LimitOptions): Promise<InspectResult> {
  const path = checkPath('templatePath', templatePath)
  const limits = checkLimits(opts)
  try {
    return await native.inspect(path, limits)
  } catch (error) {
    throw toPsdError(error)
  }
}

/**
 * Replace the requested slots with artwork, composite every visible layer and return 8-bit RGBA
 * pixels (sRGB, straight alpha). Slots the request doesn't name keep their contents. Runs off the
 * main thread; `data` is the native buffer itself (no copy).
 */
export async function render(request: RenderRequest, opts?: LimitOptions): Promise<RenderResult> {
  const req = checkRequest(request)
  const limits = checkLimits(opts)
  try {
    return await native.render(req, limits)
  } catch (error) {
    throw toPsdError(error)
  }
}

// --- validation (TypeError, before any native code runs) ---

const FIT_MODES: ReadonlySet<unknown> = new Set<FitMode>(['cover', 'contain', 'stretch'])

function isPlainObject(value: unknown): value is Record<string, unknown> {
  if (value === null || typeof value !== 'object' || Array.isArray(value)) return false
  const proto = Object.getPrototypeOf(value)
  return proto === Object.prototype || proto === null
}

function checkRequest(request: unknown): NativeRenderRequest {
  if (!isPlainObject(request)) throw new TypeError('request must be an object')
  const templatePath = checkPath('request.templatePath', request.templatePath)
  if (!isPlainObject(request.slots)) throw new TypeError('request.slots must be an object (slot name -> SlotInput)')
  const slots: NativeRenderRequest['slots'] = []
  for (const [name, input] of Object.entries(request.slots)) {
    const where = `request.slots[${JSON.stringify(name)}]`
    if (!isPlainObject(input)) throw new TypeError(`${where} must be an object`)
    const artworkPath = checkPath(`${where}.artworkPath`, input.artworkPath)
    const fit = input.fit ?? 'cover'
    if (!FIT_MODES.has(fit)) throw new TypeError(`${where}.fit must be 'cover', 'contain' or 'stretch'`)
    const entry: NativeRenderRequest['slots'][number] = { name, artworkPath, fit: fit as FitMode }
    if (input.background !== undefined) entry.background = checkBackground(`${where}.background`, input.background)
    slots.push(entry)
  }
  let hideLayers: string[] = []
  if (request.hideLayers !== undefined) {
    if (!Array.isArray(request.hideLayers) || !request.hideLayers.every((h) => typeof h === 'string')) {
      throw new TypeError('request.hideLayers must be an array of strings')
    }
    hideLayers = [...request.hideLayers]
  }
  return { templatePath, slots, hideLayers }
}

function checkBackground(name: string, value: unknown): [number, number, number, number] {
  if (!Array.isArray(value) || value.length !== 4 || !value.every((c) => Number.isInteger(c) && c >= 0 && c <= 255)) {
    throw new TypeError(`${name} must be [r, g, b, a] with whole numbers 0-255`)
  }
  return [value[0], value[1], value[2], value[3]]
}

function checkPath(name: string, value: unknown): string {
  if (typeof value !== 'string' || value.length === 0) throw new TypeError(`${name} must be a non-empty string`)
  if (value.includes('\0')) throw new TypeError(`${name} must not contain NUL characters`)
  return value
}

function checkPositiveInt(name: string, value: unknown, max: number): number {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < 1 || value > max) {
    throw new TypeError(`${name} must be a positive whole number`)
  }
  return value
}

function checkLimits(opts: unknown): LimitOptions {
  if (opts === undefined) return {}
  if (opts === null || typeof opts !== 'object' || Array.isArray(opts)) throw new TypeError('opts must be an object')
  const { maxBytes, maxEdge } = opts as Record<string, unknown>
  const limits: LimitOptions = {}
  if (maxBytes !== undefined) limits.maxBytes = checkPositiveInt('opts.maxBytes', maxBytes, Number.MAX_SAFE_INTEGER)
  if (maxEdge !== undefined) limits.maxEdge = checkPositiveInt('opts.maxEdge', maxEdge, 0xffffffff)
  return limits
}

// --- native errors -> PsdError ---

function toPsdError(error: unknown): unknown {
  if (error instanceof PsdError || error instanceof TypeError) return error
  if (error instanceof Error) {
    const { code, layerPath } = error as Error & { code?: unknown; layerPath?: unknown }
    return new PsdError(typeof code === 'string' && ERROR_CODES.has(code) ? (code as PsdErrorCode) : 'internal', error.message, {
      layerPath: typeof layerPath === 'string' ? layerPath : undefined,
      cause: error,
    })
  }
  return new PsdError('internal', String(error), { cause: error })
}
