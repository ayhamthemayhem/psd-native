// Loading the native binary, and what every part of the API shares: argument checks and errors.
import { createRequire } from 'node:module'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

import type {
  FitMode,
  InspectResult,
  LayerProperties,
  LayerType,
  LimitOptions,
  PsdErrorCode,
  RenderResult,
  SaveResult,
} from './types.js'

// The request as the binary takes it: slots as an array, defaults filled in.
export interface NativeRenderRequest {
  templatePath: string
  slots: Array<{ name: string; artworkPath: string; fit: FitMode; background?: [number, number, number, number] }>
  hideLayers: string[]
}

// What the binary exports (src/addon.cc). Its errors are plain Errors with `code` / `layerPath`.
interface NativeAddon {
  version(): { addon: string; photoshopApi: string; napi: number }
  inspect(templatePath: string, opts: LimitOptions): Promise<InspectResult>
  render(request: NativeRenderRequest, opts: LimitOptions): Promise<RenderResult>
  openDocument(path: string, opts: LimitOptions): Promise<NativeDocument>
  createDocument(width: number, height: number, bitDepth: number, psb: boolean, opts: LimitOptions): NativeDocument
}

export interface NativeLayerInfo extends Required<LayerProperties> {
  id: number
  parent: number // 0: the document
  index: number
  type: LayerType
  width: number
  height: number
  children: number[]
}

// An editable document (src/document_object.cc). Layers are numbers; parent 0 is the document.
export interface NativeDocument {
  info(): { width: number; height: number; bitDepth: 8 | 16 | 32; format: 'psd' | 'psb'; layers: number[] }
  layerInfo(id: number): NativeLayerInfo
  find(path: string): number // 0: none
  edit(id: number, properties: LayerProperties): void
  remove(id: number): void
  move(id: number, parent: number, index: number): void
  addGroup(properties: LayerProperties, parent: number, index: number): number
  addImage(
    source: string | { data: Uint8Array; width: number; height: number },
    properties: LayerProperties,
    parent: number,
    index: number,
  ): Promise<number>
  render(): Promise<RenderResult>
  save(path: string): Promise<SaveResult>
}

const require = createRequire(import.meta.url)
const root = join(dirname(fileURLToPath(import.meta.url)), '..')
export const native = loadNative() // prebuilds/<platform>-<arch>/ or build/Release/

function loadNative(): NativeAddon {
  try {
    return require('node-gyp-build')(root) as NativeAddon
  } catch (error) {
    const platform = `${process.platform}-${process.arch}`
    throw new Error(
      `@auxiox/psd-node couldn't load its native binary on ${platform}. It ships binaries for darwin-arm64 ` +
        `(macOS 15+) and linux-x64 (glibc 2.35+, a CPU with AVX2); Alpine/musl, Windows, Intel Macs and ` +
        `Linux arm64 aren't supported. ${error instanceof Error ? error.message : String(error)}`,
      { cause: error },
    )
  }
}

const ERROR_CODES: ReadonlySet<string> = new Set<PsdErrorCode>([
  'file_not_found',
  'not_a_psd',
  'unsupported_color_mode',
  'too_large',
  'no_design_slot',
  'slot_not_found',
  'artwork_invalid',
  'smart_object_linked',
  'layer_not_found',
  'unsupported_edit',
  'write_failed',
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

// --- validation (TypeError, before any native code runs) ---

// An ordinary object: object literals, Object.create(null), class instances and objects from
// another realm (vm contexts, test runners). Not arrays, Maps, Sets, Dates... (`slots` as a Map
// would otherwise be read as having no slots at all). Only own enumerable properties are read.
export function isPlainObject(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && Object.prototype.toString.call(value) === '[object Object]'
}

export function checkPath(name: string, value: unknown): string {
  if (typeof value !== 'string' || value.length === 0) throw new TypeError(`${name} must be a non-empty string`)
  if (value.includes('\0')) throw new TypeError(`${name} must not contain NUL characters`)
  return value
}

export function checkPositiveInt(name: string, value: unknown, max: number): number {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < 1 || value > max) {
    throw new TypeError(`${name} must be a positive whole number`)
  }
  return value
}

export function checkLimits(opts: unknown): LimitOptions {
  if (opts === undefined) return {}
  if (opts === null || typeof opts !== 'object' || Array.isArray(opts)) throw new TypeError('opts must be an object')
  const { maxBytes, maxEdge } = opts as Record<string, unknown>
  const limits: LimitOptions = {}
  if (maxBytes !== undefined) limits.maxBytes = checkPositiveInt('opts.maxBytes', maxBytes, Number.MAX_SAFE_INTEGER)
  if (maxEdge !== undefined) limits.maxEdge = checkPositiveInt('opts.maxEdge', maxEdge, 0xffffffff)
  return limits
}

// --- native errors -> PsdError ---

export function toPsdError(error: unknown): unknown {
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
