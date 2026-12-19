/*
 * PawHub's storage: IndexedDB and localStorage of the page kept by PawHub itself, in files of its
 * home (<home>/Storage/indexeddb.json, localstorage.json), written through pawhub-server.
 *
 * GitHub Desktop keeps its repository list, the GitHub users, pull requests and issues in
 * IndexedDB (Dexie) and its settings in localStorage. Gecko on AROS cannot create the quota
 * manager's storage.sqlite (NS_ERROR_STORAGE_IOERR), so both would be lost or fail in ThunderCat;
 * and a profile reset would take the user's repository list with it. This bundle runs before the
 * renderer: it puts fake-indexeddb (in memory) in place of window.indexedDB, fills it and
 * localStorage from the files, hides BroadcastChannel (below), then loads renderer.js. Each
 * finished write transaction and each localStorage change saves the file again (after a short
 * pause; localStorage also at once when the page goes).
 */
import { indexedDB as fakeIDB, IDBDatabase as FDatabase } from 'fake-indexeddb'
import * as F from 'fake-indexeddb'
import BOOT, { apiUrl } from './boot'

const DIR = `${BOOT.home}/Storage`
const IDB_FILE = `${DIR}/indexeddb.json`
const LS_FILE = `${DIR}/localstorage.json`
const SAVE_DELAY = 400

/* ------------------------------------------------------------------ file access ---------- */
function readSync(p) {
  try {
    const x = new XMLHttpRequest()
    x.open('GET', apiUrl('fs/read', { p }), false)
    x.send(null)
    return x.status === 200 ? x.responseText : null
  } catch { return null }
}
let dirMade = false
function writeFile(p, text, sync) {
  /* a temporary file, then renamed over the old one: a crash never leaves half a file */
  const steps = []
  if (!dirMade) { steps.push(['POST', apiUrl('fs/mkdir', { p: DIR, r: 1 }), '']); dirMade = true }
  steps.push(['POST', apiUrl('fs/write', { p: p + '.new' }), text])
  steps.push(['POST', apiUrl('fs/rename', { from: p + '.new', to: p }), ''])
  if (sync) {
    for (const [m, u, b] of steps) { try { const x = new XMLHttpRequest(); x.open(m, u, false); x.send(b) } catch {} }
    return Promise.resolve()
  }
  return steps.reduce((pr, [m, u, b]) => pr.then(() => fetch(u, { method: m, body: b, cache: 'no-store' })), Promise.resolve())
    .catch(e => console.error('PawHub storage: saving', p, 'failed', e))
}

/* JSON with the types IndexedDB keeps that JSON does not (Date, binary data, Map, Set) */
const TAG = '\u0000pawhub'
function enc(v) {
  if (v instanceof Date) return { [TAG]: 'date', v: v.getTime() }
  if (v instanceof ArrayBuffer) return { [TAG]: 'ab', v: b64(new Uint8Array(v)) }
  if (ArrayBuffer.isView(v)) return { [TAG]: 'u8', v: b64(new Uint8Array(v.buffer, v.byteOffset, v.byteLength)), t: v.constructor.name }
  if (v instanceof Map) return { [TAG]: 'map', v: [...v].map(([k, x]) => [enc(k), enc(x)]) }
  if (v instanceof Set) return { [TAG]: 'set', v: [...v].map(enc) }
  if (Array.isArray(v)) return v.map(enc)
  if (v && typeof v === 'object') { const o = {}; for (const k of Object.keys(v)) if (v[k] !== undefined) o[k] = enc(v[k]); return o }
  if (typeof v === 'number' && !Number.isFinite(v)) return { [TAG]: 'num', v: String(v) }
  return v
}
function dec(v) {
  if (Array.isArray(v)) return v.map(dec)
  if (v && typeof v === 'object') {
    const t = v[TAG]
    if (t === 'date') return new Date(v.v)
    if (t === 'ab') return unb64(v.v).buffer
    if (t === 'u8') { const u = unb64(v.v); const C = globalThis[v.t] || Uint8Array; return C === Uint8Array ? u : new C(u.buffer, 0, u.byteLength / (C.BYTES_PER_ELEMENT || 1)) }
    if (t === 'map') return new Map(v.v.map(([k, x]) => [dec(k), dec(x)]))
    if (t === 'set') return new Set(v.v.map(dec))
    if (t === 'num') return Number(v.v)
    const o = {}; for (const k of Object.keys(v)) o[k] = dec(v[k]); return o
  }
  return v
}
function b64(u) { let s = ''; for (let i = 0; i < u.length; i += 0x8000) s += String.fromCharCode.apply(null, u.subarray(i, i + 0x8000)); return btoa(s) }
function unb64(s) { const b = atob(s); const u = new Uint8Array(b.length); for (let i = 0; i < b.length; i++) u[i] = b.charCodeAt(i); return u }

