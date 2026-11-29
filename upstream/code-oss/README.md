# Code - OSS 1.148.0 (upstream for the QRX OS One 64 port)

Unchanged sources of the Code - OSS port (`tools/code-oss`), verified by `SHA256SUMS`.
The QRX changes are kept apart in `tools/code-oss/patches/` and `tools/code-oss/` (own code).

| file | content |
|------|---------|
| `vscode-1.148.0.tar.xz` | `git archive --prefix=vscode-1.148.0/` of the tag `1.148.0` of https://github.com/microsoft/vscode, commit `661626d0e72f97806550790a98fb87116c9db825` (2026-11-24), the newest release when the port was made; MIT |
| `npm/oniguruma-to-es-4.3.6.tgz` | Oniguruma → JavaScript RegExp translator (Steven Levithan, MIT): syntax highlighting without WebAssembly (`tools/code-oss/onigjs`) |
| `npm/oniguruma-parser-0.12.2.tgz`, `npm/regex-6.1.0.tgz`, `npm/regex-recursion-6.0.2.tgz`, `npm/regex-utilities-2.3.0.tgz` | its dependencies (MIT), from the npm registry (`npm pack`) |

The npm packages that Code - OSS's own build needs (`pnpm install`) are not stored here: there are
about 3 GB of them, and `pnpm-lock.yaml` in the source pins each one with its integrity hash.
`tools/code-oss/fetch.sh` also checks the Node.js archive for the build host against
`tools/code-oss/node.sha256`.
