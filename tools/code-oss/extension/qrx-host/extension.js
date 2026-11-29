/*
 * qrx-host: QRX OS One for Code - OSS in the browser (ThunderCat).
 *
 * The workbench runs as a web application; this built-in web extension connects it to
 * qrxcode-server, the native program that serves it: a file system for the "qrx" scheme
 * ("qrx:/Work/src/main.c" is Work:src/main.c), file watching, file and text search (done
 * natively on all cores) and shells as terminals.
 *
 * The server's address and access token come from where this extension was loaded:
 * http://127.0.0.1:<port>/ext/<token>/qrx-host. Plain JavaScript, no build step.
 */
'use strict';
const vscode = require('vscode');

let API = '';
let PLATFORM = 'aros';

function apiBase(extensionUri) {
	const m = /^\/ext\/([0-9a-zA-Z]+)\/qrx-host/.exec(extensionUri.path);
	if (!m) { throw new Error('qrx-host: not loaded from qrxcode-server (' + extensionUri.toString() + ')'); }
	return `${extensionUri.scheme}://${extensionUri.authority}/api/${m[1]}/`;
}

function q(params) {
	const parts = [];
	for (const [k, v] of Object.entries(params)) {
		if (v === undefined || v === null) { continue; }
		for (const x of Array.isArray(v) ? v : [v]) { parts.push(encodeURIComponent(k) + '=' + encodeURIComponent(String(x))); }
	}
	return parts.join('&');
}

async function call(op, params, init) {
	const r = await fetch(API + op + '?' + q(params || {}), Object.assign({ cache: 'no-store' }, init || {}));
	return r;
}

function fsError(uri, body) {
	const code = body && body.code;
	switch (code) {
		case 'FileNotFound': return vscode.FileSystemError.FileNotFound(uri);
		case 'FileExists': return vscode.FileSystemError.FileExists(uri);
		case 'FileNotADirectory': return vscode.FileSystemError.FileNotADirectory(uri);
		case 'FileIsADirectory': return vscode.FileSystemError.FileIsADirectory(uri);
		case 'NoPermissions': return vscode.FileSystemError.NoPermissions(uri);
		default: return new vscode.FileSystemError((body && body.message) || ('qrxcode-server: ' + uri.toString()));
	}
}

async function check(r, uri) {
	if (r.ok) { return r; }
	let body = null;
	try { body = await r.json(); } catch { /* not JSON */ }
	throw fsError(uri, body);
}

function toType(t) {
	let r = 0;
	if (t & 1) { r |= vscode.FileType.File; }
	if (t & 2) { r |= vscode.FileType.Directory; }
	if (t & 64) { r |= vscode.FileType.SymbolicLink; }
	return r || vscode.FileType.Unknown;
}

/* ---------------------------------------------------------------- file system ------------ */
class QrxFileSystem {
	constructor() {
		this._emitter = new vscode.EventEmitter();
		this.onDidChangeFile = this._emitter.event;
		this._watches = new Map();
		this._seq = 0;
		this._polling = false;
	}

	async stat(uri) {
		const r = await check(await call('stat', { p: uri.path }), uri);
		const s = await r.json();
		const st = { type: toType(s.type), size: s.size, mtime: s.mtime, ctime: s.ctime };
		if (s.ro) { st.permissions = vscode.FilePermission.Readonly; }
		return st;
	}

	async readDirectory(uri) {
		const r = await check(await call('ls', { p: uri.path }), uri);
		const list = await r.json();
		return list.map(e => [e[0], toType(e[1])]);
	}

	async readFile(uri) {
		const r = await check(await call('read', { p: uri.path }), uri);
		return new Uint8Array(await r.arrayBuffer());
	}

	async writeFile(uri, content, options) {
		await check(await call('write', { p: uri.path, c: options.create ? 1 : 0, o: options.overwrite ? 1 : 0 },
			{ method: 'PUT', body: content }), uri);
	}

	async createDirectory(uri) {
		await check(await call('mkdir', { p: uri.path }, { method: 'POST' }), uri);
	}

	async delete(uri, options) {
		await check(await call('rm', { p: uri.path, r: options.recursive ? 1 : 0 }, { method: 'POST' }), uri);
	}

