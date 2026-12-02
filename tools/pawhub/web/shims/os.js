import BOOT from './boot'
export const EOL = '\n'
export const homedir = () => BOOT.home
export const tmpdir = () => (BOOT.platform === 'aros' ? '/T' : '/tmp')
export const release = () => 'QRX OS One 64'
export const type = () => 'Linux'
export const platform = () => 'linux'
export const arch = () => 'x64'
export const hostname = () => 'qrx'
export const cpus = () => Array.from({ length: BOOT.cpus || 1 }, () => ({ model: '68100EC64', speed: 0 }))
export const totalmem = () => 2 << 30
export const freemem = () => 1 << 30
export const userInfo = () => ({ username: 'user', homedir: BOOT.home, shell: null, uid: 0, gid: 0 })
export const endianness = () => 'BE'
export const networkInterfaces = () => ({})
export const constants = { signals: {}, errno: {} }
export default { EOL, homedir, tmpdir, release, type, platform, arch, hostname, cpus, totalmem, freemem, userInfo, endianness, networkInterfaces, constants }
