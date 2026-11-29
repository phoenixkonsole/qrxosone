/* byline: lines of a stream (git's progress on stderr, split at \r and \n) */
import { EventEmitter } from 'events'
export default function byline(src) {
  const out = new EventEmitter()
  let rest = ''
  src.on('data', d => {
    const s = rest + (typeof d === 'string' ? d : d.toString('utf8'))
    const parts = s.split(/\r\n|\r|\n/)
    rest = parts.pop()
    for (const p of parts) if (p.length) out.emit('data', p)
  })
  src.on('end', () => { if (rest) out.emit('data', rest); rest = ''; out.emit('end') })
  src.on('close', () => out.emit('close'))
  out.pipe = dest => { out.on('data', d => dest.write(d)); return dest }
  return out
}
export function createStream(src) { return byline(src) }
export function LineStream() { return new EventEmitter() }
