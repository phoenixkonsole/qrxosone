export default async function which(cmd, opts) { if (opts && opts.nothrow) return null; const e = new Error(`not found: ${cmd}`); e.code = 'ENOENT'; throw e }
export function sync(cmd, opts) { if (opts && opts.nothrow) return null; throw new Error(`not found: ${cmd}`) }
which.sync = sync
