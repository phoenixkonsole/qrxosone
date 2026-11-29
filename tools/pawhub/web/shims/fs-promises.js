/*
 * fs/promises for the page, on pawhub-server's file API (server/fsapi.c). Paths are Unix style
 * (/Work/src/repo, the server maps them to AROS paths). Files of the app itself (below APP_ROOT:
 * emoji.json, static/...) come from the static files over HTTP.
 */
import { Buffer } from './buffer'
import { call, callJSON, nodeError, APP_ROOT, appUrl } from './boot'

export const constants = {
  F_OK: 0, R_OK: 4, W_OK: 2, X_OK: 1,
  O_RDONLY: 0, O_WRONLY: 1, O_RDWR: 2, O_CREAT: 0o100, O_EXCL: 0o200, O_TRUNC: 0o1000, O_APPEND: 0o2000, O_NOFOLLOW: 0o400000,
  COPYFILE_EXCL: 1, S_IFMT: 0o170000, S_IFREG: 0o100000, S_IFDIR: 0o40000, S_IFLNK: 0o120000,
}

const isApp = p => typeof p === 'string' && (p === APP_ROOT || p.startsWith(APP_ROOT + '/'))
const str = p => (p && typeof p === 'object' && p.href ? decodeURIComponent(p.pathname) : String(p))

/* "." and ".." segments away: the server refuses them (no path may climb out of a volume) */
export function normalize(p) {
  p = str(p)
  const out = []
  for (const s of p.split('/')) {
    if (!s || s === '.') continue
    if (s === '..') out.pop(); else out.push(s)
  }
  return '/' + out.join('/')
}

let inode = 1
const inodes = new Map()
export class Stats {
  constructor(j, path) {
    this.type = j.type
    this.size = j.size || 0
    this.mtimeMs = this.ctimeMs = this.birthtimeMs = j.mtime || 0
    this.atimeMs = j.mtime || 0
    this.mtime = new Date(this.mtimeMs); this.ctime = new Date(j.ctime || this.mtimeMs)
    this.atime = this.mtime; this.birthtime = this.ctime
    const dir = (j.type & 2) !== 0
    this.mode = (dir ? 0o40000 : 0o100000) | (j.ro ? 0o444 : 0o644) | (dir ? 0o111 : 0)
    this.dev = 1
    if (!inodes.has(path)) inodes.set(path, inode++)
    this.ino = inodes.get(path)
    this.nlink = 1; this.uid = 0; this.gid = 0; this.blksize = 4096; this.blocks = Math.ceil(this.size / 512)
  }
  isFile() { return (this.type & 1) !== 0 }
  isDirectory() { return (this.type & 2) !== 0 }
  isSymbolicLink() { return (this.type & 64) !== 0 }
  isFIFO() { return false } isSocket() { return false } isBlockDevice() { return false } isCharacterDevice() { return false }
}

export async function stat(p) {
  p = str(p)
  if (p === APP_ROOT || p === APP_ROOT + '/') return new Stats({ type: 2, size: 0, mtime: 0 }, p)
  if (isApp(p)) {
    const r = await fetch(appUrl(p), { method: 'HEAD' })
    if (!r.ok) throw nodeError({ code: 'ENOENT', errno: -2, message: 'no such file or directory' }, p)
    return new Stats({ type: 1, size: +(r.headers.get('content-length') || 0), mtime: 0 }, p)
  }
  return new Stats(await callJSON('fs/stat', { p: normalize(p) }), normalize(p))
}
export const lstat = stat

export async function access(p, mode) {
  await stat(p)
  return undefined
}

export async function realpath(p) { await stat(p); return normalize(p) }

export async function readFile(p, opts) {
  p = str(p)
  if (p && typeof p === 'object' && typeof p.readFile === 'function') return p.readFile(opts)
  const enc = typeof opts === 'string' ? opts : opts && opts.encoding
  let r
  if (isApp(p)) {
    r = await fetch(appUrl(p))
    if (!r.ok) throw nodeError({ code: 'ENOENT', errno: -2, message: 'no such file or directory' }, p)
  } else {
    r = await call('fs/read', { p: normalize(p) })
    if (!r.ok) throw nodeError(await r.json(), p)
  }
  const b = Buffer.from(await r.arrayBuffer())
  return enc ? b.toString(enc === 'utf-8' ? 'utf8' : enc) : b
}

function bytes(data, opts) {
  const enc = typeof opts === 'string' ? opts : opts && opts.encoding
  if (typeof data === 'string') return Buffer.from(data, enc || 'utf8')
  return Buffer.from(data)
}

