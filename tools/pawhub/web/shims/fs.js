/* fs (callback, stream and sync API) for the page, built on the promise shim */
import { EventEmitter } from 'events'
import { Buffer } from './buffer'
import * as P from './fs-promises'
import { callSync, nodeError } from './boot'

export const constants = P.constants
export const promises = P.default
export const Stats = P.Stats
export const Dirent = P.Dirent

const cbify = fn => (...args) => {
  const cb = typeof args[args.length - 1] === 'function' ? args.pop() : () => {}
  fn(...args).then(r => cb(null, r), e => cb(e))
}
export const stat = cbify(P.stat), lstat = cbify(P.lstat), access = cbify(P.access), readFile = cbify(P.readFile)
export const writeFile = cbify(P.writeFile), appendFile = cbify(P.appendFile), mkdir = cbify(P.mkdir), readdir = cbify(P.readdir)
export const unlink = cbify(P.unlink), rmdir = cbify(P.rmdir), rm = cbify(P.rm), rename = cbify(P.rename), realpath = cbify(P.realpath)
export const copyFile = cbify(P.copyFile), mkdtemp = cbify(P.mkdtemp), chmod = cbify(P.chmod)
export function exists(p, cb) { P.stat(p).then(() => cb(true), () => cb(false)) }

/* synchronous calls: blocking requests to the server (none on the normal paths of the app) */
function syncJSON(op, params) {
  const x = callSync(op, params)
  const j = JSON.parse(x.responseText || 'null')
  if (x.status !== 200) throw nodeError(j || {}, params.p)
  return j
}
export function statSync(p) { return new P.Stats(syncJSON('fs/stat', { p: P.normalize(p) }), P.normalize(p)) }
export const lstatSync = statSync
export function existsSync(p) { try { statSync(p); return true } catch { return false } }
export function readFileSync(p, opts) {
  const x = callSync('fs/read', { p: P.normalize(p) }, undefined, true)
  if (x.status !== 200) throw nodeError(JSON.parse(x.responseText || '{}'), p)
  const s = x.responseText, b = Buffer.alloc(s.length)
  for (let i = 0; i < s.length; i++) b[i] = s.charCodeAt(i) & 0xff
  const enc = typeof opts === 'string' ? opts : opts && opts.encoding
  return enc ? b.toString(enc) : b
}
export function writeFileSync(p, d) { const x = callSync('fs/write', { p: P.normalize(p) }, d); if (x.status !== 200) throw nodeError(JSON.parse(x.responseText || '{}'), p) }
export function mkdirSync(p, o) { try { syncJSON('fs/mkdir', { p: P.normalize(p), r: o && o.recursive ? 1 : undefined }) } catch (e) { if (!(o && o.recursive)) throw e } }
export function readdirSync(p) { return syncJSON('fs/readdir', { p: P.normalize(p) }).map(([n]) => n) }
export function unlinkSync(p) { syncJSON('fs/rm', { p: P.normalize(p) }) }

/* createReadStream with {start, end}: the bytes once, as one chunk */
export function createReadStream(p, opts) {
  const s = new EventEmitter()
  s.destroy = () => s; s.close = () => s; s.pause = () => s; s.resume = () => s; s.bytesRead = 0
  s.pipe = dest => { s.on('data', d => dest.write(d)); s.on('end', () => dest.end()); return dest }
  P.readFile(p).then(b => {
    const start = (opts && opts.start) || 0, end = opts && opts.end !== undefined ? opts.end + 1 : b.length
    const part = b.subarray(start, end)
    s.bytesRead = part.length
    s.emit('open'); s.emit('ready')
    if (part.length) s.emit('data', opts && opts.encoding ? part.toString(opts.encoding) : part)
    s.emit('end'); s.emit('close')
  }, e => s.emit('error', e))
  return s
}
export function createWriteStream(p) {
  const chunks = [], s = new EventEmitter()
  s.write = d => { chunks.push(Buffer.from(d)); return true }
  s.end = d => { if (d) chunks.push(Buffer.from(d)); P.writeFile(p, Buffer.concat(chunks)).then(() => { s.emit('finish'); s.emit('close') }, e => s.emit('error', e)) }
  return s
}
/* no file notifications through the browser: a watcher that never fires */
export function watch() { const w = new EventEmitter(); w.close = () => {}; w.unref = () => w; w.ref = () => w; return w }
export function watchFile() {}
export function unwatchFile() {}
export default {
  constants, promises, Stats, Dirent, stat, lstat, access, readFile, writeFile, appendFile, mkdir, readdir, unlink, rmdir, rm,
  rename, realpath, copyFile, mkdtemp, chmod, exists, statSync, lstatSync, existsSync, readFileSync, writeFileSync, mkdirSync,
  readdirSync, unlinkSync, createReadStream, createWriteStream, watch, watchFile, unwatchFile,
}
