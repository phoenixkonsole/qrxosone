/*
 * PawHub's own bits of interface: the sign-in dialog (GitHub Desktop signs in through the system
 * browser and a custom URL scheme, which a page in ThunderCat cannot receive) and the styles of
 * the HTML context menu.
 *
 * Sign-in: a personal access token, or the OAuth device flow when the build has a client ID of a
 * PawHub OAuth app (PAWHUB_OAUTH_CLIENT_ID; never GitHub Desktop's own app). The token is handed
 * to GitHub Desktop's sign-in code as the "code" of the OAuth redirect (lib/oauth-token.ts is
 * patched to take it as is).
 */
import BOOT, { apiUrl } from './boot'

const css = `
.pawhub-ctx-menu{position:fixed;z-index:100000;min-width:180px;background:var(--box-background-color,#fff);color:var(--text-color,#24292e);
 border:1px solid var(--box-border-color,#d1d5da);border-radius:6px;box-shadow:0 8px 24px rgba(0,0,0,.2);padding:4px 0;font:12px var(--font-family,sans-serif)}
.pawhub-ctx-item{padding:5px 18px;white-space:nowrap;cursor:default}
.pawhub-ctx-item:hover{background:var(--box-selected-active-background-color,#0366d6);color:var(--box-selected-active-text-color,#fff)}
.pawhub-ctx-item.disabled{opacity:.45}.pawhub-ctx-item.disabled:hover{background:none;color:inherit}
.pawhub-ctx-sep{height:1px;margin:4px 0;background:var(--box-border-color,#d1d5da)}
.pawhub-overlay{border:none;padding:0;background:transparent;max-width:none;max-height:none}.pawhub-overlay::backdrop{background:rgba(0,0,0,.45)}
.pawhub-dialog{width:440px;max-width:92vw;background:var(--background-color,#fff);color:var(--text-color,#24292e);border-radius:8px;padding:20px 22px;
 box-shadow:0 12px 40px rgba(0,0,0,.35);font:13px var(--font-family,sans-serif)}
.pawhub-dialog h2{margin:0 0 10px;font-size:16px}.pawhub-dialog p{margin:8px 0;line-height:1.45}
.pawhub-dialog input{width:100%;box-sizing:border-box;padding:6px 8px;margin:6px 0 10px;font:13px monospace}
.pawhub-dialog .row{display:flex;gap:8px;justify-content:flex-end;margin-top:12px}
.pawhub-dialog button{padding:5px 14px}.pawhub-code{font:bold 22px monospace;letter-spacing:3px;text-align:center;margin:12px 0}
.pawhub-fatal{position:fixed;left:0;right:0;bottom:0;z-index:100002;background:#b00020;color:#fff;padding:8px 12px;font:12px monospace;white-space:pre-wrap}
`
if (typeof document !== 'undefined') {
  const s = document.createElement('style')
  s.textContent = css
  document.head.appendChild(s)
}

function el(tag, attrs, ...kids) {
  const e = document.createElement(tag)
  Object.assign(e, attrs || {})
  kids.forEach(k => e.append(k))
  return e
}

async function serverFetch(url, form) {
  const r = await fetch(apiUrl('fetch', { url, method: 'POST', h: ['Accept: application/json', 'Content-Type: application/x-www-form-urlencoded'] }), {
    method: 'POST', body: new URLSearchParams(form).toString(),
  })
  if (!r.ok) throw new Error('PawHub: no connection to GitHub')
  return r.json()
}

/* the device flow: a code to enter at github.com/login/device, polled until the user confirms */
async function deviceFlow(origin, show, cancelled) {
  const scope = 'repo user workflow'
  const d = await serverFetch(`${origin}/login/device/code`, { client_id: BOOT.oauthClientId, scope })
  if (!d.device_code) throw new Error(d.error_description || 'GitHub did not answer the device request')
  show(d.user_code, d.verification_uri)
  let interval = (d.interval || 5) * 1000
  const until = Date.now() + (d.expires_in || 900) * 1000
  while (Date.now() < until && !cancelled()) {
    await new Promise(r => setTimeout(r, interval))
    const t = await serverFetch(`${origin}/login/oauth/access_token`, {
      client_id: BOOT.oauthClientId, device_code: d.device_code, grant_type: 'urn:ietf:params:oauth:grant-type:device_code',
    })
    if (t.access_token) return t.access_token
    if (t.error === 'slow_down') interval += 5000
    else if (t.error && t.error !== 'authorization_pending') throw new Error(t.error_description || t.error)
  }
  return null
}

export function promptForToken(origin) {
  return new Promise(resolve => {
    let cancelled = false
    const close = v => { cancelled = true; try { ov.close() } catch {} ov.remove(); resolve(v) }
    const input = el('input', { type: 'password', placeholder: 'ghp_… or github_pat_…', autocomplete: 'off' })
    const status = el('p')
    const newToken = `${origin}/settings/tokens/new?scopes=repo,user,workflow&description=PawHub%20on%20QRX%20OS%20One`
    const link = el('a', { href: '#', textContent: 'Create a token on GitHub' })
    link.addEventListener('click', e => { e.preventDefault(); fetch(apiUrl('open', { url: newToken })).catch(() => window.open(newToken, '_blank')) })
    const ok = el('button', { textContent: 'Sign in', className: 'button-component' })
    const cancel = el('button', { textContent: 'Cancel', className: 'button-component' })
    ok.addEventListener('click', () => { const v = input.value.trim(); if (v) close(v) })
    input.addEventListener('keydown', e => { if (e.key === 'Enter') ok.click(); if (e.key === 'Escape') close(null) })
    cancel.addEventListener('click', () => close(null))
    const kids = [
      el('h2', { textContent: 'Sign in to GitHub' }),
      el('p', { textContent: 'PawHub signs in with a personal access token (scopes: repo, user, workflow). It is kept in SYS:Home/PawHub and used for the GitHub API and for git over https.' }),
      link, input,
    ]
    if (BOOT.oauthClientId) {
      const dev = el('button', { textContent: 'Sign in with a code instead', className: 'button-component' })
      dev.addEventListener('click', async () => {
        dev.disabled = true
        try {
          const t = await deviceFlow(origin, (code, uri) => {
            status.replaceChildren(el('span', { textContent: `Open ${uri} and enter this code:` }), el('div', { className: 'pawhub-code', textContent: code }))
            fetch(apiUrl('open', { url: uri })).catch(() => {})
          }, () => cancelled)
          if (t) close(t)
        } catch (e) { status.textContent = String(e.message || e); dev.disabled = false }
      })
      kids.push(dev)
    }
    kids.push(status, el('div', { className: 'row' }, cancel, ok))
    // a modal <dialog>: GitHub Desktop's own dialogs are in the top layer (showModal), ours goes above them
    const ov = el('dialog', { className: 'pawhub-overlay' }, el('div', { className: 'pawhub-dialog' }, ...kids))
    ov.addEventListener('cancel', e => { e.preventDefault(); close(null) })
    document.body.appendChild(ov)
    ov.showModal()
    input.focus()
  })
}
