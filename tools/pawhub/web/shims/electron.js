/*
 * electron for the page: PawHub has no Electron main process, so this module plays it inside the
 * page. ipcRenderer.invoke/send/sendSync go to the handlers below (the channel list is in
 * lib/ipc-shared.ts of GitHub Desktop), events "from main" are emitted to the page's listeners.
 * It also builds the application menu from GitHub Desktop's own template (build-default-menu.ts),
 * shows context menus as HTML, opens folders through the server (AROS's ASL requester) and opens
 * links in ThunderCat.
 */
import BOOT, { callJSON, apiUrl } from './boot'
import { promptForToken } from './pawhub-ui'

/* ---------------------------------------------------------------- events to the renderer -- */
const listeners = new Map()
function emitToRenderer(ch, ...args) {
  const set = listeners.get(ch)
  if (set) [...set].forEach(f => { try { f({ sender: null, senderId: 0 }, ...args) } catch (e) { console.error(e) } })
}

/* ---------------------------------------------------------------- menu emulation ---------- */
const roleLabels = {
  undo: 'Undo', redo: 'Redo', cut: 'Cut', copy: 'Copy', paste: 'Paste', selectall: 'Select all', selectAll: 'Select all',
  quit: 'Exit', togglefullscreen: 'Toggle full screen', toggleFullScreen: 'Toggle full screen', minimize: 'Minimize',
  close: 'Close', zoom: 'Zoom', about: 'About', hide: 'Hide', hideothers: 'Hide others', unhide: 'Show all', front: 'Bring all to front',
  services: 'Services', window: 'Window', help: 'Help', toggledevtools: 'Toggle developer tools', toggleDevTools: 'Toggle developer tools',
  reload: 'Reload', forcereload: 'Force reload', resetzoom: 'Reset zoom', zoomin: 'Zoom in', zoomout: 'Zoom out', delete: 'Delete',
}
const roleAccel = { undo: 'CmdOrCtrl+Z', redo: 'CmdOrCtrl+Shift+Z', cut: 'CmdOrCtrl+X', copy: 'CmdOrCtrl+C', paste: 'CmdOrCtrl+V', selectall: 'CmdOrCtrl+A', selectAll: 'CmdOrCtrl+A', togglefullscreen: 'F11' }

export class MenuItem {
  constructor(t, menu) {
    this.id = t.id
    this.role = t.role
    this.type = t.submenu ? 'submenu' : t.type || 'normal'
    this.label = t.label !== undefined ? t.label : (t.role && roleLabels[t.role]) || ''
    this.enabled = t.enabled !== undefined ? t.enabled : true
    this.visible = t.visible !== undefined ? t.visible : true
    this.checked = !!t.checked
    this.accelerator = t.accelerator || (t.role && roleAccel[t.role]) || null
    this.click = t.click
    this.menu = menu
    this.submenu = t.submenu ? (t.submenu instanceof Menu ? t.submenu : Menu.buildFromTemplate(t.submenu)) : null
    this.getDefaultRoleAccelerator = () => (t.role && roleAccel[t.role]) || undefined
  }
}

export class Menu {
  constructor() { this.items = [] }
  static buildFromTemplate(template) { const m = new Menu(); m.items = template.map(t => new MenuItem(t, m)); return m }
  static setApplicationMenu(m) { appMenu = m }
  static getApplicationMenu() { return appMenu }
  getMenuItemById(id) {
    for (const i of this.items) {
      if (i.id === id) return i
      if (i.submenu) { const r = i.submenu.getMenuItemById(id); if (r) return r }
    }
    return null
  }
  append(i) { this.items.push(i) }
  popup() {}
  closePopup() {}
}
let appMenu = null

async function menuModule() {
  return import(/* webpackMode: "eager" */ '@desktop/main-process/menu/build-default-menu')
}
async function menuModel() {
  return import(/* webpackMode: "eager" */ '@desktop/models/app-menu')
}
let lastLabels = { selectedShell: null, selectedExternalEditor: null, askForConfirmationOnRepositoryRemoval: false, askForConfirmationOnForcePush: false }

