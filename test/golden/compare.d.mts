// Types for compare.mjs (also used by the plain-JS scripts self-composite.mjs and the corpus runs).

export interface Image {
  width: number
  height: number
  data: Uint8Array
}

export interface Comparison {
  sizeMismatch: boolean
  mismatched?: number
  mismatchPercent: number
  diff: Image | null
}

export const PIXELMATCH_THRESHOLD: number
export const MAX_MISMATCH_PERCENT: number

export function readPng(file: string): Image
export function writePng(file: string, img: Image): void
export function readStoredComposite(file: string): (Image & { bits: number; psd: unknown }) | null
export function compareImages(actual: Image, expected: Image, options?: { threshold?: number }): Comparison
export function isPlaceholder(img: Image): boolean
