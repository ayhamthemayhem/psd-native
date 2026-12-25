// Editable documents: openPsd(), createPsd(), PsdDocument and Layer. The document itself lives in
// the native addon (src/raw_psd.cc); these classes validate arguments and hold layer handles.
import { extname } from 'node:path'

import { checkLimits, checkPath, checkPositiveInt, isPlainObject, native, PsdError, toPsdError } from './native.js'
import type { NativeDocument, NativeLayerInfo } from './native.js'
import type {
  AddGroupOptions,
  AddImageOptions,
  BlendMode,
  CreateOptions,
  LayerProperties,
  LayerType,
  LimitOptions,
  RenderResult,
  SaveResult,
} from './types.js'

const BLEND_MODES: ReadonlySet<unknown> = new Set<BlendMode>([
  'pass-through', 'normal', 'dissolve', 'darken', 'multiply', 'color-burn', 'linear-burn', 'darker-color',
  'lighten', 'screen', 'color-dodge', 'linear-dodge', 'lighter-color', 'overlay', 'soft-light', 'hard-light',
  'vivid-light', 'linear-light', 'pin-light', 'hard-mix', 'difference', 'exclusion', 'subtract', 'divide',
  'hue', 'saturation', 'color', 'luminosity',
])

const PROPERTIES = ['name', 'opacity', 'fill', 'visible', 'clipped', 'locked', 'blendMode', 'x', 'y'] as const
const PLACE = ['parent', 'index'] as const
const BOTTOM = 0xffffffff

// Unknown keys are refused: a misspelt property would otherwise do nothing, silently.
function checkKeys(where: string, value: unknown, allowed: readonly string[]): Record<string, unknown> {
  if (!isPlainObject(value)) throw new TypeError(`${where} must be an object`)
  for (const key of Object.keys(value)) {
    if (!allowed.includes(key)) throw new TypeError(`${where} has an unknown property: ${key}`)
  }
  return value
}

function checkProperties(where: string, value: Record<string, unknown>): LayerProperties {
  const out: Record<string, unknown> = {}
  for (const key of PROPERTIES) {
    const v = value[key]
    if (v === undefined) continue
    const name = `${where}.${key}`
    if (key === 'name') {
      if (typeof v !== 'string' || v.length === 0 || v.length > 255) throw new TypeError(`${name} must be a string of 1 to 255 characters`)
    } else if (key === 'opacity' || key === 'fill') {
      if (typeof v !== 'number' || !(v >= 0 && v <= 1)) throw new TypeError(`${name} must be a number from 0 to 1`)
    } else if (key === 'x' || key === 'y') {
      if (typeof v !== 'number' || !Number.isInteger(v) || Math.abs(v) > 300000) {
        throw new TypeError(`${name} must be a whole number from -300000 to 300000`)
      }
    } else if (key === 'blendMode') {
      if (!BLEND_MODES.has(v)) throw new TypeError(`${name} must be a blend mode name, such as 'multiply'`)
    } else if (typeof v !== 'boolean') {
      throw new TypeError(`${name} must be true or false`)
    }
    out[key] = v
  }
  return out
}

function run<T>(call: () => T): T {
  try {
    return call()
  } catch (error) {
    throw toPsdError(error)
  }
}

let internals: { id(layer: Layer): number; doc(layer: Layer): PsdDocument; make(doc: PsdDocument, handle: NativeDocument, id: number): Layer }

/**
 * A layer or group of an open document. Its properties are read from the document each time, so
 * they are always current. Using a layer that was removed throws `layer_not_found`.
 */
export class Layer {
  readonly #doc: PsdDocument
  readonly #handle: NativeDocument
  readonly #id: number

  static {
    internals = {
      id: (layer) => layer.#id,
      doc: (layer) => layer.#doc,
      make: (doc, handle, id) => new Layer(doc, handle, id),
    }
  }

  private constructor(doc: PsdDocument, handle: NativeDocument, id: number) {
    this.#doc = doc
    this.#handle = handle
    this.#id = id
  }

  #info(): NativeLayerInfo {
    return run(() => this.#handle.layerInfo(this.#id))
  }

