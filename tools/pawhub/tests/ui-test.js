/*
 * PawHub UI test on the build host: pawhub-server.host serves the built UI, Chromium (with
 * WebAssembly switched off, as in ThunderCat) loads it, the test walks through the main window
 * with a repository: changes, diff, commit, history, branches. Screenshots go to OUTDIR.
 *   node ui-test.js SERVER WEBDIR REPO OUTDIR
 */
const { chromium } = require('playwright')
const { spawn } = require('child_process')
const [server, web, repo, out] = process.argv.slice(2)
const port = 8399 + Math.floor(Math.random() * 100)
const token = 'uitest'
const fs = require('fs')
fs.mkdirSync(out, { recursive: true })

async function main() {
  const home = fs.mkdtempSync('/tmp/pawhub-home-')
  fs.writeFileSync(`${home}/.gitconfig`, '[user]\n\tname = Paw Tester\n\temail = paw@example.com\n')
  const srv = spawn(server, ['--web', web, '--home', home, '--port', String(port), '--token', token, '-v', repo],
                    { stdio: ['ignore', 'pipe', 'pipe'], env: { ...process.env, HOME: home } })
  const log = []
  srv.stdout.on('data', d => log.push(String(d)))
  srv.stderr.on('data', d => log.push(String(d)))
  await new Promise(r => setTimeout(r, 500))
  const browser = await chromium.launch({ args: ['--js-flags=--noexpose_wasm'] })
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } })
  const errors = []
  page.on('console', m => { if (m.type() === 'error' || m.type() === 'warning') errors.push(`[${m.type()}] ${m.text()}`) })
  page.on('pageerror', e => errors.push(`[pageerror] ${e.stack || e.message}`))
  // PawHub keeps localStorage in <home>/Storage (web/shims/storage.js): the welcome flow is done
  fs.mkdirSync(`${home}/Storage`)
  fs.writeFileSync(`${home}/Storage/localstorage.json`, JSON.stringify({
    'has-shown-welcome-flow': '1', 'stats-opt-out': '1', 'has-seen-usage-stats-note': '1' }))
  const t0 = Date.now()
  await page.goto(`http://127.0.0.1:${port}/?tkn=${token}`)
  await page.waitForTimeout(6000)
  console.log(`page up after ${Date.now() - t0} ms`)
  await page.screenshot({ path: `${out}/1-start.png` })
  const step = async (name, fn) => {
    try { await fn(); await page.waitForTimeout(1500); await page.screenshot({ path: `${out}/${name}.png` }); console.log(`ok   ${name}`) }
    catch (e) { console.log(`FAIL ${name}: ${e.message.split('\n')[0]}`); await page.screenshot({ path: `${out}/${name}-fail.png` }) }
  }
  await step('1b-add-repository', async () => { await page.locator('button:has-text("Add repository")').click({ timeout: 10000 }) })
  await step('2-changes', async () => { await page.waitForSelector('text=main.c', { timeout: 20000 }) })
  await step('3-diff', async () => { await page.locator('text=main.c').first().click(); await page.waitForSelector('text=hello_world', { timeout: 15000 }) })
  await step('4-commit', async () => {
    await page.locator('input[placeholder="Summary (required)"]').fill('Commit from PawHub UI test')
    await page.locator('button.commit-button').click()
    await page.waitForSelector('text=No local changes', { timeout: 20000 })
  })
  await step('5-history', async () => { await page.locator('text=History').first().click(); await page.waitForSelector('text=Commit from PawHub UI test', { timeout: 15000 }) })
  await step('6-branches', async () => { await page.locator('text=Current branch').first().click(); await page.waitForSelector('text=New branch', { timeout: 10000 }) })
  await page.keyboard.press('Escape')
  await step('7-menu', async () => { await page.locator('#app-menu-bar button').nth(3).click(); await page.waitForSelector('text=Push', { timeout: 10000 }) })
  await page.keyboard.press('Escape')
  await step('8-new-branch', async () => {
    await page.keyboard.press('Control+Shift+N')
    await page.waitForSelector('text=Create a branch', { timeout: 10000 })
    await page.keyboard.type('feature-paw')
    await page.locator('button:has-text("Create branch")').click()
    await page.waitForSelector('text=feature-paw', { timeout: 15000 })
  })
  await step('9-sign-in', async () => {
    await page.keyboard.press('Control+,')
    await page.waitForSelector('text=Accounts', { timeout: 10000 })
    await page.locator('button:has-text("Sign in")').first().click({ timeout: 10000 })
    await page.locator('button:has-text("Continue with browser"), button:has-text("Sign in using your browser")').first().click({ timeout: 10000 }).catch(() => {})
    await page.waitForSelector('.pawhub-dialog', { timeout: 15000 })
    await page.locator('.pawhub-dialog input').fill('ghp_test_token')
    await page.screenshot({ path: `${out}/9b-token.png` })
  })
  // PawHub's storage: the repository list (IndexedDB) and the settings (localStorage) are in files of
  // the home and come back after a reload
  await step('10-storage-reload', async () => {
    await page.keyboard.press('Escape'); await page.keyboard.press('Escape')
    await page.evaluate(() => window.PAWHUB_STORAGE.save())
    const idb = JSON.parse(fs.readFileSync(`${home}/Storage/indexeddb.json`, 'utf8'))
    const repos = idb.databases.find(d => d.name === 'Database')
    const n = repos && repos.stores.find(s => s.name === 'repositories')
    if (!n || !n.values.length) throw new Error('no repository in indexeddb.json')
    await page.reload()
    await page.waitForSelector('text=Commit from PawHub UI test', { timeout: 30000 })
    if (await page.locator('text=Welcome to PawHub').count()) throw new Error('welcome flow again')
  })
  await browser.close()
  srv.kill()
  fs.writeFileSync(`${out}/server.log`, log.join(''))
  fs.writeFileSync(`${out}/console.log`, errors.join('\n'))
  console.log(`console errors/warnings: ${errors.length}`)
  errors.slice(0, 15).forEach(e => console.log('  ' + e.slice(0, 300)))
}
main().catch(e => { console.error(e); process.exit(1) })
