// Render a PSD from the command line: put images into its @design slot(s), composite, and encode
// the result with sharp; or inspect it. The output format follows the file extension.
//
//   node tools/render-cli.ts template.psd art.png out.webp
//   node tools/render-cli.ts two-slots.psb front=a.png back=b.png out.png --fit contain
//   node tools/render-cli.ts template.psd --inspect
//
// Needs the built package (`npm run build`). Run with no arguments for every option.
import { mkdir, stat } from 'node:fs/promises'
import { dirname, extname } from 'node:path'
import { parseArgs } from 'node:util'

import sharp from 'sharp'

import { inspect, PsdError, render } from '../dist/index.js'
import type { FitMode, RenderResult, SlotInput, TemplateWarning } from '../dist/index.js'

const USAGE = `Usage:
  node tools/render-cli.ts <template> <artwork> <output> [options]
  node tools/render-cli.ts <template> <slot>=<artwork> [<slot>=<artwork> ...] <output> [options]
  node tools/render-cli.ts <template> --inspect [--json]

  <template>   PSD or PSB with @design smart objects
  <artwork>    PNG, JPEG or WebP for the template's only slot (or the one --slot names)
  <output>     .webp, .png, .jpg/.jpeg, .avif or .tif/.tiff (format follows the extension);
               its folder is created if needed

Options:
  --fit <mode>        cover (default), contain or stretch
  --slot <name>       the slot a bare <artwork> goes into (default: the template's only slot)
  --hide <layerPath>  don't draw this layer (repeatable)
  --max-size <px>     shrink the output so neither side exceeds this (default: full size)
  --quality <1-100>   WebP, JPEG and AVIF quality (default 88)
  --max-edge <px>     limit on template and artwork sides (default 10000)
  --max-bytes <n>     limit on template and artwork file sizes (default 500 MiB)
  --inspect           print the template's size, slots and warnings instead of rendering
  --json              print the result as JSON
  -h, --help          this text

JPEG has no transparency: transparent areas come out white.
Exit codes: 0 done, 1 the render or the output failed (the error says why), 2 bad arguments.`

const FITS: ReadonlySet<string> = new Set<FitMode>(['cover', 'contain', 'stretch'])

class UsageError extends Error {}

async function main(argv: string[]): Promise<void> {
  const { values: opt, positionals } = parseArgs({
    args: argv,
    allowPositionals: true,
    options: {
      fit: { type: 'string' },
      slot: { type: 'string' },
      hide: { type: 'string', multiple: true },
      'max-size': { type: 'string' },
      quality: { type: 'string' },
      'max-edge': { type: 'string' },
      'max-bytes': { type: 'string' },
      inspect: { type: 'boolean' },
      json: { type: 'boolean' },
      help: { type: 'boolean', short: 'h' },
    },
  })
  if (opt.help || positionals.length === 0) {
    console.log(USAGE)
    return
  }

  const limits = {
    maxEdge: optionalInt('--max-edge', opt['max-edge'], 1, 0xffffffff),
    maxBytes: optionalInt('--max-bytes', opt['max-bytes'], 1, Number.MAX_SAFE_INTEGER),
  }
  const templatePath = positionals[0]

  if (opt.inspect) {
    if (positionals.length !== 1) throw new UsageError('--inspect takes only the template')
    const info = await inspect(templatePath, limits)
    if (opt.json) {
      console.log(JSON.stringify(info, null, 2))
      return
    }
    console.log(`${templatePath}: ${info.width}×${info.height}, ${info.bitDepth}-bit`)
    if (info.slots.length === 0) console.log('  no @design slots')
    for (const s of info.slots) console.log(`  slot ${JSON.stringify(s.name)}: ${s.layerPath} (${s.width}×${s.height})`)
    printWarnings(info.warnings)
    return
  }

  if (positionals.length < 3) throw new UsageError('give a template, artwork and an output file')
  const outPath = positionals[positionals.length - 1]
  const format = formatOf(outPath)
  const fit = opt.fit ?? 'cover'
  if (!FITS.has(fit)) throw new UsageError(`--fit must be cover, contain or stretch, not ${JSON.stringify(fit)}`)
  const maxSize = optionalInt('--max-size', opt['max-size'], 1, 100_000)
  const quality = optionalInt('--quality', opt.quality, 1, 100) ?? 88

  const slots = await slotsFrom(templatePath, positionals.slice(1, -1), opt.slot, fit as FitMode, limits)
  const result = await render({ templatePath, slots, hideLayers: opt.hide ?? [] }, limits)

  const encodeStart = performance.now()
  await mkdir(dirname(outPath), { recursive: true })
  const info = await encode(result, outPath, format, maxSize, quality)
  const encodeMs = performance.now() - encodeStart

  const summary = {
    output: outPath,
    width: info.width,
    height: info.height,
    bytes: info.size,
    format,
    slots: Object.keys(slots),
    warnings: result.warnings,
    timings: { ...result.timings, encodeMs: round(encodeMs), totalMs: round(performance.now()) },
  }
  if (opt.json) {
    console.log(JSON.stringify(summary, null, 2))
    return
  }
  const t = summary.timings
  console.log(
    `${outPath}: ${info.width}×${info.height} ${format}, ${kb(info.size)}` +
      ` | load ${ms(t.loadMs)}, replace ${ms(t.replaceMs)}, composite ${ms(t.compositeMs)}, encode ${ms(t.encodeMs)}` +
      ` | ${ms(t.totalMs)} since the process started`,
  )
  printWarnings(result.warnings)
}

