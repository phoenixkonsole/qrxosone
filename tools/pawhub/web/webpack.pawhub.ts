/*
 * PawHub: GitHub Desktop's renderer as a web page (ThunderCat on QRX OS One) instead of an Electron
 * window. Copied next to app/webpack.common.ts by tools/pawhub/build-web.sh.
 *
 * - target web (not electron-renderer): no Node.js, no require() at run time
 * - Node's modules and the native packages resolve to tools/pawhub/web/shims (git and files go to
 *   pawhub-server over HTTP, see shims/dugite.js and shims/fs-promises.js)
 * - __LINUX__ (the UI's Linux variant) plus __PAWHUB__ (in-window menu bar, token sign-in)
 * - minified, no source maps, CSS in one file: less for ThunderCat to parse on the 68100EC64
 */
import * as path from 'path'
import webpack from 'webpack'
import merge from 'webpack-merge'
import MiniCssExtractPlugin from 'mini-css-extract-plugin'
import * as common from './webpack.common'

const SHIMS = process.env.PAWHUB_SHIMS as string
const OUT = process.env.PAWHUB_WEB_OUT as string
const APP_ROOT = '/PAWHUB_APP'

const defines = {
  ...common.replacements,
  __DARWIN__: false,
  __WIN32__: false,
  __LINUX__: true,
  __PAWHUB__: true,
  __DEV__: false,
  __DEV_SECRETS__: false,
  // no GitHub Desktop OAuth app: PawHub signs in with a token or its own app's device flow
  __OAUTH_CLIENT_ID__: JSON.stringify(process.env.PAWHUB_OAUTH_CLIENT_ID || 'pawhub'),
  __OAUTH_SECRET__: JSON.stringify(''),
  __RELEASE_CHANNEL__: JSON.stringify('production'),
  __UPDATES_URL__: JSON.stringify(''),
  __ERROR_REPORTING_ENDPOINT__: 'undefined',
  __NON_FATAL_ERROR_REPORTING_ENDPOINT__: 'undefined',
  'process.platform': JSON.stringify('linux'),
  'process.env.NODE_ENV': JSON.stringify('production'),
  __dirname: JSON.stringify(APP_ROOT),
  __filename: JSON.stringify(APP_ROOT + '/renderer.js'),
}

const alias: Record<string, string> = {
  '@desktop': path.resolve(__dirname, 'src'),
  electron$: `${SHIMS}/electron.js`,
  dugite$: `${SHIMS}/dugite.js`,
  keytar$: `${SHIMS}/keytar.js`,
  'fs-admin$': `${SHIMS}/stubs.js`,
  'registry-js$': `${SHIMS}/stubs.js`,
  'desktop-trampoline$': `${SHIMS}/stubs.js`,
  'desktop-notifications': `${SHIMS}/stubs.js`,
  'windows-argv-parser$': `${SHIMS}/stubs.js`,
  'app-path$': `${SHIMS}/stubs.js`,
  'process-proxy$': `${SHIMS}/stubs.js`,
  '@github/copilot-sdk$': `${SHIMS}/stubs.js`,
  'source-map-support$': `${SHIMS}/source-map-support.js`,
  which$: `${SHIMS}/which.js`,
  byline$: `${SHIMS}/byline.js`,
  split2$: `${SHIMS}/split2.js`,
  fs$: `${SHIMS}/fs.js`,
  'node:fs$': `${SHIMS}/fs.js`,
  'fs/promises$': `${SHIMS}/fs-promises.js`,
  'node:fs/promises$': `${SHIMS}/fs-promises.js`,
  path$: `${SHIMS}/path.js`,
  'node:path$': `${SHIMS}/path.js`,
  os$: `${SHIMS}/os.js`,
  url$: `${SHIMS}/url.js`,
  util$: `${SHIMS}/util.js`,
  crypto$: `${SHIMS}/crypto.js`,
  'node:crypto$': `${SHIMS}/crypto.js`,
  net$: `${SHIMS}/net.js`,
  child_process$: `${SHIMS}/child_process.js`,
  async_hooks$: `${SHIMS}/async_hooks.js`,
  'node:async_hooks$': `${SHIMS}/async_hooks.js`,
  assert$: `${SHIMS}/assert.js`,
  querystring$: `${SHIMS}/querystring.js`,
  buffer$: `${SHIMS}/buffer.js`,
  'stream/promises$': `${SHIMS}/stream-promises.js`,
}

