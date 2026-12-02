/*
 * PawHub: the page's link to pawhub-server. window.BOOT is written into index.html by the server
 * (port, access token, home, the repository given on the command line); every shim talks to the
 * server through these helpers.
 */
const BOOT = (typeof window !== 'undefined' && window.BOOT) || (typeof self !== 'undefined' && self.BOOT) || {
  token: '', home: '/SYS/Home/PawHub', repository: null, platform: 'aros', cpus: 1, static: '',
}
export default BOOT
export const API = `/api/${BOOT.token}/`
/* where the app's own files live as far as the code is concerned (__dirname); the fs shim serves
 * paths below it from the static directory over HTTP */
export const APP_ROOT = '/PAWHUB_APP'

export function apiUrl(op, params) {
  const q = new URLSearchParams()
  for (const [k, v] of Object.entries(params || {})) {
    if (Array.isArray(v)) v.forEach(x => q.append(k, x))
    else if (v !== undefined && v !== null) q.append(k, String(v))
  }
  const qs = q.toString()
  return API + op + (qs ? '?' + qs : '')
}

export async function call(op, params, body, method) {
  const r = await fetch(apiUrl(op, params), { method: method || (body !== undefined ? 'POST' : 'GET'), body, cache: 'no-store' })
  return r
}

export async function callJSON(op, params, body) {
  const r = await call(op, params, body)
  const j = await r.json()
  if (!r.ok) throw nodeError(j, params && (params.p || params.from))
  return j
}

/* blocking request (sync fs calls); allowed for same-origin XHR in Gecko */
export function callSync(op, params, body, binary) {
  const x = new XMLHttpRequest()
  x.open(body !== undefined ? 'POST' : 'GET', apiUrl(op, params), false)
  if (binary) x.overrideMimeType('text/plain; charset=x-user-defined')
  x.send(body === undefined ? null : body)
  return x
}

export function nodeError(j, path) {
  const e = new Error(`${j.code || 'EIO'}: ${j.message || 'error'}${path ? `, '${path}'` : ''}`)
  e.code = j.code || 'EIO'
  e.errno = j.errno || -5
  if (path) e.path = path
  return e
}

/* a static file of the app: /PAWHUB_APP/static/x.png -> /static/<build>/static/x.png */
export function appUrl(p) {
  const rel = p.startsWith(APP_ROOT) ? p.slice(APP_ROOT.length) : p
  return `${BOOT.static}${rel.startsWith('/') ? rel.slice(1) : rel}`
}
