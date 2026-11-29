/* Native modules of GitHub Desktop that have no place on QRX OS One (keychain, Windows registry,
 * notifications, Copilot's FFI, ...): what the code reads from them, without the native part. */
export const HKEY = { HKEY_CLASSES_ROOT: 'HKCR', HKEY_CURRENT_CONFIG: 'HKCC', HKEY_DYN_DATA: 'HKDD', HKEY_CURRENT_USER_LOCAL_SETTINGS: 'HKCULS', HKEY_CURRENT_USER: 'HKCU', HKEY_LOCAL_MACHINE: 'HKLM', HKEY_PERFORMANCE_DATA: 'HKPD', HKEY_PERFORMANCE_TEXT: 'HKPT', HKEY_PERFORMANCE_NLSTEXT: 'HKPN', HKEY_USERS: 'HKU' }
export const RegistryValueType = { REG_BINARY: 'REG_BINARY', REG_DWORD: 'REG_DWORD', REG_DWORD_LITTLE_ENDIAN: 'REG_DWORD_LITTLE_ENDIAN', REG_DWORD_BIG_ENDIAN: 'REG_DWORD_BIG_ENDIAN', REG_EXPAND_SZ: 'REG_EXPAND_SZ', REG_LINK: 'REG_LINK', REG_MULTI_SZ: 'REG_MULTI_SZ', REG_NONE: 'REG_NONE', REG_QWORD: 'REG_QWORD', REG_QWORD_LITTLE_ENDIAN: 'REG_QWORD_LITTLE_ENDIAN', REG_SZ: 'REG_SZ' }
export const enumerateValues = () => []
export const enumerateValuesSafe = () => []
export const enumerateKeys = () => []
export const enumerateKeysSafe = () => []
export const createKey = () => false
export const setValue = () => false
export function getDesktopAskpassTrampolineFilename() { return 'desktop-askpass-trampoline' }
export function getDesktopCredentialHelperTrampolineFilename() { return 'desktop-credential-helper-trampoline' }
export function getDesktopTrampolineFilename() { return 'desktop-trampoline' }
export function getSSHWrapperFilename() { return 'ssh-wrapper' }
export const supportsNotifications = () => false
export const supportsNotificationsPermissionRequest = () => false
export const getNotificationSettingsUrl = () => null
export const getNotificationsPermission = () => 'denied'
export const requestNotificationsPermission = async () => false
export const initializeNotifications = () => {}
export const terminateNotifications = () => {}
export const showNotification = () => null
export const closeNotification = () => {}
export const DesktopNotificationPermission = {}
export function parseCommandLineArgv() { throw new Error('not on QRX OS One') }
export function unlink(p, cb) { cb(new Error('not on QRX OS One')) }
export const makeTree = unlink, symlink = unlink, recursiveCopy = unlink
export function install() {}
export function createProxyProcessServer() { throw new Error('PawHub does not run git hooks') }
export class CopilotClient { constructor() { throw new Error('Copilot is not available in PawHub') } }
export class CopilotSession {}
export const RuntimeConnection = {}
export const defineTool = () => ({})
export const approveAll = () => true
const reject = () => Promise.reject(Object.assign(new Error('not on QRX OS One'), { code: 'ENOENT' }))
export default reject