const fallback: Record<string, false> = {
  stream: false, string_decoder: false, module: false, http: false, https: false, tls: false, zlib: false,
  readline: false, worker_threads: false, vm: false, v8: false, tty: false, dns: false, constants: false,
  timers: false, perf_hooks: false, inspector: false, cluster: false, dgram: false, http2: false,
}

const provide = new webpack.ProvidePlugin({
  process: [`${SHIMS}/process.js`, 'default'],
  Buffer: [`${SHIMS}/buffer.js`, 'Buffer'],
  setImmediate: [`${SHIMS}/immediate.js`, 'setImmediate'],
  clearImmediate: [`${SHIMS}/immediate.js`, 'clearImmediate'],
  global: [`${SHIMS}/global.js`, 'default'],
})

// node: imports of third-party packages (node:events, node:util ...) to the shims or webpack's
const nodeScheme = new webpack.NormalModuleReplacementPlugin(/^node:/, (r: any) => {
  const n = r.request.slice(5)
  r.request = alias[`${n}$`] || n
})

const tsRule = {
  test: /\.tsx?$/,
  include: path.resolve(__dirname, 'src'),
  use: [{ loader: 'ts-loader', options: { compilerOptions: { sourceMap: false } } }],
  exclude: /node_modules/,
}

export const renderer: webpack.Configuration = {
  mode: 'production',
  devtool: false,
  // storage.js runs first: PawHub's IndexedDB and localStorage, then it loads renderer.js
  entry: { storage: `${SHIMS}/storage.js`, renderer: path.resolve(__dirname, 'src/ui/index') },
  target: ['web', 'es2022'],
  output: { filename: '[name].js', chunkFilename: 'chunks/[name].js', path: OUT, publicPath: 'auto' },
  optimization: { emitOnErrors: false, minimize: true, splitChunks: false },
  performance: { hints: false },
  module: {
    rules: [
      tsRule,
      { test: /\.(scss|css)$/, use: [MiniCssExtractPlugin.loader, 'css-loader', 'sass-loader'] },
      { test: /\.(jpe?g|png|gif|ico)$/, type: 'asset/resource' },
      { test: /\.cmd$/, type: 'asset/resource' },
    ],
  },
  // the shims live outside the source tree: modules they import come from Desktop's node_modules
  resolve: { extensions: ['.js', '.ts', '.tsx'], alias, fallback, modules: [path.resolve(__dirname, 'node_modules'), path.resolve(__dirname, '..', 'node_modules'), 'node_modules'] },
  plugins: [
    new MiniCssExtractPlugin({ filename: 'renderer.css' }),
    new webpack.DefinePlugin({ ...defines, __PROCESS_KIND__: JSON.stringify('ui') }),
    provide,
    nodeScheme,
  ],
}

export const highlighter = merge({}, common.highlighter, {
  mode: 'production',
  devtool: false,
  output: { path: OUT },
  plugins: [new webpack.DefinePlugin({ 'process.platform': JSON.stringify('linux'), __PAWHUB__: true, __LINUX__: true, __DARWIN__: false, __WIN32__: false })],
})
// webpack.common's highlighter defines the platform of the build host: PawHub's are set above
;(highlighter.plugins as any[]).splice(0, 1)
;(highlighter.plugins as any[]).unshift(new webpack.DefinePlugin({ ...defines, __PROCESS_KIND__: JSON.stringify('highlighter') }))
;(highlighter.plugins as any[]).splice(1, 1)

// eslint-disable-next-line no-restricted-syntax
export default [renderer, highlighter]
