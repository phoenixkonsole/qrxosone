/* Node's buffer for the page: the npm "buffer" package plus the constants Desktop reads */
import * as npmBuffer from 'buffer/index.js'
const { Buffer: B, SlowBuffer, INSPECT_MAX_BYTES, kMaxLength } = npmBuffer
export const Buffer = B
export { SlowBuffer, INSPECT_MAX_BYTES, kMaxLength }
export const kStringMaxLength = 536870888
export const constants = { MAX_LENGTH: kMaxLength, MAX_STRING_LENGTH: kStringMaxLength }
export default { Buffer: B, SlowBuffer, INSPECT_MAX_BYTES, kMaxLength, kStringMaxLength, constants }
