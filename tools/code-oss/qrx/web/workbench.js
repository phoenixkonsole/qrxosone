/*
 * Code - OSS for QRX OS One: starts the workbench (vscode-web's workbench.web.main.internal.js)
 * with the configuration qrxcode-server put into the page. After Code - OSS's
 * src/vs/code/browser/workbench/workbench.ts (MIT): folders and workspaces in the address
 * (?folder=qrx:/Work/src, ?workspace=..., ?ew=true for an empty window).
 */
import { create, URI } from '../out/vs/workbench/workbench.web.main.internal.js';

const config = JSON.parse(document.getElementById('vscode-workbench-web-configuration').getAttribute('data-settings'));

function workspaceFromUrl() {
	const query = new URL(document.location.href).searchParams;
	if (query.has('ew')) { return { found: true, workspace: undefined }; }
	if (query.has('folder')) { return { found: true, workspace: { folderUri: URI.parse(query.get('folder')) } }; }
	if (query.has('workspace')) { return { found: true, workspace: { workspaceUri: URI.parse(query.get('workspace')) } }; }
	return { found: false };
}

function targetUrl(workspace) {
	const base = `${document.location.origin}${document.location.pathname}`;
	if (!workspace) { return `${base}?ew=true`; }
	if (workspace.folderUri) { return `${base}?folder=${encodeURIComponent(URI.revive(workspace.folderUri).toString(true))}`; }
	if (workspace.workspaceUri) { return `${base}?workspace=${encodeURIComponent(URI.revive(workspace.workspaceUri).toString(true))}`; }
	return base;
}

function same(a, b) {
	if (!a || !b) { return a === b; }
	const ua = a.folderUri || a.workspaceUri, ub = b.folderUri || b.workspaceUri;
	return !!ua && !!ub && URI.revive(ua).toString() === URI.revive(ub).toString();
}

const fromUrl = workspaceFromUrl();
let workspace = fromUrl.found ? fromUrl.workspace : (config.folderUri ? { folderUri: URI.revive(config.folderUri) } : undefined);

const workspaceProvider = {
	workspace,
	trusted: true,
	payload: undefined,
	async open(target, options) {
		if (options && options.reuse && !options.payload && same(workspace, target)) { return true; }
		const href = targetUrl(target);
		if (options && options.reuse) { window.location.href = href; return true; }
		// ThunderCat on QRX OS One runs one window per program well; a new window would start a
		// second workbench in the same process, so the default is to reuse this one
		window.location.href = href;
		return true;
	}
};

document.getElementById('qrx-loading')?.remove();
create(document.body, {
	...config,
	workspaceProvider,
	windowIndicator: config.windowIndicator,
});
