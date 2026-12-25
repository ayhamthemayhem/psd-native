// Public types of @auxiox/psd-node.
import type { Layer } from './document.js'

export type FitMode = 'cover' | 'contain' | 'stretch'

export interface Slot {
  name: string            // 'default' for a layer named exactly '@design', else the part after '@design:'
  layerPath: string       // e.g. 'Cover/@design:front'
  width: number           // smart object's original content size, px
  height: number
}

export interface TemplateWarning {
  code:
    | 'layer_effects_ignored'
    | 'adjustment_layer_skipped'
    | 'blend_mode_unsupported'
    | 'text_layer_rasterized'
    | 'group_options_ignored'
  layerPath: string
  message: string         // plain-language, safe to show to end users
}

export interface InspectResult {
  width: number
  height: number
  bitDepth: 8 | 16 | 32
  colorMode: 'rgb'
  slots: Slot[]
  warnings: TemplateWarning[]
}

export interface SlotInput {
  artworkPath: string     // PNG, JPEG or WebP
  fit?: FitMode           // default 'cover'
  background?: readonly [number, number, number, number] // RGBA 0-255, default transparent
}

export interface RenderRequest {
  templatePath: string
  slots: Record<string, SlotInput> // key = Slot.name
  hideLayers?: readonly string[]  // layer paths to skip; unknown paths are ignored
}

export interface RenderResult {
  width: number
  height: number
  channels: 4
  data: Buffer            // RGBA, 8-bit, straight (non-premultiplied) alpha; sRGB if the document is
  warnings: TemplateWarning[]
  timings: { loadMs: number; replaceMs: number; compositeMs: number }
}

/** Limits checked against file headers before any pixel data is decoded. */
export interface LimitOptions {
  maxBytes?: number       // largest template or artwork file, bytes; default 500 MiB
  maxEdge?: number        // widest or tallest template or artwork, px; default 10,000
}

export type PsdErrorCode =
  | 'file_not_found'
  | 'not_a_psd'
  | 'unsupported_color_mode'
  | 'too_large'
  | 'no_design_slot'
  | 'slot_not_found'
  | 'artwork_invalid'
  | 'smart_object_linked'
  | 'layer_not_found'
  | 'unsupported_edit'
  | 'write_failed'
  | 'internal'

// --- editing: openPsd() and createPsd() ---

export type BlendMode =
  | 'pass-through'        // groups only
  | 'normal' | 'dissolve'
  | 'darken' | 'multiply' | 'color-burn' | 'linear-burn' | 'darker-color'
  | 'lighten' | 'screen' | 'color-dodge' | 'linear-dodge' | 'lighter-color'
  | 'overlay' | 'soft-light' | 'hard-light' | 'vivid-light' | 'linear-light' | 'pin-light' | 'hard-mix'
  | 'difference' | 'exclusion' | 'subtract' | 'divide'
  | 'hue' | 'saturation' | 'color' | 'luminosity'

export type LayerType = 'pixel' | 'group' | 'artboard' | 'text' | 'shape' | 'fill' | 'smart-object' | 'adjustment'

/** What can be changed on a layer. */
export interface LayerProperties {
  name?: string
  opacity?: number        // 0-1
  fill?: number           // fill opacity, 0-1
  visible?: boolean
  clipped?: boolean       // clipped to the layer below
  locked?: boolean
  blendMode?: BlendMode
  x?: number              // left edge, px; pixel layers only
  y?: number              // top edge, px; pixel layers only
}

/** Where a new layer goes: the top of the document by default. */
export interface LayerPlace {
  parent?: Layer | null   // a group; null or left out: the top level
  index?: number          // place among its siblings, 0 = top (default)
}

export type AddGroupOptions = Omit<LayerProperties, 'x' | 'y'> & LayerPlace

/** An image file, or 8-bit straight RGBA pixels, placed at x, y (default 0, 0). */
export type AddImageOptions = LayerProperties &
  LayerPlace &
  ({ path: string } | { data: Uint8Array | Uint8ClampedArray; width: number; height: number })

export interface CreateOptions {
  width: number
  height: number
  bitDepth?: 8 | 16 | 32  // default 8
  format?: 'psd' | 'psb'  // default 'psd' (up to 30,000 px); 'psb' goes up to 300,000 px
}

export interface SaveResult {
  warnings: TemplateWarning[] // what the merged preview in the file doesn't show; the layers keep it
}
