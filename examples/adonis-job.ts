// An AdonisJS queue job that renders a mockup and uploads it as WebP.
//
// Needs AdonisJS 7.6+ with @adonisjs/queue (experimental: pin its version) and @adonisjs/drive.
// In the app:
//   app/jobs/render_mockup.ts         this file (`node ace make:job render_mockup` makes the stub)
//   app/services/mockup_renderer.ts   examples/mockup-renderer.ts
// plus "#services/*": "./app/services/*.js" in package.json "imports" if the app lacks it.
//
// Dispatch from anywhere, the HTTP process included:
//   await RenderMockup.dispatch({
//     templateKey: 'templates/tee-front.psd',
//     artworkKey: 'uploads/art-123.png',
//     outputKey: 'mockups/123/tee-front.webp',
//   })
//
// Render in a separate worker process:
//   UV_THREADPOOL_SIZE=8 node ace queue:work --queue=mockups --concurrency=2
// render() runs on libuv's thread pool; 8 threads leave room for file and network work next to
// the renders. Start at concurrency 2 and raise it while watching memory (README, "Running in
// production").
//
// psd-native is imported inside execute(), not at the top of this file: dispatching imports this
// file in the HTTP process, and the HTTP process must never load the native addon (a crash in
// native code ends the whole process; README, "Run renders in a worker process").
import { createHash, randomUUID } from 'node:crypto'
import { createWriteStream } from 'node:fs'
import { access, mkdir, rename, rm } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { extname, join } from 'node:path'
import { pipeline } from 'node:stream/promises'

import logger from '@adonisjs/core/services/logger'
import drive from '@adonisjs/drive/services/main'
import { Job } from '@adonisjs/queue'
import type { JobOptions } from '@adonisjs/queue/types'

export interface RenderMockupPayload {
  /** Drive key of the template (PSD or PSB). Kept on local disk between jobs. */
  templateKey: string
  /** Drive key of the artwork (PNG, JPEG or WebP). */
  artworkKey: string
  /** Drive key the WebP is written to. */
  outputKey: string
  /** The slot to fill: 'default' is a layer named exactly "@design", else the part after "@design:". */
  slot?: string
  fit?: 'cover' | 'contain' | 'stretch'
}

type Disk = ReturnType<typeof drive.use>

/** Local copies of templates: render() reads from a file, and templates are large and reused. */
const TEMPLATE_CACHE = process.env.MOCKUP_TEMPLATE_CACHE ?? join(tmpdir(), 'mockup-templates')

export default class RenderMockup extends Job<RenderMockupPayload> {
  static options: JobOptions = {
    queue: 'mockups',
    maxRetries: 2, // for storage and network errors; template and artwork problems aren't retried
    timeout: '2m',
  }

  async execute() {
    const { templateKey, artworkKey, outputKey, slot = 'default', fit = 'cover' } = this.payload
    const { renderMockup, PsdError } = await import('#services/mockup_renderer')
    const disk = drive.use()

    const templatePath = await cachedTemplate(disk, templateKey)
    // Keep the extension: the image reader picks its decoder by it first.
    const artworkPath = join(tmpdir(), `mockup-art-${randomUUID()}${extname(artworkKey)}`)
    try {
      await download(disk, artworkKey, artworkPath)
      const mockup = await renderMockup({ templatePath, artwork: { [slot]: artworkPath }, fit })
      await disk.put(outputKey, mockup.webp, { contentType: 'image/webp' })
      logger.info({ outputKey, ...mockup.timings, warnings: mockup.warnings.map((w) => w.code) }, 'mockup rendered')
    } catch (error) {
      // A template or artwork problem fails the same way on every attempt, so finish the job and
      // record it instead of retrying. 'internal' and every other error (storage, network) are
      // thrown, and the queue retries them.
      if (error instanceof PsdError && error.code !== 'internal') {
        logger.warn({ templateKey, artworkKey, code: error.code, layerPath: error.layerPath }, error.message)
        // e.g. mark the product's mockup as failed here, with error.code for the store owner
        return
      }
      throw error
    } finally {
      await rm(artworkPath, { force: true })
    }
  }

  async failed(error: Error) {
    logger.error({ payload: this.payload, err: error }, 'mockup render failed after every retry')
  }
}

/**
 * The template's local copy, downloaded on first use. The name includes the file's etag, so a
 * template replaced in storage is downloaded again. Old copies stay: clear the folder on deploy.
 */
async function cachedTemplate(disk: Disk, key: string): Promise<string> {
  const { etag } = await disk.getMetaData(key)
  const name = createHash('sha256').update(`${key}\0${etag}`).digest('hex')
  const path = join(TEMPLATE_CACHE, `${name}${extname(key)}`)
  if (await exists(path)) return path

  await mkdir(TEMPLATE_CACHE, { recursive: true })
  const partial = `${path}.${randomUUID()}.partial`
  try {
    await download(disk, key, partial)
    await rename(partial, path) // atomic: a job running next to this one never sees half a file
  } finally {
    await rm(partial, { force: true })
  }
  return path
}

async function download(disk: Disk, key: string, path: string): Promise<void> {
  await pipeline(await disk.getStream(key), createWriteStream(path))
}

async function exists(path: string): Promise<boolean> {
  try {
    await access(path)
    return true
  } catch {
    return false
  }
}