async function sendAppMenu() {
  if (!appMenu) {
    const { buildDefaultMenu } = await menuModule()
    appMenu = buildDefaultMenu(lastLabels)
  }
  const { menuFromElectronMenu } = await menuModel()
  emitToRenderer('app-menu', menuFromElectronMenu(appMenu))
}

async function rebuildMenu(labels) {
  lastLabels = labels
  const { buildDefaultMenu } = await menuModule()
  const next = buildDefaultMenu(labels)
  // keep the enabled state of the current menu (main.ts does the same)
  if (appMenu) {
    const walk = m => m.items.forEach(i => { const old = appMenu.getMenuItemById(i.id); if (old) i.enabled = old.enabled; if (i.submenu) walk(i.submenu) })
    walk(next)
  }
  appMenu = next
  sendAppMenu()
}

function runRole(role) {
  switch ((role || '').toLowerCase()) {
    case 'undo': document.execCommand('undo'); break
    case 'redo': document.execCommand('redo'); break
    case 'cut': document.execCommand('cut'); break
    case 'copy': document.execCommand('copy'); break
    case 'paste': document.execCommand('paste'); break
    case 'selectall': document.execCommand('selectAll'); break
    case 'togglefullscreen': document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen(); break
    case 'quit': case 'close': window.close(); break
  }
}

function clickItem(item) {
  if (!item || !item.enabled) return
  if (item.click) item.click(item, fakeWindow, {})
  else if (item.role) runRole(item.role)
}

/* the page's window as BrowserWindow, for menu clicks (build-default-menu.ts: emit(), zoom()) */
const webContents = {
  send: (ch, ...a) => emitToRenderer(ch, ...a),
  isDestroyed: () => false,
  get zoomFactor() { return zoom },
  set zoomFactor(z) { zoom = z; document.documentElement.style.zoom = String(z) },
  toggleDevTools() {}, openDevTools() {}, reload() { location.reload() }, getURL: () => location.href, id: 1,
}
let zoom = 1
export class BrowserWindow {
  static getAllWindows() { return [fakeWindow] }
  static getFocusedWindow() { return fakeWindow }
  static fromWebContents() { return fakeWindow }
}
const fakeWindow = Object.assign(Object.create(BrowserWindow.prototype), {
  webContents, isVisible: () => true, show() {}, focus() { window.focus() }, isFocused: () => document.hasFocus(),
  isMinimized: () => false, isMaximized: () => false, isFullScreen: () => !!document.fullscreenElement, setFullScreen(f) { f ? document.documentElement.requestFullscreen() : document.exitFullscreen() },
  close() { window.close() }, minimize() {}, maximize() {}, unmaximize() {}, id: 1,
})

/* keyboard: the accelerators of the application menu (Electron's native menu did this) */
function accelMatches(acc, e) {
  if (!acc) return false
  const parts = acc.split('+').map(p => p.toLowerCase())
  const key = parts.pop()
  const want = { ctrl: false, shift: false, alt: false }
  for (const p of parts) {
    if (p === 'cmdorctrl' || p === 'commandorcontrol' || p === 'ctrl' || p === 'control') want.ctrl = true
    else if (p === 'shift') want.shift = true
    else if (p === 'alt' || p === 'option') want.alt = true
  }
  if (want.ctrl !== (e.ctrlKey || e.metaKey) || want.shift !== e.shiftKey || want.alt !== e.altKey) return false
  const k = e.key.toLowerCase()
  const names = { plus: '+', minus: '-', escape: 'escape', esc: 'escape', enter: 'enter', return: 'enter', space: ' ', tab: 'tab', backspace: 'backspace', delete: 'delete', up: 'arrowup', down: 'arrowdown', left: 'arrowleft', right: 'arrowright' }
  return (names[key] || key) === k || (key.length === 1 && e.code === `Key${key.toUpperCase()}`) || (/^[0-9]$/.test(key) && e.code === `Digit${key}`)
}
function findAccel(menu, e) {
  for (const i of menu.items) {
    if (i.submenu) { const r = findAccel(i.submenu, e); if (r) return r }
    else if (i.visible && i.enabled && accelMatches(i.accelerator, e) && (i.click || !['copy', 'cut', 'paste', 'undo', 'redo', 'selectall'].includes((i.role || '').toLowerCase()))) return i
  }
  return null
}
if (typeof window !== 'undefined') {
  // the title bar with the application menu (patch 0002: styles for body.pawhub)
  const markBody = () => document.body && document.body.classList.add('pawhub')
  if (document.body) markBody(); else document.addEventListener('DOMContentLoaded', markBody)
  window.addEventListener('keydown', e => {
    if (!appMenu || e.defaultPrevented) return
    const item = findAccel(appMenu, e)
    if (item) { e.preventDefault(); clickItem(item) }
  }, true)
  window.addEventListener('focus', () => emitToRenderer('focus'))
  window.addEventListener('blur', () => emitToRenderer('blur'))
  document.addEventListener('fullscreenchange', () => emitToRenderer('window-state-changed', document.fullscreenElement ? 'full-screen' : 'normal'))
  if (window.matchMedia) window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change', () => emitToRenderer('native-theme-updated'))
}

