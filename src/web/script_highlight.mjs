/*
 * script_highlight.mjs -- tree-sitter colour for the Script panel.
 *
 * The grammars in tools/tree-sitter-runescript and tools/tree-sitter-runeconfig
 * are compiled to wasm by the web build (src/makefile, script-grammars) and
 * loaded here through web-tree-sitter (vendor/). Their highlights.scm queries
 * are the same files nvim and zed read; each capture becomes a CSS class
 * (`@keyword.function` -> `ts-keyword-function`), and the theme below colours
 * them. Colour never waits for the editor server: the parse runs in the page.
 *
 * Incremental: every CodeMirror change is told to the old tree (tree.edit)
 * before the reparse, so a keystroke reparses what it touched. Indices are
 * UTF-16 code units, which is what web-tree-sitter uses for a JS string.
 */

import { Parser, Language, Query } from './vendor/web-tree-sitter.js';
import { ViewPlugin, Decoration, EditorView, StateEffect } from './vendor/codemirror.bundle.mjs';

let ready = null;
const languages = {};

function init() {
  if (!ready) {
    ready = Parser.init({ locateFile: (name) => new URL(`./vendor/${name}`, import.meta.url).href });
  }
  return ready;
}

/** 'runescript' or 'runeconfig' -> { language, query }; cached. */
export function loadLanguage(name) {
  if (!languages[name]) {
    languages[name] = (async () => {
      await init();
      const base = new URL(`./script/`, import.meta.url);
      const [language, source] = await Promise.all([
        Language.load(new URL(`tree-sitter-${name}.wasm`, base).href),
        fetch(new URL(`${name}.highlights.scm`, base)).then((r) => {
          if (!r.ok) { throw new Error(`${name}.highlights.scm: ${r.status}`); }
          return r.text();
        })
      ]);
      return { language, query: new Query(language, source) };
    })();
  }
  return languages[name];
}

/** Which grammar a content path is written in, or null for none. */
export function grammarFor(path) {
  if (/\.rs2$/.test(path)) { return 'runescript'; }
  if (/\.(npc|loc|obj|spawn|seq|spot|inv|enum|param|varp|varn|struct|dbrow|dbtable|hunt|mesanim|idk|flo|cfg)$/.test(path)) {
    return 'runeconfig';
  }
  return null;
}

export function captureClass(name) {
  return `ts-${name.replace(/\./g, '-')}`;
}

/** Turn a byte-free CodeMirror change into tree-sitter's edit record. */
function pointAt(doc, pos) {
  const line = doc.lineAt(pos);
  return { row: line.number - 1, column: pos - line.from };
}

const refresh = StateEffect.define();

/** A CodeMirror extension highlighting with grammar `name`. */
export function treeSitterHighlight(name) {
  return ViewPlugin.fromClass(class {
    constructor(view) {
      this.view = view;
      this.decorations = Decoration.none;
      this.tree = null;
      this.lang = null;
      this.parser = null;
      loadLanguage(name).then((lang) => {
        this.lang = lang;
        this.parser = new Parser();
        this.parser.setLanguage(lang.language);
        this.tree = this.parser.parse(view.state.doc.toString());
        this.decorations = this.build(view);
        view.dispatch({ effects: refresh.of(null) });
      }).catch((err) => {
        console.error(`[script] ${name} highlighting did not load`, err);
      });
    }

    update(update) {
      if (!this.parser) { return; }
      if (update.docChanged) {
        const before = update.startState.doc;
        const after = update.state.doc;
        /* Each change in its own coordinates: iterChanges reports old-doc
         * (fromA, toA) and new-doc (fromB, toB) positions together. */
        update.changes.iterChanges((fromA, toA, fromB, toB) => {
          this.tree.edit({
            startIndex: fromA,
            oldEndIndex: toA,
            newEndIndex: toB,
            startPosition: pointAt(before, fromA),
            oldEndPosition: pointAt(before, toA),
            newEndPosition: pointAt(after, toB)
          });
        });
        const old = this.tree;
        this.tree = this.parser.parse(after.toString(), old);
        old.delete();
      }
      if (update.docChanged || update.viewportChanged || update.transactions.some((t) => t.effects.some((e) => e.is(refresh)))) {
        this.decorations = this.build(update.view);
      }
    }

    build(view) {
      const marks = [];
      const doc = view.state.doc;
      for (const { from, to } of view.visibleRanges) {
        const caps = this.lang.query.captures(this.tree.rootNode, {
          startPosition: pointAt(doc, from),
          endPosition: pointAt(doc, to)
        });
        for (const cap of caps) {
          const start = Math.max(cap.node.startIndex, from);
          const end = Math.min(cap.node.endIndex, to);
          if (end > start && cap.name !== 'spell' && cap.name !== 'error') {
            marks.push(Decoration.mark({ class: captureClass(cap.name) }).range(start, end));
          }
        }
      }
      return Decoration.set(marks, true);
    }

    destroy() {
      if (this.tree) { this.tree.delete(); }
      if (this.parser) { this.parser.delete(); }
    }
  }, { decorations: (plugin) => plugin.decorations });
}

/**
 * The colours: the editor chrome's (brown body, black chrome, orange titles)
 * on a dark ground, and a light variant for a light system theme. One rule per
 * capture family; a dotted capture also gets its parent's colour unless it
 * has its own.
 */
export const highlightTheme = EditorView.baseTheme({
  '&dark .ts-comment': { color: '#8a8a7a', fontStyle: 'italic' },
  '&dark .ts-string, &dark .ts-string-special': { color: '#C9E07A' },
  '&dark .ts-number, &dark .ts-boolean, &dark .ts-constant, &dark .ts-constant-builtin, &dark .ts-constant-macro': { color: '#F7B36A' },
  '&dark .ts-keyword, &dark .ts-keyword-conditional': { color: '#FF981F', fontWeight: 'bold' },
  '&dark .ts-keyword-function': { color: '#FF981F', fontWeight: 'bold' },
  '&dark .ts-function, &dark .ts-label': { color: '#FFFF66' },
  '&dark .ts-function-builtin': { color: '#7FD7E8' },
  '&dark .ts-type, &dark .ts-type-definition': { color: '#9FC5FF' },
  '&dark .ts-variable, &dark .ts-variable-parameter': { color: '#E6D7B8' },
  '&dark .ts-variable-builtin, &dark .ts-property': { color: '#D9A6FF' },
  '&dark .ts-operator': { color: '#FFFFFF' },
  '&dark .ts-punctuation-bracket, &dark .ts-punctuation-delimiter': { color: '#B9AE9A' },
  '&dark .ts-embedded': { color: '#F0F0F0' },

  '&light .ts-comment': { color: '#7A7466', fontStyle: 'italic' },
  '&light .ts-string, &light .ts-string-special': { color: '#3E7A12' },
  '&light .ts-number, &light .ts-boolean, &light .ts-constant, &light .ts-constant-builtin, &light .ts-constant-macro': { color: '#A84F00' },
  '&light .ts-keyword, &light .ts-keyword-conditional, &light .ts-keyword-function': { color: '#B35C00', fontWeight: 'bold' },
  '&light .ts-function, &light .ts-label': { color: '#6B4E00' },
  '&light .ts-function-builtin': { color: '#00708A' },
  '&light .ts-type, &light .ts-type-definition': { color: '#1F5FBF' },
  '&light .ts-variable, &light .ts-variable-parameter': { color: '#3B3226' },
  '&light .ts-variable-builtin, &light .ts-property': { color: '#7D2EB8' },
  '&light .ts-punctuation-bracket, &light .ts-punctuation-delimiter': { color: '#6E6658' }
});
