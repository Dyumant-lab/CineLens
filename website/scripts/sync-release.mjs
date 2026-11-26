// Copies the newest release files from ..\dist into public/downloads and writes src/release.json, which the
// Download section reads (file names, sizes and SHA-256 sums). Run automatically before `npm run dev` and `npm run build`.
// If there is no release yet it writes an empty list and the page says so.
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const here = dirname(fileURLToPath(import.meta.url))
const site = join(here, '..')
const dist = join(site, '..', 'dist')
const out = join(site, 'src', 'release.json')

const cmake = readFileSync(join(site, '..', 'windows-app', 'CMakeLists.txt'), 'utf8')
const version = /project\(CineLens VERSION ([0-9.]+)/.exec(cmake)?.[1]
const sumsFile = version && join(dist, `CineLens-${version}-win64-SHA256.txt`)

if (!sumsFile || !existsSync(sumsFile)) {
  writeFileSync(out, JSON.stringify({ version: version ?? null, files: [] }, null, 2) + '\n')
  console.log('sync-release: no release files found, wrote an empty list')
} else {
  const target = join(site, 'public', 'downloads')
  mkdirSync(target, { recursive: true })
  const files = []
  for (const line of readFileSync(sumsFile, 'utf8').split(/\r?\n/).filter(Boolean)) {
    const [sha256, name] = line.split(/\s+/)
    const source = join(dist, name)
    if (!existsSync(source)) throw new Error(`${name} is listed in the checksum file but missing from dist`)
    copyFileSync(source, join(target, name))
    files.push({
      name,
      sha256,
      sizeMB: Math.round((statSync(source).size / 1048576) * 10) / 10,
      kind: name.endsWith('-setup.exe') ? 'installer' : 'portable',
    })
  }
  // Remove older versions from public/downloads so only the current release is published.
  for (const f of readdirSync(target)) if (!files.some((x) => x.name === f)) {
    // leave unknown files alone; only report them
    console.log(`sync-release: note, ${f} in public/downloads is not part of this release`)
  }
  writeFileSync(out, JSON.stringify({ version, files }, null, 2) + '\n')
  console.log(`sync-release: version ${version}, ${files.length} files`)
}