	async rename(from, to, options) {
		await check(await call('mv', { a: from.path, b: to.path, o: options.overwrite ? 1 : 0 }, { method: 'POST' }), from);
	}

	async copy(from, to, options) {
		await check(await call('cp', { a: from.path, b: to.path, o: options.overwrite ? 1 : 0 }, { method: 'POST' }), from);
	}

	watch(uri, options) {
		const key = { id: -1, disposed: false };
		const excludes = (options.excludes || []).filter(x => typeof x === 'string');
		call('watch', { p: uri.path, r: options.recursive ? 1 : 0, x: excludes }, { method: 'POST' })
			.then(r => r.json()).then(j => {
				key.id = j.id;
				if (key.disposed) { call('unwatch', { id: j.id }, { method: 'POST' }); }
			}).catch(() => { /* the poll below still brings our own changes */ });
		this._startPolling();
		return new vscode.Disposable(() => {
			key.disposed = true;
			if (key.id >= 0) { call('unwatch', { id: key.id }, { method: 'POST' }).catch(() => { }); }
		});
	}

	_startPolling() {
		if (this._polling) { return; }
		this._polling = true;
		const loop = async () => {
			for (; ;) {
				try {
					const r = await call('events', { s: this._seq, t: 25000 });
					const j = await r.json();
					this._seq = j.s;
					if (j.e.length) {
						this._emitter.fire(j.e.map(([type, path]) => ({ type, uri: vscode.Uri.from({ scheme: 'qrx', path }) })));
					}
				} catch {
					await new Promise(res => setTimeout(res, 2000));
				}
			}
		};
		loop();
	}
}

/* ---------------------------------------------------------------- search ----------------- */
function globsOf(list) {
	const out = [];
	for (const g of list || []) {
		if (typeof g === 'string') { out.push(g); }
		else if (g && typeof g.pattern === 'string') { out.push(g.pattern); }
	}
	return out;
}

async function streamLines(response, onLine, token) {
	const reader = response.body.getReader();
	const dec = new TextDecoder();
	let rest = '';
	for (; ;) {
		if (token && token.isCancellationRequested) { reader.cancel(); return; }
		const { value, done } = await reader.read();
		if (done) { break; }
		rest += dec.decode(value, { stream: true });
		let i;
		while ((i = rest.indexOf('\n')) >= 0) {
			const line = rest.slice(0, i);
			rest = rest.slice(i + 1);
			if (line) { onLine(JSON.parse(line)); }
		}
	}
	if (rest.trim()) { onLine(JSON.parse(rest)); }
}

function joinUri(folder, rel) {
	const base = folder.path.endsWith('/') ? folder.path : folder.path + '/';
	return folder.with({ path: base + rel });
}

const fileSearch = {
	async provideFileSearchResults(pattern, options, token) {
		const results = [];
		for (const fo of options.folderOptions || [options]) {
			const folder = fo.folder;
			const ctl = new AbortController();
			const sub = token.onCancellationRequested(() => ctl.abort());
			try {
				const r = await call('find', {
					p: folder.path, q: pattern || '', max: options.maxResults || 10000,
					i: globsOf(fo.includes), x: globsOf(fo.excludes)
				}, { signal: ctl.signal });
				await streamLines(r, (o) => { if (typeof o === 'string') { results.push(joinUri(folder, o)); } }, token);
			} catch (e) {
				if (!token.isCancellationRequested) { throw e; }
			} finally { sub.dispose(); }
		}
		return results;
	}
};