  get name(): string { return this.#info().name }
  set name(value: string) { this.set({ name: value }) }
  get type(): LayerType { return this.#info().type }
  /** Group names and the layer's name, joined with `/`. */
  get path(): string {
    const parent = this.parent
    return parent ? `${parent.path}/${this.name}` : this.name
  }
  /** Left edge in document pixels. Can be set on pixel layers. */
  get x(): number { return this.#info().x }
  set x(value: number) { this.set({ x: value }) }
  /** Top edge in document pixels. Can be set on pixel layers. */
  get y(): number { return this.#info().y }
  set y(value: number) { this.set({ y: value }) }
  get width(): number { return this.#info().width }
  get height(): number { return this.#info().height }
  /** 0 to 1. Photoshop stores 256 steps, so 0.5 reads back as 0.50196. */
  get opacity(): number { return this.#info().opacity }
  set opacity(value: number) { this.set({ opacity: value }) }
  /** Fill opacity, 0 to 1: like `opacity`, but it leaves layer effects alone. */
  get fill(): number { return this.#info().fill }
  set fill(value: number) { this.set({ fill: value }) }
  get visible(): boolean { return this.#info().visible }
  set visible(value: boolean) { this.set({ visible: value }) }
  /** Clipped to the layer below. */
  get clipped(): boolean { return this.#info().clipped }
  set clipped(value: boolean) { this.set({ clipped: value }) }
  get locked(): boolean { return this.#info().locked }
  set locked(value: boolean) { this.set({ locked: value }) }
  get blendMode(): BlendMode { return this.#info().blendMode }
  set blendMode(value: BlendMode) { this.set({ blendMode: value }) }

  /** The group this layer is in, or null at the top level. */
  get parent(): Layer | null {
    const { parent } = this.#info()
    return parent ? new Layer(this.#doc, this.#handle, parent) : null
  }
  /** Place among its siblings; 0 is the top of the layers panel. */
  get index(): number { return this.#info().index }
  /** A group's layers, top of the panel first; empty for other layers. */
  get children(): Layer[] {
    return this.#info().children.map((id) => new Layer(this.#doc, this.#handle, id))
  }

  /** Change several properties at once: all of them, or none if one is refused. */
  set(properties: LayerProperties): this {
    const checked = checkProperties('properties', checkKeys('properties', properties, PROPERTIES))
    run(() => this.#handle.edit(this.#id, checked))
    return this
  }

  /** Move to another place: `parent` is a group or null (the top level), `index` 0 is the top. */
  moveTo(place: { parent?: Layer | null; index?: number }): this {
    const { parent, index } = checkPlace(this.#doc, 'place', checkKeys('place', place, PLACE), this.parent)
    run(() => this.#handle.move(this.#id, parent, index))
    return this
  }

  /** Remove the layer; a group goes with everything in it. */
  remove(): void {
    run(() => this.#handle.remove(this.#id))
  }

  /** Is this the same layer? (Each lookup makes a new Layer object.) */
  equals(other: Layer): boolean {
    return other instanceof Layer && other.#handle === this.#handle && other.#id === this.#id
  }

  /** For console.log and JSON.stringify. */
  toJSON(): object {
    const { id: _id, parent: _parent, index: _index, children: _children, ...rest } = this.#info()
    const children = this.children
    return children.length ? { ...rest, children } : rest
  }
  [Symbol.for('nodejs.util.inspect.custom')](): object {
    return this.toJSON()
  }
}

function checkPlace(doc: PsdDocument, where: string, value: Record<string, unknown>, fallback: Layer | null) {
  const parent = value.parent === undefined ? fallback : value.parent
  if (parent !== null && !(parent instanceof Layer)) throw new TypeError(`${where}.parent must be a Layer or null`)
  if (parent && internals.doc(parent) !== doc) throw new TypeError(`${where}.parent belongs to another document`)
  const index = value.index === undefined ? 0 : value.index
  if (typeof index !== 'number' || !Number.isInteger(index) || index < 0) throw new TypeError(`${where}.index must be a whole number, 0 or more`)
  return { parent: parent ? internals.id(parent) : 0, index: Math.min(index, BOTTOM) }
}

let makeDocument: (handle: NativeDocument) => PsdDocument

/** A document open for editing. Made by `openPsd()` and `createPsd()`. */
export class PsdDocument {
  readonly #handle: NativeDocument
  readonly width: number
  readonly height: number
  readonly bitDepth: 8 | 16 | 32
  /** The format `save()` writes: the one the document was opened from or created with. */
  readonly format: 'psd' | 'psb'

  static {
    makeDocument = (handle) => new PsdDocument(handle)
  }

  private constructor(handle: NativeDocument) {
    this.#handle = handle
    const { width, height, bitDepth, format } = handle.info()
    this.width = width
    this.height = height
    this.bitDepth = bitDepth
    this.format = format
  }

  /** The top-level layers and groups, top of the panel first. */
  get layers(): Layer[] {
    return this.#handle.info().layers.map((id) => internals.make(this, this.#handle, id))
  }

  /** The layer at `path` (`'Header/Logo'`); the topmost one if several match. Throws `layer_not_found`. */
  layer(path: string): Layer {
    const found = this.findLayer(path)
    if (!found) throw new PsdError('layer_not_found', `The document has no layer "${path}"`, { layerPath: path })
    return found
  }

  /** Like `layer()`, but returns undefined when there is none. */
  findLayer(path: string): Layer | undefined {
    if (typeof path !== 'string') throw new TypeError('path must be a string')
    const id = this.#handle.find(path)
    return id ? internals.make(this, this.#handle, id) : undefined
  }

  /** Add an empty group, at the top unless `parent` / `index` say otherwise. */
  addGroup(options: AddGroupOptions = {}): Layer {
    const o = checkKeys('options', options, [...PROPERTIES.filter((p) => p !== 'x' && p !== 'y'), ...PLACE])
    const properties = checkProperties('options', o)
    const { parent, index } = checkPlace(this, 'options', o, null)
    return internals.make(this, this.#handle, run(() => this.#handle.addGroup(properties, parent, index)))
  }

  /**
   * Add a pixel layer from an image file (PNG, JPEG or WebP) or from 8-bit RGBA pixels, at its own
   * size, with its top left corner at `x`, `y`. The layer is added when the promise resolves.
   */
  async addImage(options: AddImageOptions): Promise<Layer> {
    const o = checkKeys('options', options, [...PROPERTIES, ...PLACE, 'path', 'data', 'width', 'height'])
    const properties = checkProperties('options', o)
    const { parent, index } = checkPlace(this, 'options', o, null)
    let source: string | { data: Uint8Array; width: number; height: number }
    if (o.path !== undefined) {
      if (o.data !== undefined || o.width !== undefined || o.height !== undefined) {
        throw new TypeError('options must have either path, or data with width and height')
      }
      source = checkPath('options.path', o.path)
    } else {
      if (!(o.data instanceof Uint8Array) && !(o.data instanceof Uint8ClampedArray)) {
        throw new TypeError('options must have a path, or data (a Uint8Array of RGBA pixels) with width and height')
      }
      const width = checkPositiveInt('options.width', o.width, 300000)
      const height = checkPositiveInt('options.height', o.height, 300000)
      if (o.data.length !== width * height * 4) throw new TypeError('options.data must hold width * height * 4 bytes (RGBA)')
      source = { data: o.data as Uint8Array, width, height }
    }
    try {
      return internals.make(this, this.#handle, await this.#handle.addImage(source, properties, parent, index))
    } catch (error) {
      throw toPsdError(error)
    }
  }

  /** Draw the document as it is now. Unlike the `render()` function, `@design` and `@hide` layer names have no special meaning. */
  async render(): Promise<RenderResult> {
    try {
      return await this.#handle.render()
    } catch (error) {
      throw toPsdError(error)
    }
  }

  /**
   * Write the document as it is when `save()` is called, replacing the file if there is one. The
   * file only appears (or changes) once it has been written completely.
   */
  async save(path: string): Promise<SaveResult> {
    checkPath('path', path)
    const extension = extname(path).toLowerCase()
    if ((extension === '.psd' || extension === '.psb') && extension !== `.${this.format}`) {
      throw new TypeError(`This document is saved as ${this.format.toUpperCase()}: path must end in .${this.format}, not ${extension}`)
    }
    try {
      return await this.#handle.save(path)
    } catch (error) {
      throw toPsdError(error)
    }
  }
}

/** Open a PSD or PSB file for editing. */
export async function openPsd(path: string, options?: LimitOptions): Promise<PsdDocument> {
  checkPath('path', path)
  const limits = checkLimits(options)
  try {
    return makeDocument(await native.openDocument(path, limits))
  } catch (error) {
    throw toPsdError(error)
  }
}

/** Start an empty, transparent RGB document. */
export function createPsd(options: CreateOptions): PsdDocument {
  const o = checkKeys('options', options, ['width', 'height', 'bitDepth', 'format'])
  const { format = 'psd', bitDepth = 8 } = o
  if (format !== 'psd' && format !== 'psb') throw new TypeError("options.format must be 'psd' or 'psb'")
  if (bitDepth !== 8 && bitDepth !== 16 && bitDepth !== 32) throw new TypeError('options.bitDepth must be 8, 16 or 32')
  const max = format === 'psb' ? 300000 : 30000
  const width = checkPositiveInt('options.width', o.width, max)
  const height = checkPositiveInt('options.height', o.height, max)
  return makeDocument(run(() => native.createDocument(width, height, bitDepth, format === 'psb', {})))
}
