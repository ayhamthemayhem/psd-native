// Public types of @auxiox/psd-native.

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
  | 'internal'
