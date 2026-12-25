// Public API of @auxiox/psd-node.
import { checkLimits, checkPath, isPlainObject, native, toPsdError } from './native.js'
import type { NativeRenderRequest } from './native.js'
import type { FitMode, InspectResult, LimitOptions, RenderRequest, RenderResult } from './types.js'

export type * from './types.js'
export { PsdError } from './native.js'
export { createPsd, openPsd } from './document.js'
export type { Layer, PsdDocument } from './document.js'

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
 * pixels (straight alpha; ICC profiles aren't applied, so sRGB if the document is). Slots the request doesn't name keep their contents. Runs off the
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

function checkRequest(request: unknown): NativeRenderRequest {
  if (!isPlainObject(request)) throw new TypeError('request must be an object')
  const templatePath = checkPath('request.templatePath', request.templatePath)
  if (!isPlainObject(request.slots)) throw new TypeError('request.slots must be an object (slot name -> SlotInput)')
  const slots: NativeRenderRequest['slots'] = []
  for (const [name, input] of Object.entries(request.slots)) {
    const where = `request.slots[${JSON.stringify(name)}]`
    if (!isPlainObject(input)) throw new TypeError(`${where} must be an object`)
    const artworkPath = checkPath(`${where}.artworkPath`, input.artworkPath)
    const fit = input.fit === undefined ? 'cover' : input.fit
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
  const out: number[] = []
  if (Array.isArray(value) && value.length === 4) {
    for (let i = 0; i < 4; i++) {
      const c: unknown = value[i] // indexed, not every(): every() skips the holes of a sparse array
      if (typeof c === 'number' && Number.isInteger(c) && c >= 0 && c <= 255) out.push(c)
    }
  }
  if (out.length !== 4) throw new TypeError(`${name} must be [r, g, b, a] with whole numbers 0-255`)
  return [out[0], out[1], out[2], out[3]]
}