/* ------------------------------------------------------------------ localStorage --------- */
class PawStorage {
  constructor(data) { Object.defineProperty(this, '_d', { value: new Map(Object.entries(data || {})) }) }
  get length() { return this._d.size }
  key(i) { return [...this._d.keys()][i] ?? null }
  getItem(k) { k = String(k); return this._d.has(k) ? this._d.get(k) : null }
  setItem(k, v) { k = String(k); v = String(v); if (this._d.get(k) !== v) { this._d.set(k, v); lsChanged() } }
  removeItem(k) { if (this._d.delete(String(k))) lsChanged() }
  clear() { if (this._d.size) { this._d.clear(); lsChanged() } }
  toJSON() { return Object.fromEntries(this._d) }
}
let lsTimer = 0
function lsSave(sync) { clearTimeout(lsTimer); lsTimer = 0; return writeFile(LS_FILE, JSON.stringify(localStore), sync) }
function lsChanged() { if (!lsTimer) lsTimer = setTimeout(() => lsSave(false), SAVE_DELAY) }

let lsData = {}
{
  const t = readSync(LS_FILE)
  if (t) { try { lsData = JSON.parse(t) } catch (e) { console.error('PawHub storage: localstorage.json unreadable', e) } }
}
const localStore = new PawStorage(lsData)
/* bracket access (localStorage.foo) as with the real Storage */
const localProxy = new Proxy(localStore, {
  get(t, k) {
    if (typeof k === 'symbol' || k in t) { const v = Reflect.get(t, k, t); return typeof v === 'function' ? v.bind(t) : v }
    return t.getItem(k) ?? undefined
  },
  set(t, k, v) { if (typeof k === 'symbol' || k in t) return Reflect.set(t, k, v); t.setItem(k, v); return true },
  deleteProperty(t, k) { t.removeItem(k); return true },
  has(t, k) { return k in t || t._d.has(String(k)) },
  ownKeys(t) { return [...t._d.keys()] },
  getOwnPropertyDescriptor(t, k) { return t._d.has(String(k)) ? { value: t._d.get(String(k)), enumerable: true, configurable: true, writable: true } : undefined },
})
Object.defineProperty(window, 'localStorage', { value: localProxy, configurable: true, enumerable: true })

/* ------------------------------------------------------------------ IndexedDB ------------- */
for (const n of ['IDBCursor', 'IDBCursorWithValue', 'IDBDatabase', 'IDBFactory', 'IDBIndex', 'IDBKeyRange', 'IDBObjectStore',
  'IDBOpenDBRequest', 'IDBRequest', 'IDBTransaction', 'IDBVersionChangeEvent']) {
  if (F[n]) Object.defineProperty(window, n, { value: F[n], configurable: true, writable: true })
}
Object.defineProperty(window, 'indexedDB', { value: fakeIDB, configurable: true, enumerable: true })

function req(r) { return new Promise((ok, bad) => { r.onsuccess = () => ok(r.result); r.onerror = () => bad(r.error) }) }
function txDone(t) { return new Promise((ok, bad) => { t.oncomplete = ok; t.onerror = t.onabort = () => bad(t.error) }) }

let dumping = false
async function dumpAll() {
  dumping = true
  try {
    const out = { format: 1, databases: [] }
    for (const { name } of await fakeIDB.databases()) {
      const db = await req(fakeIDB.open(name))
      db.onversionchange = () => db.close()
      try {
        const names = [...db.objectStoreNames]
        const d = { name, version: db.version, stores: [] }
        if (names.length) {
          const t = db.transaction(names, 'readonly')
          for (const sn of names) {
            const s = t.objectStore(sn)
            const st = { name: sn, keyPath: s.keyPath, autoIncrement: s.autoIncrement, indexes: [] }
            for (const ixn of s.indexNames) { const ix = s.index(ixn); st.indexes.push({ name: ixn, keyPath: ix.keyPath, unique: ix.unique, multiEntry: ix.multiEntry }) }
            const [values, keys] = await Promise.all([req(s.getAll()), s.keyPath === null ? req(s.getAllKeys()) : null])
            st.values = values.map(enc)
            if (keys) st.keys = keys.map(enc)
            d.stores.push(st)
          }
          await txDone(t)
        }
        out.databases.push(d)
      } finally { db.close() }
    }
    return JSON.stringify(out)
  } finally { dumping = false }
}

