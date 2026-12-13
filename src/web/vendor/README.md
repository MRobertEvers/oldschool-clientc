# src/web/vendor: browser libraries, vendored as built files

The web shell has no package.json and no bundler step: every page loads plain
files from build-web/. The map editor's Script panel (../script_panel.mjs)
needs two libraries, so they are checked in here already built, and the web
build copies them (src/makefile `web-script-panel`). Nothing is fetched at
build or run time.

| File | What | Version |
|---|---|---|
| codemirror.bundle.mjs | CodeMirror 6, one minified ES module: everything `codemirror.entry.mjs` re-exports | @codemirror/state 6.7.6, view 6.44.3, commands 6.11.2, search 6.7.3, language 6.13.1 (and their dependencies @lezer/common, @lezer/highlight, style-mod, w3c-keyname, crelt, @marijn/find-cluster-break at the versions npm resolved for these) |
| web-tree-sitter.js, web-tree-sitter.wasm | tree-sitter's web runtime, as published (the `//# sourceMappingURL` line removed: the map is not vendored) | web-tree-sitter 0.26.13 |

All MIT licensed; each library's licence text is at the end of the bundle
(`--legal-comments=eof`) or in its package (web-tree-sitter: MIT, Max
Brunsfeld).

The grammars are NOT here: build-web/script/tree-sitter-runescript.wasm and
tree-sitter-runeconfig.wasm are built from tools/tree-sitter-runescript and
tools/tree-sitter-runeconfig by `make -C src script-grammars` (tree-sitter-cli
0.26.12 through npx, tools/runescript-lsp `grammars-wasm`). A grammar built
by a newer CLI than this runtime reads (ABI 15 here) does not load: change
both together.

## Rebuilding

In a scratch directory (never in the repository):

```sh
npm install --save-exact @codemirror/state@6.7.6 @codemirror/view@6.44.3 \
  @codemirror/commands@6.11.2 @codemirror/search@6.7.3 @codemirror/language@6.13.1 \
  web-tree-sitter@0.26.13 esbuild@0.28.2
cp <repo>/src/web/vendor/codemirror.entry.mjs entry.mjs
npx esbuild entry.mjs --bundle --format=esm --minify --legal-comments=eof --outfile=codemirror.bundle.mjs
cp codemirror.bundle.mjs <repo>/src/web/vendor/
sed '/^\/\/# sourceMappingURL=/d' node_modules/web-tree-sitter/web-tree-sitter.js > <repo>/src/web/vendor/web-tree-sitter.js
cp node_modules/web-tree-sitter/web-tree-sitter.wasm <repo>/src/web/vendor/
```

Then update the versions above. A new export the panel needs goes in
codemirror.entry.mjs first.
