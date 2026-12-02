/* child_process for the page: no processes from a browser page. Editors and shells are started by
 * pawhub-server where that makes sense (not yet); everything else fails like a missing program. */
import { EventEmitter } from 'events'
function enoent(cmd) { const e = new Error(`spawn ${cmd} ENOENT`); e.code = 'ENOENT'; return e }
export function spawn(cmd) {
  const c = new EventEmitter()
  c.stdout = new EventEmitter(); c.stderr = new EventEmitter(); c.stdin = { write() {}, end() {} }
  c.unref = () => c; c.kill = () => true; c.pid = undefined
  setTimeout(() => c.emit('error', enoent(cmd)), 0)
  return c
}
export function execFile(cmd, args, opts, cb) {
  cb = [args, opts, cb].find(x => typeof x === 'function')
  setTimeout(() => cb && cb(enoent(cmd), '', ''), 0)
  return spawn(cmd)
}
execFile[Symbol.for('nodejs.util.promisify.custom')] = cmd => Promise.reject(enoent(cmd))
export function exec(cmd, opts, cb) { return execFile(cmd, [], opts, cb) }
export function execSync(cmd) { throw enoent(cmd) }
export function execFileSync(cmd) { throw enoent(cmd) }
export function spawnSync(cmd) { return { error: enoent(cmd), status: null, stdout: '', stderr: '' } }
export class ChildProcess extends EventEmitter {}
export default { spawn, execFile, exec, execSync, execFileSync, spawnSync, ChildProcess }