async function restoreAll(text) {
  let data
  try { data = JSON.parse(text) } catch (e) { console.error('PawHub storage: indexeddb.json unreadable', e); return }
  for (const d of data.databases || []) {
    const r = fakeIDB.open(d.name, d.version)
    r.onupgradeneeded = () => {
      const db = r.result
      for (const st of d.stores) {
        const s = db.createObjectStore(st.name, { keyPath: st.keyPath, autoIncrement: st.autoIncrement })
        for (const ix of st.indexes) s.createIndex(ix.name, ix.keyPath, { unique: ix.unique, multiEntry: ix.multiEntry })
        st.values.forEach((v, i) => { if (st.keys) s.put(dec(v), dec(st.keys[i])); else s.put(dec(v)) })
      }
    }
    try { (await req(r)).close() } catch (e) { console.error('PawHub storage: restoring', d.name, 'failed', e) }
  }
}

let idbTimer = 0, idbSaving = null, idbAgain = false
function idbSave(sync) {
  clearTimeout(idbTimer); idbTimer = 0
  if (idbSaving) { idbAgain = true; return idbSaving }
  idbSaving = dumpAll().then(t => writeFile(IDB_FILE, t, sync)).catch(e => console.error('PawHub storage: IndexedDB not saved', e))
    .finally(() => { idbSaving = null; if (idbAgain) { idbAgain = false; idbChanged() } })
  return idbSaving
}
function idbChanged() { if (!dumping && !idbTimer) idbTimer = setTimeout(() => idbSave(false), SAVE_DELAY) }

/* every write transaction that completes, and every upgrade, marks the store as changed */
const origTransaction = FDatabase.prototype.transaction
FDatabase.prototype.transaction = function (stores, mode, ...rest) {
  const t = origTransaction.call(this, stores, mode, ...rest)
  if (mode === 'readwrite') t.addEventListener('complete', idbChanged)
  return t
}
const origOpen = fakeIDB.open.bind(fakeIDB)
const origDelete = fakeIDB.deleteDatabase.bind(fakeIDB)
let restored = false
fakeIDB.open = function (...a) {
  const r = origOpen(...a)
  if (restored) r.addEventListener('upgradeneeded', () => r.transaction && r.transaction.addEventListener('complete', idbChanged))
  return r
}
fakeIDB.deleteDatabase = function (...a) { const r = origDelete(...a); r.addEventListener('success', idbChanged); return r }

/* the last changes when the window closes: a synchronous write of the localStorage file (the
 * IndexedDB dump is asynchronous, it is written by the timer within SAVE_DELAY of the change) */
window.addEventListener('pagehide', () => { if (lsTimer) lsSave(true) })

/* ------------------------------------------------------------------ BroadcastChannel ------ */
/* Dexie opens a BroadcastChannel when it loads and posts to it on each write, for other tabs. PawHub
 * has one window; in ThunderCat on AROS a BroadcastChannel (Gecko's PBackground, as IndexedDB and
 * fetch with keepalive) is followed by an abort of Gecko's IPC thread. Without it, Dexie tells its
 * own page through DOM events. */
try { Object.defineProperty(window, 'BroadcastChannel', { value: undefined, configurable: true, writable: true }) } catch {}

/* ------------------------------------------------------------------ trace (tests) --------- */
/* With a file <home>/trace-js, the page notes the first calls of APIs that may need more than the
 * page itself (workers, outside images, canvas, sockets, observers, ...) and a heartbeat in
 * <home>/trace-js.log, written at once (synchronous): the last line before a browser crash says
 * what the page was doing. */
