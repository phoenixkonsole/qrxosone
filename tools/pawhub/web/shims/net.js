/* net for the page: GitHub Desktop's trampoline server (askpass, credential helper) has no job here,
 * pawhub-server takes the credentials from its own store; the object must exist and listen */
import { EventEmitter } from 'events'
export function createServer() {
  const s = new EventEmitter()
  s.listen = (port, host, cb) => { setTimeout(() => { if (typeof cb === 'function') cb(); else if (typeof host === 'function') host(); s.emit('listening') }, 0); return s }
  s.address = () => ({ port: 1, address: '127.0.0.1', family: 'IPv4' })
  s.unref = () => s; s.ref = () => s
  s.close = cb => { if (cb) cb(); return s }
  return s
}
export const isIPv4 = s => /^(\d{1,3}\.){3}\d{1,3}$/.test(s)
export const isIPv6 = s => s.includes(':')
export const isIP = s => (isIPv4(s) ? 4 : isIPv6(s) ? 6 : 0)
export class Socket extends EventEmitter {}
export class Server extends EventEmitter {}
export default { createServer, isIPv4, isIPv6, isIP, Socket, Server }