/* ---------------------------------------------------------------- context menu (HTML) ----- */
let ctxEl = null
function closeCtx() { if (ctxEl) { ctxEl.remove(); ctxEl = null } }
let lastPointer = { x: 100, y: 100 }
if (typeof window !== 'undefined') {
  window.addEventListener('contextmenu', e => { lastPointer = { x: e.clientX, y: e.clientY } }, true)
  window.addEventListener('mousedown', e => { lastPointer = { x: e.clientX, y: e.clientY } }, true)
}
function showContextMenu(items) {
  closeCtx()
  return new Promise(resolve => {
    const root = document.createElement('div')
    root.className = 'pawhub-ctx'
    const done = v => { closeCtx(); document.removeEventListener('mousedown', outside, true); document.removeEventListener('keydown', esc, true); resolve(v) }
    const outside = e => { if (!root.contains(e.target)) done(null) }
    const esc = e => { if (e.key === 'Escape') { e.preventDefault(); done(null) } }
    const build = (list, path, x, y) => {
      const ul = document.createElement('div')
      ul.className = 'pawhub-ctx-menu'
      ul.style.left = `${x}px`; ul.style.top = `${y}px`
      list.forEach((it, i) => {
        if (it.visible === false) return
        if (it.type === 'separator') { const s = document.createElement('div'); s.className = 'pawhub-ctx-sep'; ul.appendChild(s); return }
        const b = document.createElement('div')
        b.className = 'pawhub-ctx-item' + (it.enabled === false ? ' disabled' : '')
        b.textContent = (it.type === 'checkbox' && it.checked ? '✓ ' : '') + String(it.label || '').replace(/&(.)/g, '$1') + (it.submenu ? '  ›' : '')
        if (it.submenu && it.submenu.length) {
          b.addEventListener('mouseenter', () => {
            ul.querySelectorAll('.pawhub-ctx-menu').forEach(n => n.remove())
            const r = b.getBoundingClientRect()
            const sub = build(it.submenu, [...path, i], r.right, r.top)
            ul.appendChild(sub)
          })
        } else if (it.enabled !== false) b.addEventListener('click', () => done([...path, i]))
        ul.appendChild(b)
      })
      return ul
    }
    root.appendChild(build(items, [], lastPointer.x, lastPointer.y))
    document.body.appendChild(root)
    ctxEl = root
    // keep it on screen
    const m = root.firstChild, r = m.getBoundingClientRect()
    if (r.bottom > innerHeight) m.style.top = `${Math.max(0, innerHeight - r.height - 4)}px`
    if (r.right > innerWidth) m.style.left = `${Math.max(0, innerWidth - r.width - 4)}px`
    setTimeout(() => { document.addEventListener('mousedown', outside, true); document.addEventListener('keydown', esc, true) }, 0)
  })
}

