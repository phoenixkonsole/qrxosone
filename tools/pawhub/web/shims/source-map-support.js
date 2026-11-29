/* source-map-support: no source maps in PawHub's build. install() leaves V8 a plain stack formatter
 * (GitHub Desktop keeps it as its "source-mapped" formatter); Gecko never calls it. */
export function install() {
  Error.prepareStackTrace = (err, frames) => `${err.name}: ${err.message}\n${frames.map(f => `    at ${f}`).join('\n')}`
}
export default { install }