const textSearch = {
	async provideTextSearchResults(query, options, progress, token) {
		let limitHit = false;
		for (const fo of options.folderOptions || [options]) {
			const folder = fo.folder;
			const ctl = new AbortController();
			const sub = token.onCancellationRequested(() => ctl.abort());
			try {
				const r = await call('grep', {
					p: folder.path, q: query.pattern, re: query.isRegExp ? 1 : 0, cs: query.isCaseSensitive ? 1 : 0,
					w: query.isWordMatch ? 1 : 0, max: options.maxResults || 20000, fs: options.maxFileSize,
					i: globsOf(fo.includes), x: globsOf(fo.excludes)
				}, { signal: ctl.signal });
				await streamLines(r, (o) => {
					if (o.error) { throw new Error(o.error); }
					if (o.done) { limitHit = limitHit || !!o.limitHit; return; }
					const uri = joinUri(folder, o.f);
					for (const [line, text, off, ranges] of o.l) {
						const rs = ranges.map(([s, e]) => ({
							sourceRange: new vscode.Range(line, s, line, e),
							previewRange: new vscode.Range(0, s - off, 0, e - off)
						}));
						if (vscode.TextSearchMatch2) {
							progress.report(new vscode.TextSearchMatch2(uri, rs, text));
						} else {
							progress.report({ uri, ranges: rs.map(x => x.sourceRange), preview: { text, matches: rs.map(x => x.previewRange) } });
						}
					}
				}, token);
			} catch (e) {
				if (!token.isCancellationRequested) { throw e; }
			} finally { sub.dispose(); }
		}
		return { limitHit };
	}
};

/* ---------------------------------------------------------------- terminals -------------- */
/* "pty" (Linux test hosts): the server's tty does echo and line editing.
 * "line" (AROS): C:Shell on pipes; the line is edited here, sent on Enter; ISO-8859-1. */
class QrxShell {
	constructor(cwd) {
		this._write = new vscode.EventEmitter();
		this._close = new vscode.EventEmitter();
		this.onDidWrite = this._write.event;
		this.onDidClose = this._close.event;
		this._cwd = cwd;
		this._line = '';
		this._history = [];
		this._hpos = 0;
		this._closed = false;
		this._dec = null;
	}

	async open(dims) {
		try {
			const r = await call('term/open', { cwd: this._cwd, cols: dims ? dims.columns : 80, rows: dims ? dims.rows : 24 }, { method: 'POST' });
			if (!r.ok) { throw new Error(await r.text()); }
			const j = await r.json();
			this._id = j.id;
			this._mode = j.mode;
			this._dec = new TextDecoder(this._mode === 'line' ? 'iso-8859-1' : 'utf-8');
			this._readLoop();
		} catch (e) {
			this._write.fire('\r\nqrxcode-server: no shell (' + e.message + ')\r\n');
			this._close.fire(1);
		}
	}

	async _readLoop() {
		while (!this._closed) {
			let r;
			try { r = await call('term/read', { id: this._id, t: 20000 }); } catch { await new Promise(res => setTimeout(res, 1000)); continue; }
			if (r.status === 410) { this._closed = true; this._close.fire(0); return; }
			const data = new Uint8Array(await r.arrayBuffer());
			if (!data.length) { continue; }
			let text = this._dec.decode(data, { stream: true });
			if (this._mode === 'line') { text = text.replace(/\r?\n/g, '\r\n'); }
			this._write.fire(text);
		}
	}

	_send(s) {
		let body;
		if (this._mode === 'line') {
			body = new Uint8Array(s.length);
			for (let i = 0; i < s.length; i++) { const c = s.charCodeAt(i); body[i] = c < 256 ? c : 63; }
		} else { body = new TextEncoder().encode(s); }
		return call('term/write', { id: this._id }, { method: 'POST', body }).catch(() => { });
	}

	handleInput(data) {
		if (this._id === undefined) { return; }
		if (this._mode !== 'line') { this._send(data); return; }
		for (let i = 0; i < data.length; i++) {
			const c = data[i];
			if (c === '\x1b') {
				const seq = data.slice(i, i + 3);
				if (seq === '\x1b[A' || seq === '\x1b[B') {
					if (this._history.length) {
						this._hpos = Math.max(0, Math.min(this._history.length, this._hpos + (seq === '\x1b[A' ? -1 : 1)));
						this._replaceLine(this._history[this._hpos] || '');
					}
				}
				i += 2;
				continue;
			}
			if (c === '\r') {
				this._write.fire('\r\n');
				const line = this._line;
				if (line.trim()) { this._history.push(line); }
				this._hpos = this._history.length;
				this._line = '';
				this._send(line + '\n');
			} else if (c === '\x7f' || c === '\b') {
				if (this._line.length) { this._line = this._line.slice(0, -1); this._write.fire('\b \b'); }
			} else if (c === '\x03') {
				this._write.fire('^C\r\n');
				this._line = '';
				call('term/interrupt', { id: this._id }, { method: 'POST' }).catch(() => { });
			} else if (c === '\x15') {
				this._replaceLine('');
			} else if (c === '\x04') {
				if (!this._line) { this._send('EndShell\n'); }
			} else if (c >= ' ') {
				this._line += c;
				this._write.fire(c);
			}
		}
	}