/* ---------------------------------------------------------------- dialogs ----------------- */
async function pickFolder(opts) {
  const start = (opts && opts.defaultPath) || BOOT.home
  try {
    const r = await callJSON('pick-folder', { title: (opts && (opts.title || opts.buttonLabel)) || 'Choose a folder', start })
    if (r) return r
    if (BOOT.platform === 'aros') return null
  } catch { /* the native requester is not there: ask in the page */ }
  const p = window.prompt('Folder (an AROS path such as Work:src/project or /Work/src/project):', start)
  if (!p) return null
  const m = /^([^/:]+):(.*)$/.exec(p.trim())
  return m ? `/${m[1]}${m[2] ? '/' + m[2].replace(/\/+$/, '') : ''}` : p.trim()
}

/* ---------------------------------------------------------------- shell ------------------- */
async function openExternal(url) {
  // GitHub sign-in: the browser flow of GitHub Desktop cannot come back to PawHub (no
  // x-github-desktop-auth:// handler); PawHub signs in with a token or the device flow instead
  const m = /\/login\/oauth\/authorize\?(.*)$/.exec(url)
  if (m) {
    const q = new URLSearchParams(m[1])
    const state = q.get('state')
    const token = await promptForToken(new URL(url).origin)
    if (token) emitToRenderer('url-action', { name: 'oauth', code: 'pawhub-token:' + token, state })
    return true
  }
  try {
    const r = await callJSON('open', { url })
    if (r) return true
  } catch { /* fall back to the page */ }
  window.open(url, '_blank', 'noopener')
  return true
}

export const shell = {
  beep() {},
  openPath: async () => '',
  openExternal,
  showItemInFolder() {},
  trashItem: async p => callJSON('fs/trash', { p }),
}

/* ---------------------------------------------------------------- ipc ---------------------- */
let themeSource = 'system'
let openedFromCommandLine = false
const invokeHandlers = {
  'get-path': name => (name === 'temp' ? '/T' : name === 'userData' ? BOOT.home : name === 'documents' ? (BOOT.platform === 'aros' ? '/Work' : BOOT.home) : BOOT.home),
  'get-app-architecture': () => 'x64',
  'get-app-path': () => '/PAWHUB_APP',
  'get-exec-path': () => '/PAWHUB_APP/pawhub',
  'is-running-under-arm64-translation': () => false,
  'move-to-trash': p => callJSON('fs/trash', { p }),
  'show-item-in-folder': () => undefined,
  'confirm-reveal-directory': () => false,
  'write-clipboard-text': async t => {
    try { await navigator.clipboard.writeText(t) } catch {
      const ta = document.createElement('textarea'); ta.value = t; document.body.appendChild(ta); ta.select(); document.execCommand('copy'); ta.remove()
    }
  },
  'show-contextual-menu': items => showContextMenu(items),
  'is-window-focused': () => document.hasFocus(),
  'open-external': url => openExternal(url),
  'is-in-application-folder': () => null,
  'move-to-applications-folder': () => undefined,
  'check-for-updates': () => undefined,
  'get-current-window-state': () => (document.fullscreenElement ? 'full-screen' : 'normal'),
  'get-current-window-zoom-factor': () => zoom,
  'resolve-proxy': () => 'DIRECT',
  'show-save-dialog': o => pickFolder(o),
  'show-open-dialog': o => pickFolder(o),
  'is-window-maximized': () => false,
  'get-apple-action-on-double-click': () => 'Maximize',
  'should-use-dark-colors': () => themeSource === 'dark' || (themeSource === 'system' && !!(window.matchMedia && matchMedia('(prefers-color-scheme: dark)').matches)),
  'save-guid': g => { try { localStorage.setItem('pawhub-guid', g) } catch {} },
  'get-guid': () => {
    let g = null
    try { g = localStorage.getItem('pawhub-guid') } catch {}
    if (!g) { g = (crypto.randomUUID ? crypto.randomUUID() : String(Math.random()).slice(2)); try { localStorage.setItem('pawhub-guid', g) } catch {} }
    return g
  },
  'show-notification': () => null,
  'get-notifications-permission': () => (typeof Notification !== 'undefined' ? Notification.permission : 'denied'),
  'request-notifications-permission': async () => (typeof Notification !== 'undefined' ? (await Notification.requestPermission()) === 'granted' : false),
}

