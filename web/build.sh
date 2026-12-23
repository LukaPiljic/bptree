#!/usr/bin/env bash
# Builds the visualizer into web/dist/, a static site any static host can serve (GitHub Pages,
# python3 web/serve.py, ...):
#
#   1. the C++ tree to WebAssembly (cmake workflow preset "wasm", which also runs the wasm smoke
#      test and the web unit tests), into web/wasm/;
#   2. the React + TypeScript front end with Vite, which bundles web/wasm/ into web/dist/.
#
# Needs Emscripten on the PATH (source ~/emsdk/emsdk_env.sh; version pinned in
# docs/04-visualizer.md) and Node 22.18 or newer with npm.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# The wasm preset finds the toolchain through $EMSDK, not through emcc on PATH.
if [[ -z "${EMSDK:-}" ]]; then
  echo "EMSDK is not set: run 'source ~/emsdk/emsdk_env.sh' first" >&2
  exit 1
fi

cd "$root"
cmake --workflow --preset wasm

cd "$root/web"
if [[ ! -d node_modules ]] || [[ package-lock.json -nt node_modules/.package-lock.json ]]; then
  npm ci
fi
npm run build

echo
echo "web/dist is ready ($(du -sh dist | cut -f1)). Try it:"
echo "  web/serve.py            # then open http://localhost:8000"
