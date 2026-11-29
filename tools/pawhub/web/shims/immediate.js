/* setImmediate for the page: a message to ourselves runs sooner than setTimeout(0) */
const queue = new Map()
let next = 1
const ch = typeof MessageChannel !== 'undefined' ? new MessageChannel() : null
if (ch) ch.port1.onmessage = e => { const f = queue.get(e.data); if (f) { queue.delete(e.data); f() } }
export function setImmediate(fn, ...args) {
  const id = next++
  queue.set(id, () => fn(...args))
  if (ch) ch.port2.postMessage(id); else setTimeout(() => { const f = queue.get(id); queue.delete(id); f && f() }, 0)
  return id
}
export function clearImmediate(id) { queue.delete(id) }