	_replaceLine(s) {
		this._write.fire('\b \b'.repeat(this._line.length) + s);
		this._line = s;
	}

	setDimensions(d) {
		if (this._id !== undefined) { call('term/resize', { id: this._id, cols: d.columns, rows: d.rows }, { method: 'POST' }).catch(() => { }); }
	}

	close() {
		if (this._closed || this._id === undefined) { return; }
		this._closed = true;
		call('term/close', { id: this._id }, { method: 'POST' }).catch(() => { });
	}
}

function shellCwd() {
	const f = vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders.find(w => w.uri.scheme === 'qrx');
	return f ? f.uri.path : undefined;
}

function newShell(name) {
	const pty = new QrxShell(shellCwd());
	return { name: name || 'QRX Shell', pty };
}

/* ---------------------------------------------------------------- folder picker ---------- */
async function pickFolder(fs) {
	let path = '/';
	for (; ;) {
		let entries = [];
		try { entries = await fs.readDirectory(vscode.Uri.from({ scheme: 'qrx', path })); } catch { /* unreadable */ }
		const dirs = entries.filter(e => e[1] & vscode.FileType.Directory).map(e => e[0]).sort((a, b) => a.localeCompare(b));
		const items = [];
		if (path !== '/') { items.push({ label: '$(check) Open this folder', open: true }, { label: '$(arrow-up) ..', up: true }); }
		for (const d of dirs) { items.push({ label: '$(folder) ' + d, name: d }); }
		const shown = path === '/' ? 'Volumes and assigns' : path.slice(1).replace('/', ':') + (path.indexOf('/', 1) < 0 ? ':' : '');
		const pick = await vscode.window.showQuickPick(items, { placeHolder: shown, title: 'Open Folder on QRX OS One' });
		if (!pick) { return undefined; }
		if (pick.open) { return vscode.Uri.from({ scheme: 'qrx', path }); }
		if (pick.up) { path = path.slice(0, path.lastIndexOf('/')) || '/'; continue; }
		path = (path === '/' ? '' : path) + '/' + pick.name;
	}
}

/* ---------------------------------------------------------------- activation ------------- */
function activate(context) {
	API = apiBase(context.extensionUri);
	const fs = new QrxFileSystem();
	context.subscriptions.push(vscode.workspace.registerFileSystemProvider('qrx', fs, { isCaseSensitive: false }));

	const ws = vscode.workspace;
	if (ws.registerFileSearchProvider2) { context.subscriptions.push(ws.registerFileSearchProvider2('qrx', fileSearch)); }
	else if (ws.registerFileSearchProvider) {
		context.subscriptions.push(ws.registerFileSearchProvider('qrx', {
			provideFileSearchResults: (query, options, token) => fileSearch.provideFileSearchResults(query.pattern,
				{ folderOptions: [{ folder: options.folder, includes: options.includes, excludes: options.excludes }], maxResults: options.maxResults }, token)
		}));
	}
	if (ws.registerTextSearchProvider2) { context.subscriptions.push(ws.registerTextSearchProvider2('qrx', textSearch)); }

	call('info', {}).then(r => r.json()).then(j => { PLATFORM = j.platform; }).catch(() => { });

	context.subscriptions.push(vscode.window.registerTerminalProfileProvider('qrx.shell', {
		provideTerminalProfile() { return new vscode.TerminalProfile(newShell()); }
	}));
	context.subscriptions.push(vscode.commands.registerCommand('qrx.newShell', () => {
		vscode.window.createTerminal(newShell()).show();
	}));
	context.subscriptions.push(vscode.commands.registerCommand('qrx.openFolder', async () => {
		const uri = await pickFolder(fs);
		if (uri) { await vscode.commands.executeCommand('vscode.openFolder', uri); }
	}));
}

function deactivate() { }

module.exports = { activate, deactivate };
