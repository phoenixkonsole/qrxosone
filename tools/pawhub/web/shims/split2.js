import { EventEmitter } from 'events'
export default function split2() { const e = new EventEmitter(); e.write = () => true; e.end = () => {}; return e }