export async function writeFile(p, data, opts) {
  p = str(p)
  const flag = opts && typeof opts === 'object' ? opts.flag : undefined
  if (flag === 'wx') { let exists = true; try { await stat(p) } catch { exists = false } if (exists) throw nodeError({ code: 'EEXIST', errno: -17, message: 'file already exists' }, p) }
  const r = await call('fs/write', { p: normalize(p), append: flag === 'a' ? 1 : undefined }, bytes(data, opts))
  if (!r.ok) throw nodeError(await r.json(), p)
}

export async function appendFile(p, data, opts) {
  const r = await call('fs/write', { p: normalize(str(p)), append: 1 }, bytes(data, opts))
  if (!r.ok) throw nodeError(await r.json(), str(p))
}

export async function mkdir(p, opts) {
  const rec = opts && typeof opts === 'object' && opts.recursive
  try { await callJSON('fs/mkdir', { p: normalize(str(p)), r: rec ? 1 : undefined }) }
  catch (e) { if (!(rec && e.code === 'EEXIST')) throw e }
  return rec ? normalize(str(p)) : undefined
}

export async function mkdtemp(prefix) {
  const base = str(prefix).split('/').pop()
  return callJSON('fs/mkdtemp', { prefix: base })
}

export class Dirent {
  constructor(name, type) { this.name = name; this._t = type }
  isFile() { return (this._t & 1) !== 0 } isDirectory() { return (this._t & 2) !== 0 } isSymbolicLink() { return (this._t & 64) !== 0 }
  isFIFO() { return false } isSocket() { return false } isBlockDevice() { return false } isCharacterDevice() { return false }
}

export async function readdir(p, opts) {
  const list = await callJSON('fs/readdir', { p: normalize(str(p)) })
  if (opts && opts.withFileTypes) return list.map(([n, t]) => Object.assign(new Dirent(n, t), { path: str(p), parentPath: str(p) }))
  return list.map(([n]) => n)
}

export async function rm(p, opts) {
  await callJSON('fs/rm', { p: normalize(str(p)), r: opts && opts.recursive ? 1 : undefined, force: opts && opts.force ? 1 : undefined })
}
export async function rmdir(p, opts) { return rm(p, { recursive: opts && opts.recursive }) }
export async function unlink(p) { return rm(p) }
export async function rename(a, b) { await callJSON('fs/rename', { from: normalize(str(a)), to: normalize(str(b)) }) }
export async function copyFile(a, b) { await callJSON('fs/copy', { from: normalize(str(a)), to: normalize(str(b)) }) }
export async function cp(a, b) { return copyFile(a, b) }
export async function chmod() {}
export async function utimes() {}
export async function readlink(p) { throw nodeError({ code: 'EINVAL', errno: -22, message: 'not a link' }, str(p)) }
export async function symlink(t, p) { throw nodeError({ code: 'ENOSYS', errno: -38, message: 'no symbolic links on QRX OS One' }, str(p)) }
export async function truncate(p) { await writeFile(p, '') }

/* FileHandle (lib/git/gitignore.ts, owned-file-lock.ts, progress/lfs.ts) */
export async function open(p, flags, mode) {
  p = normalize(str(p))
  const n = typeof flags === 'number' ? flags : flags === 'wx' || flags === 'wx+' ? (constants.O_CREAT | constants.O_EXCL | 1) : flags === 'w' ? (constants.O_CREAT | constants.O_TRUNC | 1) : 0
  if (n & constants.O_EXCL) {
    let exists = true
    try { await stat(p) } catch { exists = false }
    if (exists) throw nodeError({ code: 'EEXIST', errno: -17, message: 'file already exists' }, p)
  }
  if (n & constants.O_CREAT) {
    let exists = true
    try { await stat(p) } catch { exists = false }
    if (!exists || (n & constants.O_TRUNC)) await writeFile(p, '')
  } else await stat(p)
  return {
    fd: 3,
    stat: () => stat(p),
    readFile: o => readFile(p, o),
    writeFile: (d, o) => writeFile(p, d, o),
    appendFile: (d, o) => appendFile(p, d, o),
    truncate: () => writeFile(p, ''),
    chmod: async () => {},
    sync: async () => {},
    close: async () => {},
  }
}

export default {
  constants, stat, lstat, access, realpath, readFile, writeFile, appendFile, mkdir, mkdtemp, readdir, rm, rmdir,
  unlink, rename, copyFile, cp, chmod, utimes, readlink, symlink, truncate, open,
}
