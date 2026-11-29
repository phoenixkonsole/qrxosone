const custom = Symbol.for('nodejs.util.promisify.custom')
export function promisify(fn) {
  if (fn && fn[custom]) return fn[custom]
  return (...args) => new Promise((res, rej) => fn(...args, (e, ...r) => (e ? rej(e) : res(r.length > 1 ? r : r[0]))))
}
promisify.custom = custom
export function stripVTControlCharacters(s) {
  // eslint-disable-next-line no-control-regex
  return String(s).replace(/[\u001b\u009b][[\]()#;?]*(?:(?:(?:(?:;[-a-zA-Z\d/#&.:=?%@~_]+)*|[a-zA-Z\d]+(?:;[-a-zA-Z\d/#&.:=?%@~_]*)*)?\u0007)|(?:(?:\d{1,4}(?:;\d{0,4})*)?[\dA-PR-TZcf-nq-uy=><~]))/g, '')
}
export function inherits(c, p) { Object.setPrototypeOf(c.prototype, p.prototype); Object.setPrototypeOf(c, p) }
export function deprecate(fn) { return fn }
export function inspect(v) { try { return typeof v === 'string' ? v : JSON.stringify(v) } catch { return String(v) } }
export function format(f, ...a) { let i = 0; return String(f).replace(/%[sdifjoO%]/g, m => (m === '%%' ? '%' : inspect(a[i++]))) + (a.slice(i).length ? ' ' + a.slice(i).map(inspect).join(' ') : '') }
export function isDeepStrictEqual(a, b) { return JSON.stringify(a) === JSON.stringify(b) }
export const types = { isPromise: p => p instanceof Promise, isDate: d => d instanceof Date, isRegExp: r => r instanceof RegExp }
export const TextEncoder = globalThis.TextEncoder
export const TextDecoder = globalThis.TextDecoder
export function debuglog() { return () => {} }
export default { promisify, stripVTControlCharacters, inherits, deprecate, inspect, format, isDeepStrictEqual, types, TextEncoder, TextDecoder, debuglog }
