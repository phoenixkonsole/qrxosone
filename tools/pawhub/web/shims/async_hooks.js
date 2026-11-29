/* async_hooks: Gecko has none; the hook object must exist (GitHub Desktop enables one at load).
 * AsyncLocalStorage keeps its value for synchronous code only (see README, Copilot is off). */
export function createHook() { return { enable() { return this }, disable() { return this } } }
export function executionAsyncId() { return 1 }
export function triggerAsyncId() { return 0 }
export class AsyncLocalStorage {
  constructor() { this._s = undefined }
  getStore() { return this._s }
  run(store, fn, ...a) { const p = this._s; this._s = store; try { return fn(...a) } finally { this._s = p } }
  enterWith(s) { this._s = s }
  exit(fn, ...a) { return this.run(undefined, fn, ...a) }
  disable() { this._s = undefined }
}
export class AsyncResource { constructor() {} runInAsyncScope(fn, t, ...a) { return fn.apply(t, a) } emitDestroy() { return this } bind(fn) { return fn } static bind(fn) { return fn } }
export default { createHook, executionAsyncId, triggerAsyncId, AsyncLocalStorage, AsyncResource }