if (readSync(`${BOOT.home}/trace-js`) !== null) {
  const LOG = `${BOOT.home}/trace-js.log`
  const t0 = Date.now()
  const note = msg => { try { const x = new XMLHttpRequest(); x.open('POST', apiUrl('fs/write', { p: LOG, append: 1 }), false); x.send(`${Date.now() - t0} ${msg}\n`) } catch {} }
  const seen = new Map()
  const once = (k, detail) => { const n = (seen.get(k) || 0) + 1; seen.set(k, n); if (n <= 3) note(`${k} ${detail || ''}`.slice(0, 300)) }
  note(`start ${navigator.userAgent}`)
  const wrapCtor = n => { const C = window[n]; if (typeof C !== 'function') return; window[n] = new Proxy(C, { construct(T, args) { once(n, String(args[0] || '')); return Reflect.construct(T, args) } }) }
  ;['Worker', 'SharedWorker', 'WebSocket', 'EventSource', 'Notification', 'ResizeObserver', 'IntersectionObserver', 'MutationObserver',
    'FontFace', 'Audio', 'AudioContext', 'OffscreenCanvas', 'RTCPeerConnection', 'MessageChannel', 'Blob', 'File', 'FileReader', 'Request'].forEach(wrapCtor)
  const wrapFn = (obj, n, label) => { const f = obj && obj[n]; if (typeof f !== 'function') return; obj[n] = function (...a) { once(label, a.length ? String(a[0]).slice(0, 200) : ''); return f.apply(this, a) } }
  const ofetch = window.fetch
  window.fetch = function (u, ...a) { const k = String(u && u.url || u).replace(/\/api\/[^/]+\//, '/api/').replace(/\?.*/, ''); once(`fetch ${k}`, String(u && u.url || u).slice(0, 160)); return ofetch.call(this, u, ...a) }
  wrapFn(window, 'open', 'window.open'); wrapFn(window, 'matchMedia', 'matchMedia')
  wrapFn(window, 'createImageBitmap', 'createImageBitmap'); wrapFn(window, 'requestIdleCallback', 'requestIdleCallback')
  wrapFn(URL, 'createObjectURL', 'URL.createObjectURL'); wrapFn(HTMLCanvasElement.prototype, 'getContext', 'canvas.getContext')
  wrapFn(HTMLCanvasElement.prototype, 'toDataURL', 'canvas.toDataURL'); wrapFn(XMLHttpRequest.prototype, 'open', 'xhr.open')
  if (navigator.clipboard) { wrapFn(navigator.clipboard, 'writeText', 'clipboard.writeText'); wrapFn(navigator.clipboard, 'readText', 'clipboard.readText') }
  if (navigator.permissions) wrapFn(navigator.permissions, 'query', 'permissions.query')
  if (document.fonts) { wrapFn(document.fonts, 'load', 'fonts.load'); wrapFn(document.fonts, 'check', 'fonts.check') }
  const img = Object.getOwnPropertyDescriptor(HTMLImageElement.prototype, 'src')
  Object.defineProperty(HTMLImageElement.prototype, 'src', { ...img, set(v) { if (!/^(data:|blob:|\/|https?:\/\/127\.0\.0\.1)/.test(String(v))) once('img.src', v); img.set.call(this, v) } })
  const setAttr = Element.prototype.setAttribute
  Element.prototype.setAttribute = function (k, v) { if ((k === 'src' || k === 'srcset') && !/^(data:|blob:|\/|https?:\/\/127\.0\.0\.1)/.test(String(v))) once(`${this.localName}.${k}`, v); return setAttr.call(this, k, v) }
  window.addEventListener('error', e => note(`error ${e.message} ${e.filename}:${e.lineno}`))
  window.addEventListener('unhandledrejection', e => note(`rejection ${e.reason && (e.reason.stack || e.reason)}`.slice(0, 600)))
  let beat = 0
  setInterval(() => note(`beat ${++beat} ${location.hash} ${document.title} ${document.querySelectorAll('*').length} elements`), 1000)
  window.PAWHUB_TRACE = note
}

/* ------------------------------------------------------------------ start ---------------- */
/* the window is there: pawhub-server ends by itself when no request came for a while (--idle-exit),
 * and a page waiting for the user sends none */
setInterval(() => { fetch(apiUrl('ping'), { cache: 'no-store' }).catch(() => {}) }, 5000)
window.PAWHUB_STORAGE = { save: () => Promise.all([lsSave(false), idbSave(false)]), dump: dumpAll }
;(async () => {
  const t = readSync(IDB_FILE)
  if (t) await restoreAll(t)
  restored = true
  const s = document.createElement('script')
  s.src = `${BOOT.static}renderer.js`
  document.body.appendChild(s)
})()
