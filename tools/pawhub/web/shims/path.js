/* path for the page: POSIX (the paths of QRX OS One as the UI sees them: /Work/src/repo) and a small
 * win32 part, which GitHub Desktop's Windows editor list evaluates when it is loaded */
function cwd() { return (typeof process !== 'undefined' && process.cwd && process.cwd()) || '/' }

function normalizeArray(parts, abs) {
  const out = []
  for (const p of parts) {
    if (!p || p === '.') continue
    if (p === '..') { if (out.length && out[out.length - 1] !== '..') out.pop(); else if (!abs) out.push('..') }
    else out.push(p)
  }
  return out
}

const posix = {
  sep: '/', delimiter: ':',
  isAbsolute: p => String(p).startsWith('/'),
  normalize(p) {
    p = String(p)
    if (!p) return '.'
    const abs = p.startsWith('/'), trail = p.endsWith('/')
    let r = normalizeArray(p.split('/'), abs).join('/')
    if (!r && !abs) r = '.'
    if (r && trail) r += '/'
    return (abs ? '/' : '') + r
  },
  join(...a) {
    const s = a.filter(x => x !== undefined && x !== null && String(x).length).join('/')
    return s ? posix.normalize(s) : '.'
  },
  resolve(...a) {
    let r = '', abs = false
    for (let i = a.length - 1; i >= -1 && !abs; i--) {
      const p = i >= 0 ? String(a[i]) : cwd()
      if (!p) continue
      r = p + '/' + r
      abs = p.startsWith('/')
    }
    r = normalizeArray(r.split('/'), abs).join('/')
    return ((abs ? '/' : '') + r) || '.'
  },
  relative(from, to) {
    from = posix.resolve(from); to = posix.resolve(to)
    if (from === to) return ''
    const f = from.split('/').filter(Boolean), t = to.split('/').filter(Boolean)
    let i = 0
    while (i < f.length && i < t.length && f[i] === t[i]) i++
    return [...Array(f.length - i).fill('..'), ...t.slice(i)].join('/')
  },
  dirname(p) {
    p = String(p)
    if (!p) return '.'
    const abs = p.startsWith('/')
    p = p.replace(/\/+$/, '')
    const i = p.lastIndexOf('/')
    if (i < 0) return '.'
    if (i === 0) return '/'
    return p.slice(0, i) || (abs ? '/' : '.')
  },
  basename(p, ext) {
    p = String(p).replace(/\/+$/, '')
    let b = p.slice(p.lastIndexOf('/') + 1)
    if (ext && b.endsWith(ext) && b !== ext) b = b.slice(0, -ext.length)
    return b
  },
  extname(p) {
    const b = posix.basename(p), i = b.lastIndexOf('.')
    return i <= 0 ? '' : b.slice(i)
  },
  parse(p) {
    const root = String(p).startsWith('/') ? '/' : '', base = posix.basename(p), ext = posix.extname(p)
    const dir = posix.dirname(p)
    return { root, dir: dir === '.' && !String(p).includes('/') ? '' : dir, base, ext, name: ext ? base.slice(0, -ext.length) : base }
  },
  format(o) { const dir = o.dir || o.root || ''; const base = o.base || (o.name || '') + (o.ext || ''); return dir ? (dir.endsWith('/') ? dir + base : dir + '/' + base) : base },
  toNamespacedPath: p => p,
}

const win32 = {
  sep: '\\', delimiter: ';',
  isAbsolute: p => /^([a-zA-Z]:)?[\\/]/.test(String(p)) || /^\\\\/.test(String(p)),
  normalize(p) {
    p = String(p).replace(/\//g, '\\')
    const m = /^([a-zA-Z]:)?(\\?)/.exec(p), dev = m[1] || '', abs = !!m[2]
    const r = normalizeArray(p.slice(m[0].length).split('\\'), abs).join('\\')
    return dev + (abs ? '\\' : '') + r || '.'
  },
  join: (...a) => win32.normalize(a.filter(Boolean).join('\\')),
  resolve: (...a) => win32.normalize(a.filter(Boolean).join('\\')),
  basename: (p, e) => posix.basename(String(p).replace(/\\/g, '/'), e),
  dirname: p => posix.dirname(String(p).replace(/\\/g, '/')).replace(/\//g, '\\'),
  extname: p => posix.extname(String(p).replace(/\\/g, '/')),
  relative: (a, b) => posix.relative(String(a).replace(/\\/g, '/'), String(b).replace(/\\/g, '/')).replace(/\//g, '\\'),
  parse: p => posix.parse(String(p).replace(/\\/g, '/')),
  format: o => posix.format(o).replace(/\//g, '\\'),
  toNamespacedPath: p => p,
}

posix.posix = posix; posix.win32 = win32
win32.posix = posix; win32.win32 = win32
export default posix
export const { sep, delimiter, isAbsolute, normalize, join, resolve, relative, dirname, basename, extname, parse, format, toNamespacedPath } = posix
export { posix, win32 }
