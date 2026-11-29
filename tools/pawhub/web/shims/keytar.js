/* keytar: the credential store of pawhub-server (server/cred.c); git over https uses the same tokens */
import { callJSON, apiUrl } from './boot'
export async function getPassword(service, account) { return callJSON('cred/get', { service, account }) }
export async function setPassword(service, account, password) {
  const r = await fetch(apiUrl('cred/set', { service, account }), { method: 'POST', body: password })
  if (!r.ok) throw new Error('PawHub: could not store the credential')
}
export async function deletePassword(service, account) { return callJSON('cred/delete', { service, account }) }
export async function findPassword() { return null }
export async function findCredentials() { return [] }
export default { getPassword, setPassword, deletePassword, findPassword, findCredentials }