/**
 * The request's slots. "name=path" names the slot; a bare path goes into --slot, or else into the
 * template's only slot (one inspect() to find its name).
 */
async function slotsFrom(
  templatePath: string,
  args: string[],
  slotOption: string | undefined,
  fit: FitMode,
  limits: { maxEdge?: number; maxBytes?: number },
): Promise<Record<string, SlotInput>> {
  const slots: Record<string, SlotInput> = {}
  const bare: string[] = []
  for (const arg of args) {
    const named = await namedArtwork(arg)
    if (named === undefined) {
      bare.push(arg)
      continue
    }
    if (named.slot in slots) throw new UsageError(`slot ${JSON.stringify(named.slot)} is given twice`)
    slots[named.slot] = { artworkPath: named.path, fit }
  }
  if (bare.length > 1) throw new UsageError('give one bare artwork, or name each slot as <slot>=<artwork>')
  if (bare.length === 1) {
    const name = slotOption ?? (await onlySlot(templatePath, limits))
    if (name in slots) throw new UsageError(`slot ${JSON.stringify(name)} is given twice`)
    slots[name] = { artworkPath: bare[0], fit }
  } else if (slotOption !== undefined) {
    throw new UsageError('--slot names the slot for a bare artwork; there is none')
  }
  return slots
}

/** "front=art.png" -> { slot, path }, unless the whole argument is an existing file. */
async function namedArtwork(arg: string): Promise<{ slot: string; path: string } | undefined> {
  const eq = arg.indexOf('=')
  if (eq <= 0 || /[/\\]/.test(arg.slice(0, eq))) return undefined
  if (await exists(arg)) return undefined
  return { slot: arg.slice(0, eq), path: arg.slice(eq + 1) }
}

async function onlySlot(templatePath: string, limits: { maxEdge?: number; maxBytes?: number }): Promise<string> {
  const { slots } = await inspect(templatePath, limits)
  if (slots.length === 1) return slots[0].name
  if (slots.length === 0) return 'default' // render() then reports no_design_slot
  const names = slots.map((s) => s.name).join(', ')
  throw new UsageError(`the template has ${slots.length} slots (${names}): pick one with --slot, or give <slot>=<artwork> for each`)
}

type Format = 'webp' | 'png' | 'jpeg' | 'avif' | 'tiff'

function formatOf(path: string): Format {
  const ext = extname(path).toLowerCase()
  const format = ({ '.webp': 'webp', '.png': 'png', '.jpg': 'jpeg', '.jpeg': 'jpeg', '.avif': 'avif', '.tif': 'tiff', '.tiff': 'tiff' } as const)[ext]
  if (format === undefined) throw new UsageError(`can't write ${JSON.stringify(ext || path)}: use .webp, .png, .jpg, .avif or .tiff`)
  return format
}

/** RGBA (straight alpha, sRGB) -> file. Returns what sharp wrote. */
async function encode(result: RenderResult, outPath: string, format: Format, maxSize: number | undefined, quality: number) {
  let img = sharp(result.data, { raw: { width: result.width, height: result.height, channels: 4 } })
  if (maxSize !== undefined) img = img.resize({ width: maxSize, height: maxSize, fit: 'inside', withoutEnlargement: true })
  switch (format) {
    case 'webp':
      img = img.webp({ quality })
      break
    case 'jpeg':
      img = img.flatten({ background: '#ffffff' }).jpeg({ quality, mozjpeg: true })
      break
    case 'avif':
      img = img.avif({ quality })
      break
    case 'png':
      img = img.png()
      break
    case 'tiff':
      img = img.tiff({ compression: 'lzw' })
      break
  }
  return img.toFile(outPath)
}

function printWarnings(warnings: TemplateWarning[]): void {
  for (const w of warnings) console.log(`  warning ${w.code}: ${w.message} (${w.layerPath})`)
}

function optionalInt(name: string, value: string | undefined, min: number, max: number): number | undefined {
  if (value === undefined) return undefined
  const n = Number(value)
  if (!/^\d+$/.test(value) || !Number.isSafeInteger(n) || n < min || n > max) {
    throw new UsageError(`${name} must be a whole number from ${min} to ${max}, not ${JSON.stringify(value)}`)
  }
  return n
}

async function exists(path: string): Promise<boolean> {
  try {
    await stat(path)
    return true
  } catch {
    return false
  }
}

const round = (n: number) => Math.round(n * 10) / 10
const ms = (n: number) => `${Math.round(n)} ms`
const kb = (bytes: number) => (bytes >= 1024 * 1024 ? `${(bytes / 1024 / 1024).toFixed(1)} MB` : `${Math.round(bytes / 1024)} KB`)

try {
  await main(process.argv.slice(2))
} catch (error) {
  if (error instanceof PsdError) {
    console.error(`error ${error.code}: ${error.message}${error.layerPath ? ` (layer ${error.layerPath})` : ''}`)
    process.exitCode = 1
  } else if (error instanceof UsageError || error instanceof TypeError || isParseArgsError(error)) {
    console.error(`${(error as Error).message}\n\nRun with --help for usage.`)
    process.exitCode = 2
  } else {
    console.error(`error: ${error instanceof Error ? error.message : String(error)}`)
    process.exitCode = 1
  }
}

function isParseArgsError(error: unknown): boolean {
  const code = (error as { code?: unknown } | null)?.code
  return typeof code === 'string' && code.startsWith('ERR_PARSE_ARGS_')
}
