// Writes THIRD_PARTY_NOTICES.md: the licence notices of every library statically linked into the
// prebuilt binaries, which the package must carry (BSD, MIT, Apache-2.0 and the rest all require it
// for binary distribution).
//
// Sources: PhotoshopAPI and the code it bundles (fixed list below), node-addon-api, and every vcpkg
// port installed for the target triplets (vcpkg copies each port's licence to share/<port>/copyright).
// The two platforms differ slightly (OpenSSL only on Linux, sse2neon only on Apple Silicon), so the
// script takes the share/ directory of each:
//
//   npm run build                                            # fills build/vcpkg_installed (macOS)
//   docker build -f docker/Dockerfile.build --target build -t psd-native-build .
//   id=$(docker create psd-native-build)
//   docker cp "$id:/src/build/vcpkg_installed/x64-linux-psd/share" /tmp/linux-share && docker rm "$id"
//   node tools/third-party-notices.mjs darwin-arm64=build/vcpkg_installed/arm64-osx-psd/share \
//     linux-x64=/tmp/linux-share
//
// CI runs `--check <share dir>` on each platform: it fails if a port installed there (name and
// version) is missing from the committed THIRD_PARTY_NOTICES.md, so a dependency change can't ship
// without its notice.
import { existsSync, readdirSync, readFileSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..')
const OUT = join(ROOT, 'THIRD_PARTY_NOTICES.md')
const PSAPI = 'deps/PhotoshopAPI'
const CIMG = `${PSAPI}/thirdparty/compressed-image`
const BLOSC = `${CIMG}/thirdparty/c-blosc2`

// Compiled from source trees in this repository (PhotoshopAPI's CMake adds them as subdirectories).
// c-blosc2 is built with its internal LZ4 and Zstd and with zlib turned off (DEACTIVATE_ZLIB in
// compressed-image's CMakeLists.txt), so its ZLIB.txt doesn't apply.
const SOURCE_TREE = [
  { name: 'PhotoshopAPI', url: 'https://github.com/EmilDohne/PhotoshopAPI', license: 'BSD-3-Clause', files: [`${PSAPI}/LICENSE`] },
  { name: 'compressed-image', url: 'https://github.com/EmilDohne/compressed-image', license: 'BSD-3-Clause', files: [`${CIMG}/LICENSE`] },
  {
    name: 'c-blosc2, with its bundled BloscLZ, FastLZ, LZ4, Zstd and Bitshuffle',
    url: 'https://github.com/Blosc/c-blosc2',
    license: 'BSD-3-Clause; bundled codecs: MIT, BSD-2-Clause, BSD-3-Clause',
    files: [`${BLOSC}/LICENSE.txt`, ...['FASTLZ', 'LZ4', 'ZSTD', 'BITSHUFFLE'].map((n) => `${BLOSC}/LICENSES/${n}.txt`)],
  },
  { name: 'JSON for Modern C++ (nlohmann/json)', url: 'https://github.com/nlohmann/json', license: 'MIT', files: [`${CIMG}/thirdparty/json/LICENSE.MIT`] },
  { name: 'simdutf', url: 'https://github.com/simdutf/simdutf', license: 'MIT (dual-licensed MIT or Apache-2.0; used under MIT)', files: [`${PSAPI}/thirdparty/simdutf/LICENSE-MIT`] },
  { name: 'mio', url: 'https://github.com/vimpunk/mio', license: 'MIT', files: [`${PSAPI}/thirdparty/mio/LICENSE`] },
  { name: 'node-addon-api', url: 'https://github.com/nodejs/node-addon-api', license: 'MIT', files: ['node_modules/node-addon-api/LICENSE.md'] },
]

// Extra lines for particular vcpkg ports.
const PORT_NOTES = {
  eigen3: 'Eigen is used unmodified. Its source code, under MPL-2.0, is available at https://gitlab.com/libeigen/eigen (tag 3.4.0).',
  zstd: 'Used under the BSD licence.',
}

const read = (path) => readFileSync(join(ROOT, path), 'utf8').replace(/\r\n/g, '\n').trimEnd()

// Ports with a licence, from one vcpkg_installed/<triplet>/share directory. vcpkg's own CMake helper
// ports (vcpkg-*) are build tools, not linked.
function ports(shareDir) {
  const found = new Map()
  for (const dir of readdirSync(shareDir).sort()) {
    const copyright = join(shareDir, dir, 'copyright')
    const spdx = join(shareDir, dir, 'vcpkg.spdx.json')
    if (dir.startsWith('vcpkg-') || !existsSync(copyright) || !existsSync(spdx)) continue
    const [pkg] = JSON.parse(readFileSync(spdx, 'utf8')).packages
    found.set(pkg.name, {
      name: pkg.name,
      version: pkg.versionInfo,
      url: pkg.homepage,
      license: pkg.licenseConcluded === 'NOASSERTION' ? undefined : pkg.licenseConcluded,
      text: readFileSync(copyright, 'utf8').replace(/\r\n/g, '\n').trimEnd(),
    })
  }
  return found
}

const heading = (port) => `### ${port.name} ${port.version}`

function fence(text) {
  const longest = Math.max(2, ...(text.match(/`+/g) ?? []).map((s) => s.length))
  const f = '`'.repeat(longest + 1)
  return `${f}text\n${text}\n${f}`
}

function check(shareDir) {
  const notices = readFileSync(OUT, 'utf8').split('\n')
  const missing = [...ports(shareDir).values()].filter((p) => !notices.includes(heading(p)))
  for (const p of missing) console.error(`THIRD_PARTY_NOTICES.md has no notice for ${p.name} ${p.version}`)
  if (missing.length) {
    console.error('Regenerate it with tools/third-party-notices.mjs (see the comment at its top).')
    process.exit(1)
  }
  console.log(`THIRD_PARTY_NOTICES.md covers the ${ports(shareDir).size} vcpkg ports in ${shareDir}`)
}

function generate(platformDirs) {
  const byPort = new Map() // name -> { port, platforms[] }
  for (const [platform, dir] of platformDirs) {
    for (const port of ports(dir).values()) {
      const seen = byPort.get(port.name)
      if (seen && (seen.port.version !== port.version || seen.port.text !== port.text)) {
        throw new Error(`${port.name}: different version or licence on ${seen.platforms.join(', ')} and ${platform}`)
      }
      byPort.set(port.name, { port, platforms: [...(seen?.platforms ?? []), platform] })
    }
  }
  const allPlatforms = platformDirs.map(([p]) => p)
  const psapiVersion = read(`${PSAPI}/CMakeLists.txt`).match(/project\s*\(\s*"?PhotoshopAPI\w*"?\s+VERSION\s+([\d.]+)/)?.[1]

  const out = [
    '# Third-party notices',
    '',
    'The prebuilt binaries in this package (`prebuilds/*/psd_native.node`) contain the libraries below,',
    'statically linked. Their licences require these notices to accompany the binaries.',
    '',
    '<!-- Generated by tools/third-party-notices.mjs. Do not edit by hand. -->',
    '',
    '## Compiled from source',
    '',
  ]
  for (const lib of SOURCE_TREE) {
    const version = lib.name === 'PhotoshopAPI' && psapiVersion ? ` ${psapiVersion}` : ''
    out.push(`### ${lib.name}${version}`, '', `${lib.url} · ${lib.license}`, '')
    for (const file of lib.files) out.push(fence(read(file)), '')
  }
  out.push('## From vcpkg', '')
  for (const name of [...byPort.keys()].sort()) {
    const { port, platforms } = byPort.get(name)
    const meta = [port.url, port.license].filter(Boolean)
    if (platforms.length < allPlatforms.length) meta.push(`only in the ${platforms.join(', ')} binary`)
    out.push(heading(port), '')
    if (meta.length) out.push(meta.join(' · '), '')
    if (PORT_NOTES[name]) out.push(PORT_NOTES[name], '')
    out.push(fence(port.text), '')
  }
  writeFileSync(OUT, out.join('\n'))
  console.log(`wrote ${OUT}: ${SOURCE_TREE.length} source-tree libraries, ${byPort.size} vcpkg ports`)
}

const args = process.argv.slice(2)
if (args[0] === '--check' && args.length === 2) {
  check(args[1])
} else if (args.length && args.every((a) => /^[\w-]+=.+/.test(a))) {
  generate(args.map((a) => [a.slice(0, a.indexOf('=')), a.slice(a.indexOf('=') + 1)]))
} else {
  console.error('usage: node tools/third-party-notices.mjs <platform>=<vcpkg share dir> ...\n       node tools/third-party-notices.mjs --check <vcpkg share dir>')
  process.exit(2)
}
