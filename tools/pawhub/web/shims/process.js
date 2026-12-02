/* process for the page: an EventEmitter with Node's fields, as GitHub Desktop's renderer expects
 * (Electron with nodeIntegration gave it the real one) */
import { EventEmitter } from 'events'
import BOOT, { APP_ROOT } from './boot'

const p = new EventEmitter()
Object.assign(p, {
  env: { HOME: BOOT.home, LANG: 'en_US.UTF-8', TERM: 'dumb', USER: 'user', PATH: '/C' },
  platform: 'linux',
  arch: 'x64',
  type: 'renderer',
  pid: 1,
  execPath: `${APP_ROOT}/pawhub`,
  version: 'v24.0.0',
  versions: { node: '24.0.0', electron: '0', chrome: '0', v8: '0' },
  argv: [],
  title: 'PawHub',
  browser: true,
  cwd: () => BOOT.repository || BOOT.home,
  chdir: () => {},
  exit: () => {},
  umask: () => 0o22,
  uptime: () => performance.now() / 1000,
  hrtime: Object.assign((prev) => {
    const t = performance.now(), s = Math.floor(t / 1000), ns = Math.floor((t % 1000) * 1e6)
    if (!prev) return [s, ns]
    let ds = s - prev[0], dn = ns - prev[1]
    if (dn < 0) { ds--; dn += 1e9 }
    return [ds, dn]
  }, { bigint: () => BigInt(Math.floor(performance.now() * 1e6)) }),
  memoryUsage: () => ({ rss: 0, heapTotal: 0, heapUsed: 0, external: 0 }),
  nextTick: (f, ...a) => queueMicrotask(() => f(...a)),
  emitWarning: (w) => console.warn(w),
  getuid: () => 0,
  getgid: () => 0,
})
if (typeof window !== 'undefined') {
  window.addEventListener('error', e => { if (p.listenerCount('uncaughtException')) p.emit('uncaughtException', e.error || new Error(e.message)) })
}
export default p