const sendHandlers = {
  'renderer-ready': ms => {
    setTimeout(() => emitToRenderer('launch-timing-stats', { mainReadyTime: 0, loadTime: ms, rendererReadyTime: ms }), 0)
    // APPS:pawhub/Start Work:src/project: open (and add) that repository, as GitHub Desktop's CLI does
    if (BOOT.repository && !openedFromCommandLine) {
      openedFromCommandLine = true
      setTimeout(() => emitToRenderer('cli-action', { kind: 'open-repository', path: BOOT.repository }), 0)
    }
  },
  log: (level, msg) => { (console[level] || console.log).call(console, msg) },
  'uncaught-exception': err => showFatal(err),
  'send-error-report': () => {},
  'update-menu-state': state => {
    if (!appMenu) return
    for (const { id, state: s } of state) { const i = appMenu.getMenuItemById(id); if (i && s.enabled !== undefined) i.enabled = s.enabled }
    sendAppMenu()
  },
  'execute-menu-item-by-id': id => clickItem(appMenu && appMenu.getMenuItemById(id)),
  'get-app-menu': () => sendAppMenu().catch(e => console.error('PawHub: application menu', e)),
  'update-preferred-app-menu-item-labels': labels => rebuildMenu(labels).catch(e => console.error('PawHub: application menu', e)),
  'select-all-window-contents': () => document.execCommand('selectAll'),
  'focus-window': () => window.focus(),
  'unsafe-open-directory': () => {},
  'set-window-zoom-factor': z => { webContents.zoomFactor = z },
  'set-native-theme-source': s => { themeSource = s; emitToRenderer('native-theme-updated') },
  'quit-app': () => window.close(),
  'quit-and-install-updates': () => {},
}

function showFatal(err) {
  const d = document.createElement('div')
  d.className = 'pawhub-fatal'
  d.textContent = `PawHub stopped: ${err && (err.stack || err.message || err)}`
  document.body.appendChild(d)
}

export const ipcRenderer = {
  invoke: async (ch, ...a) => {
    const h = invokeHandlers[ch]
    if (!h) { console.warn(`PawHub: no handler for ${ch}`); return undefined }
    return h(...a)
  },
  send: (ch, ...a) => { const h = sendHandlers[ch]; if (h) h(...a) },
  sendSync: () => true,
  on(ch, fn) { if (!listeners.has(ch)) listeners.set(ch, new Set()); listeners.get(ch).add(fn); return this },
  once(ch, fn) { const w = (...x) => { this.removeListener(ch, w); fn(...x) }; return this.on(ch, w) },
  removeListener(ch, fn) { const s = listeners.get(ch); if (s) s.delete(fn); return this },
  off(ch, fn) { return this.removeListener(ch, fn) },
  removeAllListeners(ch) { if (ch) listeners.delete(ch); else listeners.clear(); return this },
}

export const webUtils = { getPathForFile: f => f.path || '' }
export const app = { getPath: n => invokeHandlers['get-path'](n), getVersion: () => __APP_VERSION__, getAppPath: () => '/PAWHUB_APP', getName: () => 'PawHub', quit: () => window.close() }
export const clipboard = { writeText: t => invokeHandlers['write-clipboard-text'](t), readText: () => '' }
export const nativeTheme = { shouldUseDarkColors: false, themeSource: 'system', on() {} }
export const contextBridge = { exposeInMainWorld() {} }
export const webFrame = { setZoomFactor(z) { webContents.zoomFactor = z }, getZoomFactor: () => zoom }
export const dialog = { showOpenDialog: async o => ({ canceled: false, filePaths: [await pickFolder(o)].filter(Boolean) }) }
export { emitToRenderer, apiUrl }
export default { ipcRenderer, shell, webUtils, app, clipboard, nativeTheme, contextBridge, webFrame, dialog, Menu, MenuItem, BrowserWindow }
