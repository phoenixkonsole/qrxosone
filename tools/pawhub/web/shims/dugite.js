/*
 * dugite for the page: git runs in pawhub-server (libgit2, native), not as a child process.
 * exec(args, path, options) sends the command line, the environment Desktop sets for git and
 * stdin, and reads stdout/stderr as they come (frames: '1' stdout, '2' stderr, 'x' exit code), so
 * progress parsers (processCallback) see stderr live. dugite's own error table (GitError,
 * parseError, the regexes) is used unchanged: it is plain JavaScript.
 */
import { EventEmitter } from 'events'
import { Buffer } from './buffer'
import { API } from './boot'
export { GitError, ExecError, GitErrorRegexes } from 'dugite/build/lib/errors'
export { parseError } from 'dugite/build/lib/parse-error'
export { parseBadConfigValueErrorInfo } from 'dugite/build/lib/parse-bad-config-value-error-info'
import { ExecError } from 'dugite/build/lib/errors'

/* the environment variables that change what git does; Desktop's trampoline, askpass and LFS
 * variables have no meaning for pawhub-server (credentials come from its own store) */
const DROP = new Set(['GIT_ASKPASS', 'GIT_EXEC_PATH', 'GIT_CONFIG_PARAMETERS', 'GIT_LFS_PROGRESS', 'GIT_TRACE',
  'GIT_SSH_COMMAND', 'GIT_TEMPLATE_DIR', 'GIT_CONFIG_SYSTEM', 'GIT_SSL_CAINFO', 'GIT_USER_AGENT'])
function gitEnv(env) {
  const out = []
  for (const [k, v] of Object.entries(env || {})) {
    if (v === undefined || v === null) continue
    if ((k.startsWith('GIT_') && !DROP.has(k)) || k === 'HOME') out.push(`${k}=${v}`)
  }
  return out
}

function encode(path, args, env, stdin) {
  const parts = ['GP1', path, String(args.length), ...args.map(String), String(env.length), ...env]
  const head = new TextEncoder().encode(parts.join('\0') + '\0')
  const body = stdin === undefined || stdin === null ? new Uint8Array(0)
    : typeof stdin === 'string' ? new TextEncoder().encode(stdin) : new Uint8Array(stdin.buffer ? stdin.buffer.slice(stdin.byteOffset, stdin.byteOffset + stdin.byteLength) : stdin)
  const all = new Uint8Array(head.length + body.length)
  all.set(head, 0); all.set(body, head.length)
  return all
}

class FakeStream extends EventEmitter {
  constructor() { super(); this.encoding = null }
  setEncoding(e) { this.encoding = e; return this }
  pipe(dest) { this.on('data', d => dest.write && dest.write(d)); this.on('end', () => dest.end && dest.end()); return dest }
  resume() { return this }
  pause() { return this }
  destroy() { return this }
}

class FakeChild extends EventEmitter {
  constructor() {
    super()
    this.stdout = new FakeStream()
    this.stderr = new FakeStream()
    const chunks = []
    this._stdin = chunks
    this.stdin = Object.assign(new EventEmitter(), {
      write: (d, enc, cb) => { chunks.push(typeof d === 'string' ? Buffer.from(d, enc) : Buffer.from(d)); if (typeof enc === 'function') enc(); if (cb) cb(); return true },
      end: (d) => { if (d) chunks.push(typeof d === 'string' ? Buffer.from(d) : Buffer.from(d)); },
      destroy: () => {},
      setDefaultEncoding: () => {},
    })
    this.exitCode = null
    this.signalCode = null
    this.pid = 1
    this.killed = false
    this._abort = new AbortController()
  }
  kill(sig) { this.killed = true; this.signalCode = sig || 'SIGTERM'; this._abort.abort(); return true }
}

function run(args, path, options) {
  options = options || {}
  const cp = new FakeChild()
  const p = (async () => {
    // processCallback first: callers attach listeners and may write stdin before git starts
    if (options.processCallback) options.processCallback(cp)
    await Promise.resolve()
    let stdin = options.stdin
    if (cp._stdin.length) stdin = Buffer.concat([...(stdin ? [Buffer.from(stdin)] : []), ...cp._stdin])
    const body = encode(path, args, gitEnv(options.env), stdin)
    if (options.signal) options.signal.addEventListener('abort', () => cp.kill())
    let res
    try {
      res = await fetch(API + 'git', { method: 'POST', body, cache: 'no-store', signal: cp._abort.signal })
    } catch (e) {
      const err = new ExecError(cp.killed ? 'The operation was aborted' : `PawHub: the git server is not reachable (${e.message})`, '', '', e)
      err.code = cp.killed ? 'ABORT_ERR' : 'ECONNREFUSED'
      throw err
    }
    if (!res.ok || !res.body) throw new ExecError(`PawHub: git request failed (${res.status})`, '', '', new Error(String(res.status)))
    const reader = res.body.getReader()
    const out = [], err = []
    let pend = new Uint8Array(0), code = -1
    const max = options.maxBuffer || Infinity
    let size = 0
    for (;;) {
      const { done, value } = await reader.read()
      if (done) break
      const all = new Uint8Array(pend.length + value.length)
      all.set(pend, 0); all.set(value, pend.length)
      let o = 0
      while (all.length - o >= 5) {
        const len = (all[o + 1] << 24 | all[o + 2] << 16 | all[o + 3] << 8 | all[o + 4]) >>> 0
        if (all.length - o - 5 < len) break
        const kind = String.fromCharCode(all[o])
        const data = Buffer.from(all.slice(o + 5, o + 5 + len))
        o += 5 + len
        if (kind === 'x') code = parseInt(data.toString(), 10)
        else {
          const stream = kind === '2' ? cp.stderr : cp.stdout
          ;(kind === '2' ? err : out).push(data)
          size += data.length
          stream.emit('data', stream.encoding ? data.toString(stream.encoding) : data)
          if (size > max) { cp.kill(); break }
        }
      }
      pend = all.slice(o)
    }
    cp.exitCode = code
    cp.stdout.emit('end'); cp.stderr.emit('end'); cp.stdout.emit('close'); cp.stderr.emit('close')
    cp.emit('exit', code, cp.signalCode)
    cp.emit('close', code, cp.signalCode)
    const so = Buffer.concat(out), se = Buffer.concat(err)
    if (size > max && options.maxBuffer) {
      const e = new ExecError('stdout maxBuffer length exceeded', so, se)
      e.code = 'ERR_CHILD_PROCESS_STDIO_MAXBUFFER'
      throw e
    }
    const buf = options.encoding === 'buffer'
    return { stdout: buf ? so : so.toString('utf8'), stderr: buf ? se : se.toString('utf8'), exitCode: code }
  })()
  return { cp, p }
}

export function exec(args, path, options) { return run(args, path, options).p }

/* spawn: the child at once; output by events */
export function spawn(args, path, options) {
  const { cp, p } = run(args, path, options)
  p.catch(e => cp.emit('error', e))
  return cp
}

export function resolveGitBinary() { return '/C/git' }
export function resolveGitExecPath() { return '/C' }
export function resolveGitDir() { return '/C' }
export function setupEnvironment(env) { return { env: { ...env }, gitLocation: '/C/git' } }
export function ignoreClosedInputStream() {}
export default { exec, spawn }
