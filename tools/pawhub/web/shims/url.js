/* url for the page: WHATWG URL plus the legacy parse/format/resolve and the file URL helpers;
 * file URLs of the app's own files become same-origin http URLs (images, emoji, the highlighter) */
import { APP_ROOT, appUrl } from './boot'
const U = globalThis.URL
export const URL = U
export const URLSearchParams = globalThis.URLSearchParams

export function parse(s, parseQuery) {
  let u
  try { u = new U(s) } catch { try { u = new U(s, 'http://relative.invalid') } catch { return { href: s, path: s, pathname: s } } }
  const rel = u.origin === 'http://relative.invalid'
  const query = u.search ? u.search.slice(1) : null
  return {
    protocol: rel ? null : u.protocol, slashes: !rel, auth: u.username ? decodeURIComponent(u.username) + (u.password ? ':' + decodeURIComponent(u.password) : '') : null,
    host: rel ? null : u.host, port: u.port || null, hostname: rel ? null : u.hostname, hash: u.hash || null,
    search: u.search || null, query: parseQuery ? Object.fromEntries(u.searchParams) : query,
    pathname: u.pathname, path: u.pathname + (u.search || ''), href: rel ? s : u.href,
  }
}

export function format(o) {
  if (typeof o === 'string') return o
  if (o instanceof U) return o.href
  let s = ''
  if (o.protocol) s += o.protocol + (o.protocol.endsWith(':') ? '' : ':') + '//'
  if (o.auth) s += o.auth + '@'
  s += o.host || (o.hostname ? o.hostname + (o.port ? ':' + o.port : '') : '')
  s += o.pathname || ''
  if (o.search) s += o.search
  else if (o.query && typeof o.query === 'object') { const q = new URLSearchParams(o.query).toString(); if (q) s += '?' + q }
  if (o.hash) s += o.hash
  return s
}

export function resolve(from, to) { return new U(to, new U(from, 'resolve://')).href.replace(/^resolve:\/\//, '') }

export function pathToFileURL(p) {
  p = String(p)
  if (p === APP_ROOT || p.startsWith(APP_ROOT + '/')) return new U(appUrl(p), location.origin)
  return new U('file://' + encodeURI(p).replace(/#/g, '%23').replace(/\?/g, '%3F'))
}

export function fileURLToPath(u) {
  const s = typeof u === 'string' ? u : u.href
  const prefix = new U(appUrl(APP_ROOT + '/'), location.origin).href
  if (s.startsWith(prefix)) return APP_ROOT + '/' + decodeURIComponent(s.slice(prefix.length))
  return decodeURIComponent(new U(s).pathname)
}

export default { URL, URLSearchParams, parse, format, resolve, pathToFileURL, fileURLToPath }
