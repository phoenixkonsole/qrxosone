/*
 * onig-js: vscode-oniguruma's interface without WebAssembly, for Code - OSS on QRX OS One.
 *
 * ThunderCat's SpiderMonkey has no WebAssembly on the 68100EC64 (no wasm compiler for m68k64),
 * and TextMate highlighting in Code - OSS needs Oniguruma, which vscode-oniguruma ships as
 * onig.wasm. This module takes vscode-oniguruma's place in the web build (same file,
 * node_modules/vscode-oniguruma/release/main.js, same exports): each Oniguruma pattern of a
 * grammar is translated once into a native JavaScript RegExp by oniguruma-to-es (MIT, by Steven
 * Levithan; Shiki's JavaScript engine works the same way), and the scanner runs them with the
 * browser's own regex engine (irregexp).
 */
import { toRegExp } from 'oniguruma-to-es';

const NO_MATCH = 4294967295;
const cache = new Map();
let warned = 0;

function compile(source) {
	let re = cache.get(source);
	if (re === undefined) {
		try {
			re = toRegExp(source, {
				global: true,
				hasIndices: true,
				lazyCompileLength: 3000,
				rules: {
					allowOrphanBackrefs: true,
					asciiWordBoundaries: true,
					captureGroup: true,
					recursionLimit: 5,
					singleline: true
				},
				target: 'auto'
			});
		} catch (e) {
			// an Oniguruma feature without a JavaScript form: this rule of the grammar never
			// matches, the rest of the grammar works
			if (warned++ < 20) { console.warn('onig-js: pattern not supported:', source, e && e.message); }
			re = null;
		}
		cache.set(source, re);
	}
	return re;
}

function result(index, m) {
	const captureIndices = [];
	const ix = m.indices;
	for (let i = 0; i < ix.length; i++) {
		const r = ix[i];
		captureIndices.push(r ? { start: r[0], end: r[1], length: r[1] - r[0] } : { start: NO_MATCH, end: NO_MATCH, length: 0 });
	}
	return { index, captureIndices };
}

export class OnigString {
	constructor(content) { this.content = content; }
	dispose() { }
}

export class OnigScanner {
	constructor(sources) {
		this._res = sources.map(compile);
	}
	findNextMatchSync(string, startPosition, _options) {
		const str = typeof string === 'string' ? string : string.content;
		const res = this._res;
		let best = null, bestIndex = -1;
		for (let i = 0; i < res.length; i++) {
			const re = res[i];
			if (!re) { continue; }
			re.lastIndex = startPosition;
			const m = re.exec(str);
			if (!m) { continue; }
			if (m.index === startPosition) { return result(i, m); }   // nothing can start earlier
			if (best === null || m.index < best.index) { best = m; bestIndex = i; }
		}
		return best === null ? null : result(bestIndex, best);
	}
	dispose() { }
}

export function loadWASM(_options) { return Promise.resolve(); }
export function createOnigScanner(sources) { return new OnigScanner(sources); }
export function createOnigString(str) { return new OnigString(str); }
export function setDefaultDebugCall(_value) { }
