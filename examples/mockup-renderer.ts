// Render a mockup and encode it as WebP: the work of the queue job in adonis-job.ts, without
// Adonis or storage, so it can be called (and tested) anywhere. In the Adonis app this file is
// app/services/mockup_renderer.ts.
//
// It loads the native addon, so only the queue worker should import it (see adonis-job.ts).
import sharp from 'sharp'

import { render } from '@auxiox/psd-native'
import type { FitMode, SlotInput, TemplateWarning } from '@auxiox/psd-native'

export { PsdError } from '@auxiox/psd-native'

export interface MockupInput {
  /** Local path of the template (PSD or PSB). */
  templatePath: string
  /** Slot name -> local artwork file (PNG, JPEG or WebP). Slots not named keep their contents. */
  artwork: Record<string, string>
  /** How artwork fills its slot. Default 'cover'. */
  fit?: FitMode
  /** Extra layer paths not to draw. */
  hideLayers?: string[]
  /** Longest side of the WebP, px. Default 2000; smaller renders are not enlarged. */
  maxSize?: number
  /** WebP quality, 1-100. Default 88. */
  quality?: number
  /** Passed to render(). Raise maxEdge for print-size artwork (default limit 10,000 px a side). */
  limits?: { maxBytes?: number; maxEdge?: number }
}

export interface Mockup {
  webp: Buffer
  width: number
  height: number
  /** Template features the render ignored (layer effects, adjustment layers, ...). */
  warnings: TemplateWarning[]
  timings: { loadMs: number; replaceMs: number; compositeMs: number; encodeMs: number }
}

/**
 * Template + artwork -> WebP. Rejects with PsdError when the template or artwork can't be used
 * (error.code says why; every code but 'internal' fails the same way on every retry).
 */
export async function renderMockup(input: MockupInput): Promise<Mockup> {
  const fit = input.fit ?? 'cover'
  const slots: Record<string, SlotInput> = {}
  for (const [name, artworkPath] of Object.entries(input.artwork)) slots[name] = { artworkPath, fit }

  const out = await render({ templatePath: input.templatePath, slots, hideLayers: input.hideLayers }, input.limits)

  // out.data is 8-bit RGBA, straight alpha: sharp's raw input as is (sRGB, if the template is).
  const maxSize = input.maxSize ?? 2000
  const start = performance.now()
  const { data, info } = await sharp(out.data, { raw: { width: out.width, height: out.height, channels: 4 } })
    .resize({ width: maxSize, height: maxSize, fit: 'inside', withoutEnlargement: true })
    .webp({ quality: input.quality ?? 88 })
    .toBuffer({ resolveWithObject: true })

  return {
    webp: data,
    width: info.width,
    height: info.height,
    warnings: out.warnings,
    timings: { ...out.timings, encodeMs: performance.now() - start },
  }
}
