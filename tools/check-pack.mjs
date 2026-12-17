// Checks what `npm pack` puts in the package: dist/, both prebuilds and THIRD_PARTY_NOTICES.md (the
// licences of the libraries in the prebuilds), plus the package.json, README.md and LICENSE npm
// always adds. Nothing else: no sources, tests, build trees or submodule files.
//
//   node tools/check-pack.mjs      (after npm run build:ts, with prebuilds/ filled in)
import { execFileSync } from 'node:child_process'

const PREBUILDS = ['prebuilds/darwin-arm64/psd_native.node', 'prebuilds/linux-x64/psd_native.node']
const REQUIRED = ['package.json', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'dist/index.js', 'dist/index.d.ts', ...PREBUILDS]
const allowed = (path) => path.startsWith('dist/') || REQUIRED.includes(path) || path === 'README.md'

const [pack] = JSON.parse(execFileSync('npm', ['pack', '--dry-run', '--json', '--ignore-scripts'], { encoding: 'utf8' }))
const paths = pack.files.map((f) => f.path).sort()
for (const f of pack.files) console.log(`${String(f.size).padStart(10)}  ${f.path}`)
console.log(`${pack.entryCount} files, ${(pack.size / 1e6).toFixed(1)} MB packed, ${(pack.unpackedSize / 1e6).toFixed(1)} MB unpacked`)

const missing = REQUIRED.filter((p) => !paths.includes(p))
const extra = paths.filter((p) => !allowed(p))
for (const p of missing) console.error(`missing: ${p}`)
for (const p of extra) console.error(`not allowed in the package: ${p}`)
if (missing.length || extra.length) process.exit(1)
