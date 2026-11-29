export function unescape(s) { try { return decodeURIComponent(String(s).replace(/\+/g, ' ')) } catch { return String(s) } }
export function escape(s) { return encodeURIComponent(s) }
export function parse(s) { return Object.fromEntries(new URLSearchParams(s)) }
export function stringify(o) { return new URLSearchParams(o).toString() }
export const decode = parse, encode = stringify
export default { unescape, escape, parse, stringify, decode, encode }
