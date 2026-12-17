/*
 * RuneScript for VS Code — a language client with no dependencies.
 *
 * The usual way to write this is `vscode-languageclient`, which is an npm
 * install away and would drag a node_modules tree into the repo (or make
 * building the extension need the network). The protocol this server speaks is
 * about three hundred lines of client, so it is written out here instead: a
 * framed stdio transport, an initialize handshake, document synchronisation,
 * and one thin forwarder per provider.
 *
 * Highlighting comes from the server's semantic tokens, which are computed
 * from a tree-sitter parse and resolved against the workspace index — that is
 * what lets `bronze_bar` colour as an obj and `bronze_bra` not colour at all.
 * The TextMate grammars in syntaxes/ are the fallback that paints the file in
 * the instant before the server answers, and whenever it cannot.
 */

'use strict';

const cp = require('child_process');
const fs = require('fs');
const net = require('net');
const path = require('path');
const vscode = require('vscode');
const mapedClient = require('./maped_client');

const SELECTOR = [{ language: 'runescript' }, { language: 'runeconfig' }];

let client = null;
let output = null;
let diagnostics = null;
let disposables = [];
let watchedBinary = null;
let restartTimer = null;
let restarting = false;

/* ------------------------------------------------------------------ */
/* Transport                                                           */
/* ------------------------------------------------------------------ */

class Client {
  constructor(binary, args, cwd) {
    this.process = cp.spawn(binary, args, { cwd, stdio: ['pipe', 'pipe', 'pipe'] });
    this.nextId = 1;
    this.pending = new Map();
    this.handlers = new Map();
    this.buffer = Buffer.alloc(0);
    this.capabilities = {};
    this.trace = false;

    this.process.stdout.on('data', (chunk) => this._onData(chunk));
    this.process.stderr.on('data', (chunk) => output.append(chunk.toString()));
    this.process.on('exit', (code, signal) => {
      output.appendLine(`server exited (code ${code}, signal ${signal})`);
      for (const { reject } of this.pending.values()) {
        reject(new Error('language server exited'));
      }
      this.pending.clear();
    });
    this.process.on('error', (error) => {
      vscode.window.showErrorMessage(`RuneScript: cannot start the language server — ${error.message}`);
    });
  }

  _onData(chunk) {
    this.buffer = Buffer.concat([this.buffer, chunk]);
    for (;;) {
      const separator = this.buffer.indexOf('\r\n\r\n');
      if (separator < 0) return;

      const header = this.buffer.slice(0, separator).toString('ascii');
      const match = /Content-Length:\s*(\d+)/i.exec(header);
      if (!match) {
        // Unparseable header: drop it rather than stall on it forever.
        this.buffer = this.buffer.slice(separator + 4);
        continue;
      }

      const length = parseInt(match[1], 10);
      const start = separator + 4;
      if (this.buffer.length < start + length) return;

      const body = this.buffer.slice(start, start + length).toString('utf8');
      this.buffer = this.buffer.slice(start + length);

      let message;
      try {
        message = JSON.parse(body);
      } catch (error) {
        output.appendLine(`dropped an unparseable message: ${error.message}`);
        continue;
      }
      this._dispatch(message);
    }
  }

  _dispatch(message) {
    if (this.trace) output.appendLine(`<- ${JSON.stringify(message).slice(0, 800)}`);

    if (message.id !== undefined && message.method === undefined) {
      const entry = this.pending.get(message.id);
      if (!entry) return;
      this.pending.delete(message.id);
      if (message.error) entry.reject(new Error(message.error.message || 'request failed'));
      else entry.resolve(message.result);
      return;
    }

    if (message.method) {
      const handler = this.handlers.get(message.method);
      if (handler) handler(message.params);
      // A server-to-client request we do not implement still needs an answer.
      else if (message.id !== undefined) this._send({ jsonrpc: '2.0', id: message.id, result: null });
    }
  }

  _send(message) {
    if (!this.process.stdin.writable) return;
    const body = Buffer.from(JSON.stringify(message), 'utf8');
    if (this.trace) output.appendLine(`-> ${body.toString('utf8').slice(0, 800)}`);
    this.process.stdin.write(`Content-Length: ${body.length}\r\n\r\n`);
    this.process.stdin.write(body);
  }

  request(method, params) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this._send({ jsonrpc: '2.0', id, method, params });
    });
  }

  notify(method, params) {
    this._send({ jsonrpc: '2.0', method, params });
  }

  on(method, handler) {
    this.handlers.set(method, handler);
  }

  stop() {
    try {
      this.notify('exit', {});
      this.process.stdin.end();
    } catch (error) {
      /* the process is already gone */
    }
    setTimeout(() => {
      if (!this.process.killed) this.process.kill();
    }, 1000);
  }
}

/* ------------------------------------------------------------------ */
/* LSP <-> VS Code conversions                                          */
/* ------------------------------------------------------------------ */

const toRange = (range) =>
  new vscode.Range(
    range.start.line,
    range.start.character,
    range.end.line,
    range.end.character,
  );

const toPosition = (position) => ({ line: position.line, character: position.character });

const textDocumentId = (document) => ({ uri: document.uri.toString() });

const positionParams = (document, position) => ({
  textDocument: textDocumentId(document),
  position: toPosition(position),
});

function toLocation(entry) {
  return new vscode.Location(vscode.Uri.parse(entry.uri), toRange(entry.range));
}

/* ------------------------------------------------------------------ */
/* Finding the server                                                  */
/* ------------------------------------------------------------------ */

function serverCandidates(workspaceRoot) {
  const exe = process.platform === 'win32' ? '.exe' : '';
  const names = [
    ['tools', 'runescript-lsp', `runescript-lsp${exe}`],
    ['build-lsp', `runescript-lsp${exe}`],
    ['build-lsp', 'Release', `runescript-lsp${exe}`],
    ['build-lsp', 'Debug', `runescript-lsp${exe}`],
  ];
  const candidates = [];

  if (workspaceRoot) {
    for (const parts of names) candidates.push(path.join(workspaceRoot, ...parts));
  }
  // The extension is usually installed beside the tree it was built from.
  candidates.push(path.join(__dirname, '..', 'runescript-lsp', `runescript-lsp${exe}`));
  return candidates;
}

function resolveServerPath(workspaceRoot) {
  const configured = vscode.workspace.getConfiguration('runescript').get('serverPath', '');
  if (configured) {
    const resolved = path.isAbsolute(configured) || !workspaceRoot
      ? configured
      : path.join(workspaceRoot, configured);
    if (fs.existsSync(resolved)) return resolved;
    vscode.window.showWarningMessage(
      `RuneScript: runescript.serverPath points at ${resolved}, which does not exist.`,
    );
  }

  for (const candidate of serverCandidates(workspaceRoot)) {
    if (fs.existsSync(candidate)) return candidate;
  }
  // Nothing built in the tree: fall back to the name and let PATH decide.
  return `runescript-lsp${process.platform === 'win32' ? '.exe' : ''}`;
}

/* ------------------------------------------------------------------ */
/* Providers                                                           */
/* ------------------------------------------------------------------ */

function registerProviders(context, legend) {
  const register = (disposable) => {
    disposables.push(disposable);
    context.subscriptions.push(disposable);
  };

  register(
    vscode.languages.registerHoverProvider(SELECTOR, {
      async provideHover(document, position) {
        const result = await client.request('textDocument/hover', positionParams(document, position));
        if (!result || !result.contents) return null;
        const markdown = new vscode.MarkdownString(result.contents.value || '');
        markdown.isTrusted = false;
        return new vscode.Hover(markdown, result.range ? toRange(result.range) : undefined);
      },
    }),
  );

  register(
    vscode.languages.registerDefinitionProvider(SELECTOR, {
      async provideDefinition(document, position) {
        const result = await client.request(
          'textDocument/definition',
          positionParams(document, position),
        );
        if (!result) return null;
        return (Array.isArray(result) ? result : [result]).map(toLocation);
      },
    }),
  );

  register(
    vscode.languages.registerReferenceProvider(SELECTOR, {
      async provideReferences(document, position, context_) {
        const result = await client.request('textDocument/references', {
          ...positionParams(document, position),
          context: { includeDeclaration: context_.includeDeclaration },
        });
        if (!result) return null;
        return result.map(toLocation);
      },
    }),
  );

  register(
    vscode.languages.registerDocumentSymbolProvider(SELECTOR, {
      async provideDocumentSymbols(document) {
        const result = await client.request('textDocument/documentSymbol', {
          textDocument: textDocumentId(document),
        });
        if (!result) return null;
        return result.map((entry) => {
          const symbol = new vscode.DocumentSymbol(
            entry.name,
            entry.detail || '',
            (entry.kind || 12) - 1,
            toRange(entry.range),
            toRange(entry.selectionRange || entry.range),
          );
          return symbol;
        });
      },
    }),
  );

  register(
    vscode.languages.registerWorkspaceSymbolProvider({
      async provideWorkspaceSymbols(query) {
        const result = await client.request('workspace/symbol', { query });
        if (!result) return null;
        return result.map(
          (entry) =>
            new vscode.SymbolInformation(
              entry.name,
              (entry.kind || 12) - 1,
              entry.containerName || '',
              toLocation(entry.location),
            ),
        );
      },
    }),
  );

  register(
    vscode.languages.registerCompletionItemProvider(
      SELECTOR,
      {
        async provideCompletionItems(document, position) {
          const result = await client.request(
            'textDocument/completion',
            positionParams(document, position),
          );
          const items = (result && result.items) || [];
          return items.map((entry) => {
            const item = new vscode.CompletionItem(entry.label, (entry.kind || 1) - 1);
            if (entry.detail) item.detail = entry.detail;
            if (entry.documentation) {
              item.documentation = new vscode.MarkdownString(entry.documentation.value || '');
            }
            return item;
          });
        },
      },
      '~', '@', '^', '%', '$', ',', '(', '=',
    ),
  );

  register(
    vscode.languages.registerSignatureHelpProvider(
      SELECTOR,
      {
        async provideSignatureHelp(document, position) {
          const result = await client.request(
            'textDocument/signatureHelp',
            positionParams(document, position),
          );
          if (!result || !result.signatures || !result.signatures.length) return null;

          const help = new vscode.SignatureHelp();
          help.signatures = result.signatures.map((entry) => {
            const signature = new vscode.SignatureInformation(entry.label);
            if (entry.documentation) {
              signature.documentation = new vscode.MarkdownString(entry.documentation.value || '');
            }
            // The server does not split the label into parameters, so the
            // active-parameter highlight is left off rather than pointed at
            // the wrong span.
            signature.parameters = [];
            return signature;
          });
          help.activeSignature = result.activeSignature || 0;
          help.activeParameter = result.activeParameter || 0;
          return help;
        },
      },
      '(', ',',
    ),
  );

  register(
    vscode.languages.registerDocumentHighlightProvider(SELECTOR, {
      async provideDocumentHighlights(document, position) {
        const result = await client.request(
          'textDocument/documentHighlight',
          positionParams(document, position),
        );
        if (!result) return null;
        return result.map((entry) => new vscode.DocumentHighlight(toRange(entry.range)));
      },
    }),
  );

  register(
    vscode.languages.registerFoldingRangeProvider(SELECTOR, {
      async provideFoldingRanges(document) {
        const result = await client.request('textDocument/foldingRange', {
          textDocument: textDocumentId(document),
        });
        if (!result) return null;
        return result.map((entry) => new vscode.FoldingRange(entry.startLine, entry.endLine));
      },
    }),
  );

  if (legend) {
    register(
      vscode.languages.registerDocumentSemanticTokensProvider(
        SELECTOR,
        {
          async provideDocumentSemanticTokens(document) {
            const result = await client.request('textDocument/semanticTokens/full', {
              textDocument: textDocumentId(document),
            });
            if (!result || !result.data) return null;
            // The server emits the protocol's own encoding, which is the same
            // five-integer encoding this constructor takes.
            return new vscode.SemanticTokens(Uint32Array.from(result.data));
          },
        },
        legend,
      ),
    );
  }
}

/* ------------------------------------------------------------------ */
/* Document synchronisation                                            */
/* ------------------------------------------------------------------ */

function isOurs(document) {
  return document.languageId === 'runescript' || document.languageId === 'runeconfig';
}

function syncOpen(document) {
  if (!isOurs(document)) return;
  client.notify('textDocument/didOpen', {
    textDocument: {
      uri: document.uri.toString(),
      languageId: document.languageId,
      version: document.version,
      text: document.getText(),
    },
  });
}

function registerSync(context) {
  const register = (disposable) => {
    disposables.push(disposable);
    context.subscriptions.push(disposable);
  };

  for (const document of vscode.workspace.textDocuments) syncOpen(document);

  register(vscode.workspace.onDidOpenTextDocument(syncOpen));

  register(
    vscode.workspace.onDidChangeTextDocument((event) => {
      if (!isOurs(event.document)) return;
      // Full sync: the server advertises TextDocumentSyncKind.Full, so one
      // change carrying the whole text is what it expects.
      client.notify('textDocument/didChange', {
        textDocument: {
          uri: event.document.uri.toString(),
          version: event.document.version,
        },
        contentChanges: [{ text: event.document.getText() }],
      });
    }),
  );

  register(
    vscode.workspace.onDidSaveTextDocument((document) => {
      if (!isOurs(document)) return;
      client.notify('textDocument/didSave', {
        textDocument: textDocumentId(document),
        text: document.getText(),
      });
    }),
  );

  register(
    vscode.workspace.onDidCloseTextDocument((document) => {
      if (!isOurs(document)) return;
      client.notify('textDocument/didClose', { textDocument: textDocumentId(document) });
    }),
  );

  register(
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (!event.affectsConfiguration('runescript')) return;
      client.notify('workspace/didChangeConfiguration', {
        settings: { runescript: currentSettings() },
      });
    }),
  );

  // A world's compile set is read from its lists (script.packsources,
  // spawn.packsources, the pack revconfig, the group files and tables); an edit
  // to one changes which files the index covers. A created script is in no
  // revconfig until a list names it. The server re-indexes on either.
  const forward = (type) => (uri) =>
    client.notify('workspace/didChangeWatchedFiles', { changes: [{ uri: uri.toString(), type }] });
  for (const pattern of [
    '**/pack/*/{script.packsources,spawn.packsources,*.ini,*.pack}',
    '**/pack/*/tables/*',
    '**/*.{rs2,constant}',
  ]) {
    const watcher = vscode.workspace.createFileSystemWatcher(pattern);
    register(watcher);
    register(watcher.onDidCreate(forward(1)));
    if (!pattern.endsWith('{rs2,constant}')) register(watcher.onDidChange(forward(2)));
    register(watcher.onDidDelete(forward(3)));
  }
}

function currentSettings() {
  const configuration = vscode.workspace.getConfiguration('runescript');
  return {
    world: configuration.get('world', 'auto'),
    diagnostics: {
      unknownSymbols: configuration.get('diagnostics.unknownSymbols', true),
      unknownLocals: configuration.get('diagnostics.unknownLocals', true),
      unknownNames: configuration.get('diagnostics.unknownNames', false),
    },
  };
}

/* ------------------------------------------------------------------ */
/* The world the index covers                                          */
/* ------------------------------------------------------------------ */

/*
 * The server indexes one world: the files pack/<world>/script.packsources and its
 * pack revconfig name (tools/runescript-lsp/README.md, "Worlds"). The status
 * bar says which, and a click picks another. VS Code cannot hold a setting's
 * enum that depends on the workspace, so the choices are found here: every
 * pack/<x>/ with a script.packsources, plus "auto" (the tree's own revision's
 * world) and "all" (the whole tree, as before worlds).
 */
let worldStatus = null;
let worldInfo = null;

function showWorld(info) {
  worldInfo = info || null;
  if (!worldStatus) return;
  if (!worldInfo) {
    worldStatus.hide();
    return;
  }
  const name = worldInfo.mode === 'world' ? worldInfo.world : 'whole tree';
  worldStatus.text = `$(globe) ${name}`;
  worldStatus.tooltip =
    `RuneScript index: ${worldInfo.mode === 'world' ? `world ${worldInfo.world}` : 'every file, no world'}` +
    ` (asked for: ${worldInfo.requested}); ${worldInfo.files} files, ${worldInfo.names} names, ` +
    `${worldInfo.indexMs} ms. Click to pick another world.`;
  worldStatus.show();
}

async function discoverWorlds() {
  const found = new Set((worldInfo && worldInfo.worlds) || []);
  const lists = await vscode.workspace.findFiles('**/pack/*/script.packsources', '**/node_modules/**', 64);
  for (const uri of lists) found.add(path.basename(path.dirname(uri.fsPath)));
  return [...found].sort();
}

async function selectWorld() {
  const configuration = vscode.workspace.getConfiguration('runescript');
  const current = configuration.get('world', 'auto');
  const items = [
    { label: 'auto', description: 'the tree\'s own revision\'s world (meta.ini rev_name)' },
    ...(await discoverWorlds()).map((name) => ({ label: name, description: `pack/${name}/` })),
    { label: 'all', description: 'every file in the tree, no world' },
  ].map((item) => ({ ...item, picked: item.label === current }));
  const choice = await vscode.window.showQuickPick(items, {
    placeHolder: `RuneScript world (now ${current})`,
  });
  if (!choice || choice.label === current) return;
  const target = vscode.workspace.workspaceFolders
    ? vscode.ConfigurationTarget.Workspace
    : vscode.ConfigurationTarget.Global;
  await configuration.update('world', choice.label, target);
}

function ensureWorldStatus(context) {
  if (worldStatus) return;
  worldStatus = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 50);
  worldStatus.command = 'runescript.selectWorld';
  context.subscriptions.push(
    worldStatus,
    vscode.commands.registerCommand('runescript.selectWorld', selectWorld),
  );
}

/* ------------------------------------------------------------------ */
/* Picking up a rebuilt server                                         */
/* ------------------------------------------------------------------ */

/*
 * The server binary usually lives inside the workspace it is serving —
 * `tools/runescript-lsp/runescript-lsp` — so `make` replaces it while VS Code
 * is holding the old process open. Nothing about that is visible from the
 * editor: the answers just stay as they were, which reads as "the fix did not
 * work" rather than "you are talking to yesterday's build".
 *
 * So the binary is watched, and a new one restarts the client. Polling one
 * file every two seconds costs nothing, and unlike a workspace FileSystemWatcher
 * it still fires for a path the user has excluded from watching or gitignored,
 * which a build output usually is.
 */
function watchBinary(context, binary) {
  unwatchBinary();
  watchedBinary = binary;

  fs.watchFile(binary, { interval: 2000 }, (current, previous) => {
    if (current.mtimeMs === previous.mtimeMs && current.size === previous.size) return;
    if (restarting) return;

    // A link step writes the file in pieces; restarting mid-write launches a
    // truncated binary. Wait for the writes to stop before acting.
    if (restartTimer) clearTimeout(restartTimer);
    restartTimer = setTimeout(async () => {
      restartTimer = null;
      restarting = true;
      output.appendLine('server binary changed on disk — restarting');
      try {
        stop();
        await start(context);
      } finally {
        restarting = false;
      }
    }, 750);
  });

  context.subscriptions.push({ dispose: unwatchBinary });
}

function unwatchBinary() {
  if (restartTimer) {
    clearTimeout(restartTimer);
    restartTimer = null;
  }
  if (watchedBinary) {
    fs.unwatchFile(watchedBinary);
    watchedBinary = null;
  }
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

async function start(context) {
  const folders = vscode.workspace.workspaceFolders || [];
  const workspaceRoot = folders.length ? folders[0].uri.fsPath : undefined;
  const binary = resolveServerPath(workspaceRoot);

  // The exact path and its build time, so "am I running the build I just
  // made?" is answerable from the output channel rather than by guessing.
  let stamp = '';
  try {
    stamp = ` (built ${fs.statSync(binary).mtime.toISOString()})`;
  } catch (error) {
    stamp = ' (not on disk — will fall back to PATH)';
  }
  output.appendLine(`starting ${binary}${stamp}`);

  client = new Client(binary, [], workspaceRoot);
  client.trace =
    vscode.workspace.getConfiguration('runescript').get('trace.server', 'off') !== 'off';

  client.on('textDocument/publishDiagnostics', (params) => {
    const uri = vscode.Uri.parse(params.uri);
    diagnostics.set(
      uri,
      (params.diagnostics || []).map((entry) => {
        const diagnostic = new vscode.Diagnostic(
          toRange(entry.range),
          entry.message,
          (entry.severity || 1) - 1,
        );
        diagnostic.source = entry.source || 'runescript';
        if (entry.code) diagnostic.code = entry.code;
        // "world torirs compiles <copy> instead" links the copy.
        if (entry.relatedInformation) {
          diagnostic.relatedInformation = entry.relatedInformation.map(
            (related) =>
              new vscode.DiagnosticRelatedInformation(toLocation(related.location), related.message),
          );
        }
        return diagnostic;
      }),
    );
  });
  ensureWorldStatus(context);
  client.on('runescript/world', showWorld);

  client.on('window/logMessage', (params) => output.appendLine(params.message));
  client.on('window/showMessage', (params) => {
    if (params.type === 1) vscode.window.showErrorMessage(params.message);
    else if (params.type === 2) vscode.window.showWarningMessage(params.message);
  });

  const contentRoots = vscode.workspace
    .getConfiguration('runescript')
    .get('contentRoots', [])
    .map((root) => (path.isAbsolute(root) || !workspaceRoot ? root : path.join(workspaceRoot, root)));

  let result;
  try {
    result = await client.request('initialize', {
      processId: process.pid,
      clientInfo: { name: 'vscode-runescript', version: '0.1.0' },
      rootUri: workspaceRoot ? vscode.Uri.file(workspaceRoot).toString() : null,
      workspaceFolders: folders.map((folder) => ({
        uri: folder.uri.toString(),
        name: folder.name,
      })),
      initializationOptions: { ...currentSettings(), contentRoots },
      capabilities: {
        textDocument: {
          synchronization: { didSave: true },
          semanticTokens: { formats: ['relative'] },
        },
      },
    });
  } catch (error) {
    vscode.window.showErrorMessage(
      `RuneScript: the language server did not start (${error.message}). ` +
        'Build it with `make -C tools/runescript-lsp`, or set runescript.serverPath.',
    );
    return;
  }

  client.capabilities = (result && result.capabilities) || {};
  showWorld((client.capabilities.experimental || {}).runescriptWorld);
  client.notify('initialized', {});

  let legend = null;
  const provider = client.capabilities.semanticTokensProvider;
  if (provider && provider.legend) {
    legend = new vscode.SemanticTokensLegend(
      provider.legend.tokenTypes,
      provider.legend.tokenModifiers,
    );
  }

  registerProviders(context, legend);
  registerSync(context);
  watchBinary(context, binary);
  output.appendLine('language server ready');
}

function stop() {
  unwatchBinary();
  for (const disposable of disposables) disposable.dispose();
  disposables = [];
  if (diagnostics) diagnostics.clear();
  if (client) {
    client.stop();
    client = null;
  }
}

function activate(context) {
  output = vscode.window.createOutputChannel('RuneScript');
  diagnostics = vscode.languages.createDiagnosticCollection('runescript');
  context.subscriptions.push(output, diagnostics);

  context.subscriptions.push(
    vscode.commands.registerCommand('runescript.restartServer', async () => {
      stop();
      await start(context);
      vscode.window.showInformationMessage('RuneScript: language server restarted.');
    }),
  );
  context.subscriptions.push(
    vscode.commands.registerCommand('runescript.showOutput', () => output.show()),
  );

  registerDebugger(context);
  registerRunLenses(context);
  start(context);
}

// ---------------------------------------------------------------------------
// Script debugger: the `torirs` debug type.
//
// The adapter is the server itself (torirsserver --debug-port N speaks the
// Debug Adapter Protocol on loopback, to several clients at once). The
// extension relays the link (TorirsAdapter) only to add each file's checksum
// to setBreakpoints. The ToriRS Debug commands send the server's custom requests
// (docs/SCRIPT_DEBUGGER.md): pausing a zone, an instance or the world, and
// running a trigger.
// ---------------------------------------------------------------------------

function torirsSession() {
  const session = vscode.debug.activeDebugSession;
  if (!session || session.type !== 'torirs') {
    vscode.window.showWarningMessage('ToriRS Debug: attach to a server first.');
    return null;
  }
  return session;
}

// "3222 3218 0", "3222,3218", or a player's name: the tile (or the player)
// whose zone or instance is meant.
async function askWhere(prompt) {
  const text = await vscode.window.showInputBox({
    prompt,
    placeHolder: 'x z [level]   or   a player\'s name',
  });
  if (text === undefined || text.trim() === '') return null;
  const parts = text.trim().split(/[\s,]+/);
  if (parts.length >= 2 && parts.every((p) => /^-?\d+$/.test(p))) {
    return { x: Number(parts[0]), z: Number(parts[1]), level: Number(parts[2] || 0) };
  }
  return { player: text.trim() };
}

async function torirsRequest(command, args) {
  const session = torirsSession();
  if (!session) return;
  try {
    return await session.customRequest(command, args || {});
  } catch (err) {
    vscode.window.showErrorMessage(`ToriRS Debug: ${err.message || err}`);
    return undefined;
  }
}

// The hash sscompile records for every source file it compiles (the `unit`
// lines of pack.manifest): ssc_hash_bytes(bytes, SSC_HASH_SEED) in
// src/serverscript/ssc_hash.h, eight bytes at a time, little-endian.
const M64 = (1n << 64n) - 1n;

function sscMix(h) {
  h ^= h >> 33n;
  h = (h * 0xff51afd7ed558ccdn) & M64;
  h ^= h >> 33n;
  h = (h * 0xc4ceb9fe1a85ec53n) & M64;
  h ^= h >> 33n;
  return h;
}

function ssc64(bytes) {
  let h = 0x9e3779b97f4a7c15n ^ ((BigInt(bytes.length) * 0x9ddfea08eb382d69n) & M64);
  let i = 0;
  for (; i + 8 <= bytes.length; i += 8)
    h = ((h ^ sscMix(bytes.readBigUInt64LE(i))) * 0x9e3779b97f4a7c15n) & M64;
  if (i < bytes.length) {
    const tail = Buffer.alloc(8);
    bytes.copy(tail, 0, i);
    h = ((h ^ sscMix(tail.readBigUInt64LE(0) ^ 0x5bd1e995n)) * 0x9e3779b97f4a7c15n) & M64;
  }
  return sscMix(h).toString(16).padStart(16, '0');
}

// The file's current text as bytes: the open document when it has unsaved
// edits (they are not in any build, so it will not match), else the file.
function currentBytes(filePath) {
  const doc = vscode.workspace.textDocuments.find((d) => d.uri.fsPath === filePath);
  if (doc && doc.isDirty) return Buffer.from(doc.getText(), 'utf8');
  try {
    return fs.readFileSync(filePath);
  } catch (err) {
    return null;
  }
}

// `source.checksums` for a setBreakpoints: the server binds a file's
// breakpoints only when one of them is the hash the running build recorded
// for it (docs/SCRIPT_DEBUGGER.md §3.1). The text with CRLF made LF is sent
// too, so a Windows checkout matches a build made from an LF one.
function addChecksums(request) {
  const source = request.arguments && request.arguments.source;
  if (!source || !source.path || source.checksums) return;
  const bytes = currentBytes(source.path);
  if (!bytes) return;
  const sums = [ssc64(bytes)];
  const lf = Buffer.from(bytes.toString('latin1').replace(/\r\n/g, '\n'), 'latin1');
  if (lf.length !== bytes.length) sums.push(ssc64(lf));
  source.checksums = sums.map((checksum) => ({ algorithm: 'ssc64', checksum }));
}

// The DAP link to the server, in the extension so setBreakpoints can carry
// each file's checksum; everything else passes through as it is, with two
// additions (docs/SCRIPT_DEBUGGER.md §10):
//   - after `torirs/scriptsReloaded` it sends each file's breakpoints again
//     with the file's checksum as it is now, so a breakpoint set against the
//     text before a Submit binds in the build that has the edit (its answers
//     are its own and are not passed on; the server's `breakpoint` events say
//     what moved);
//   - the answer to `attach` / `launch` carries how the repack on launch went
//     (`body.repack`): a failed or handed-back repack refuses the launch, and
//     is shown with what to do next.
const RELAY_SEQ_BASE = 1000000000;

class TorirsAdapter {
  constructor(host, port, config) {
    this.emitter = new vscode.EventEmitter();
    this.onDidSendMessage = this.emitter.event;
    this.input = Buffer.alloc(0);
    this.config = config || {};
    this.breakpoints = new Map(); // path -> the last setBreakpoints arguments
    this.relaySeq = RELAY_SEQ_BASE;
    this.socket = net.connect(port, host);
    this.socket.on('data', (data) => this.receive(data));
    this.socket.on('error', (err) => {
      this.emitter.fire({
        type: 'event',
        event: 'output',
        seq: 0,
        body: { category: 'stderr', output: `ToriRS Debug: ${host}:${port}: ${err.message}\n` },
      });
    });
    this.socket.on('close', () => this.emitter.fire({ type: 'event', event: 'terminated', seq: 0, body: {} }));
  }

  write(message) {
    const body = Buffer.from(JSON.stringify(message), 'utf8');
    this.socket.write(`Content-Length: ${body.length}\r\n\r\n`);
    this.socket.write(body);
  }

  handleMessage(message) {
    // The repack on launch asked of the session's editor server directly
    // (maped_client.js): the server is told not to relay it, the attach goes
    // first (so breakpoints can bind against what runs), and its answer is
    // held until the Submit the extension queued has ended.
    if (message.type === 'request' && (message.command === 'attach' || message.command === 'launch')
        && this.config.mapedPort && this.config.repack !== false) {
      const args = Object.assign({}, message.arguments || {}, { repack: false });
      this.directSeq = message.seq;
      this.direct = mapedClient.submitForDebugger({
        host: this.config.host || '127.0.0.1',
        port: this.config.mapedPort,
        everything: this.config.repack === 'everything',
        onLine: (line) => this.emitter.fire({ type: 'event', event: 'output', seq: 0,
          body: { category: 'console', output: `[editor] ${line}\n` } }),
      }).catch((err) => ({ outcome: 'editorGone', message: err.message }));
      this.write(Object.assign({}, message, { arguments: args }));
      return;
    }
    if (message.type === 'request' && message.command === 'setBreakpoints') {
      const source = message.arguments && message.arguments.source;
      if (source && source.path) this.breakpoints.set(source.path, JSON.parse(JSON.stringify(message.arguments)));
      addChecksums(message);
    }
    this.write(message);
  }

  // The scripts were swapped: every file's breakpoints again, checksummed now.
  resendBreakpoints() {
    for (const args of this.breakpoints.values()) {
      const request = { seq: ++this.relaySeq, type: 'request', command: 'setBreakpoints', arguments: JSON.parse(JSON.stringify(args)) };
      if (request.arguments.source) delete request.arguments.source.checksums;
      addChecksums(request);
      this.write(request);
    }
  }

  receive(data) {
    this.input = Buffer.concat([this.input, data]);
    for (;;) {
      const end = this.input.indexOf('\r\n\r\n');
      if (end < 0) return;
      const header = this.input.slice(0, end).toString('ascii');
      const match = /Content-Length:\s*(\d+)/i.exec(header);
      if (!match) {
        this.socket.destroy();
        return;
      }
      const length = Number(match[1]);
      if (this.input.length < end + 4 + length) return;
      const body = this.input.slice(end + 4, end + 4 + length).toString('utf8');
      this.input = this.input.slice(end + 4 + length);
      const message = JSON.parse(body);
      // The relay's own requests are answered to the relay.
      if (message.type === 'response' && message.request_seq > RELAY_SEQ_BASE) continue;
      if (message.type === 'event' && message.event === 'torirs/scriptsReloaded') this.resendBreakpoints();
      if (message.type === 'response' && this.direct && message.request_seq === this.directSeq) {
        const held = message;
        const direct = this.direct;
        this.direct = null;
        direct.then((repack) => {
          held.body = Object.assign({}, held.body || {}, { repack });
          // As the relay answers (§10.1): a failed, handed-back, refused or
          // cancelled repack refuses the launch.
          if (['failed', 'handedBack', 'restartNeeded', 'cancelled'].includes(repack.outcome) && held.success) {
            held.success = false;
            held.message = repack.message || `the scripts repack ended ${repack.outcome}`;
          }
          repackAnswered(this.config, held);
          this.emitter.fire(held);
        });
        continue;
      }
      if (message.type === 'response' && (message.command === 'attach' || message.command === 'launch'))
        repackAnswered(this.config, message);
      this.emitter.fire(message);
    }
  }

  dispose() {
    this.socket.destroy();
    this.emitter.dispose();
  }
}

// What the repack on launch came to (the answer's body.repack), said to the
// user: a compile error in the Problems panel and a notification that opens
// the file at its line or starts on the previous build; a handed-back repack
// with what is pending and the two ways on; no editor, or an editor that went,
// as a notice that nothing was repacked.
let repackDiagnostics = null;

function repackAnswered(config, response) {
  const repack = (response.body && response.body.repack) || null;
  if (!repack) return;
  const outcome = repack.outcome;
  if (repackDiagnostics) repackDiagnostics.clear();
  if (outcome === 'failed') {
    const diags = repack.diagnostics || [];
    const root = config.localRoot || (vscode.workspace.workspaceFolders || [])[0]?.uri.fsPath || '';
    const byFile = new Map();
    for (const d of diags) {
      const file = path.isAbsolute(d.file) ? d.file : path.join(root, d.file);
      const range = new vscode.Range(Math.max(0, d.line - 1), 0, Math.max(0, d.line - 1), 200);
      const list = byFile.get(file) || [];
      list.push(new vscode.Diagnostic(range, d.message || 'compile error', vscode.DiagnosticSeverity.Error));
      byFile.set(file, list);
    }
    if (repackDiagnostics) for (const [file, list] of byFile) repackDiagnostics.set(vscode.Uri.file(file), list);
    const first = diags[0];
    const actions = first ? ['Open file', 'Debug the previous build'] : ['Debug the previous build'];
    vscode.window.showErrorMessage(`ToriRS Debug: ${response.message || 'the scripts repack failed'}`, ...actions).then((pick) => {
      if (pick === 'Open file' && first) {
        const file = path.isAbsolute(first.file) ? first.file : path.join(root, first.file);
        vscode.window.showTextDocument(vscode.Uri.file(file), {
          selection: new vscode.Range(Math.max(0, first.line - 1), 0, Math.max(0, first.line - 1), 0),
        });
      } else if (pick === 'Debug the previous build') {
        vscode.debug.startDebugging(undefined, Object.assign({}, config, { repack: false }));
      }
    });
  } else if (outcome === 'handedBack') {
    const pending = (repack.pending || []).join('; ');
    vscode.window
      .showWarningMessage(
        `ToriRS Debug: other edits are saved but not submitted (${pending}). A scripts-only repack would leave them out.`,
        'Submit everything',
        'Debug without repacking',
      )
      .then((pick) => {
        if (pick === 'Submit everything')
          vscode.debug.startDebugging(undefined, Object.assign({}, config, { repack: 'everything' }));
        else if (pick === 'Debug without repacking')
          vscode.debug.startDebugging(undefined, Object.assign({}, config, { repack: false }));
      });
  } else if (outcome === 'noEditor' || outcome === 'editorGone') {
    vscode.window.showInformationMessage(
      outcome === 'noEditor'
        ? 'ToriRS Debug: no map editor is attached to this server, so nothing was repacked: debugging the scripts as built.'
        : 'ToriRS Debug: the map editor went away during the repack: debugging the scripts as built.',
    );
  } else if (outcome === 'restartNeeded' || outcome === 'cancelled') {
    vscode.window.showWarningMessage(`ToriRS Debug: ${response.message || outcome}`);
  }
}

// The rs2 files open with unsaved edits, saved before a launch: the repack
// builds what is on disk (the design's debugger-launch flow, step 2).
async function saveScriptsBeforeLaunch() {
  for (const doc of vscode.workspace.textDocuments) {
    if (doc.isDirty && (doc.languageId === 'runescript' || doc.fileName.endsWith('.rs2'))) await doc.save();
  }
}

// `torirs/scriptsReloaded`: the server swapped its scripts. Said in the
// status bar until the session ends.
function registerReloadStatus(context) {
  const item = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 0);
  item.command = 'workbench.action.debug.callStack';
  context.subscriptions.push(
    item,
    vscode.debug.onDidReceiveDebugSessionCustomEvent((e) => {
      if (e.session.type !== 'torirs' || e.event !== 'torirs/scriptsReloaded') return;
      const body = e.body || {};
      const changed = body.changedCount !== undefined ? body.changedCount : (body.changedScripts || []).length;
      const held = (body.heldOnOld || []).length;
      item.text = `$(debug-restart) scripts reloaded: generation ${body.toGeneration}, ${changed} changed, ${held} threads still on the previous build`;
      item.tooltip = (body.changedScripts || []).join('\n') || 'no script changed';
      item.show();
    }),
    vscode.debug.onDidTerminateDebugSession((session) => {
      if (session.type === 'torirs') item.hide();
    }),
  );
}

// An editor session's state file (src/torirsmaped/torirs_maped_session.h):
// <repo>/build/sessions/<world>[@<hash>]/session.json names the content root,
// the debug port and the token. The session for a folder is the one whose
// content root holds it, or holds the folder, newest first; a session whose
// editor server is gone does not count (its file was left by a crash).
function sessionsNear(start) {
  const found = [];
  const seen = new Set();
  let dir = start ? path.resolve(start) : null;
  for (let i = 0; dir && i < 12; i++) {
    const root = path.join(dir, 'build', 'sessions');
    if (!seen.has(root) && fs.existsSync(root)) {
      seen.add(root);
      for (const name of fs.readdirSync(root)) {
        const file = path.join(root, name, 'session.json');
        try {
          const state = JSON.parse(fs.readFileSync(file, 'utf8'));
          const pid = state.pids && state.pids.torirsmaped;
          if (pid) {
            try {
              process.kill(pid, 0);
            } catch (e) {
              if (e.code === 'ESRCH') continue;
            }
          }
          found.push({ file, state, mtime: fs.statSync(file).mtimeMs });
        } catch (e) {
          /* not a session, or half written: skip it */
        }
      }
    }
    const up = path.dirname(dir);
    if (up === dir) break;
    dir = up;
  }
  return found.sort((a, b) => b.mtime - a.mtime);
}

function sessionFor(folder, world) {
  const norm = (p) => path.resolve(p).replace(/\\/g, '/').toLowerCase();
  const where = folder ? norm(folder) : '';
  const starts = [folder, vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0]
    && vscode.workspace.workspaceFolders[0].uri.fsPath].filter(Boolean);
  for (const start of starts) {
    for (const s of sessionsNear(start)) {
      if (world && s.state.world !== world) continue;
      const root = norm(s.state.content_root || '');
      if (!where || where.startsWith(root) || root.startsWith(where)) return s.state;
    }
  }
  return null;
}

function registerDebugger(context) {
  registerReloadStatus(context);
  repackDiagnostics = vscode.languages.createDiagnosticCollection('torirs-repack');
  context.subscriptions.push(repackDiagnostics);
  context.subscriptions.push(
    vscode.debug.registerDebugAdapterDescriptorFactory('torirs', {
      createDebugAdapterDescriptor(session) {
        const config = session.configuration;
        return new vscode.DebugAdapterInlineImplementation(
          new TorirsAdapter(config.host || '127.0.0.1', Number(config.port || 43600), config),
        );
      },
    }),
    vscode.debug.registerDebugConfigurationProvider('torirs', {
      async resolveDebugConfiguration(folder, config) {
        // F5 with no launch.json: attach to the default port.
        if (!config.type && !config.request && !config.name) {
          config.type = 'torirs';
          config.request = 'attach';
          config.name = 'Attach to ToriRS server';
        }
        // No port given: the editor session whose content root holds this
        // folder (or `"session": "<world>"` picks one by revconfig).
        if (!config.port) {
          const state = sessionFor(folder && folder.uri.fsPath, config.session);
          if (state && state.debug && state.debug.port) {
            config.host = config.host || state.debug.host;
            config.port = state.debug.port;
            if (config.token === undefined && state.debug.token) config.token = state.debug.token;
            if (!config.localRoot) config.localRoot = state.content_root;
            // The repack goes to the session's editor server itself when it
            // answers (docs/SCRIPT_DEBUGGER.md §10.1); else the game server
            // relays it.
            const maped = state.ports && state.ports.maped;
            if (maped && config.mapedPort === undefined
                && await mapedClient.reachable(config.host || '127.0.0.1', maped))
              config.mapedPort = maped;
          }
        }
        config.host = config.host || '127.0.0.1';
        config.port = Number(config.port || 43600);
        if (!config.localRoot && folder) config.localRoot = folder.uri.fsPath;
        // A server started with --debug-token wants it in attach; the same
        // environment variable the server reads is the default.
        if (config.token === undefined && process.env.TORIRSSERVER_DEBUG_TOKEN)
          config.token = process.env.TORIRSSERVER_DEBUG_TOKEN;
        // The repack on launch builds what is saved.
        if (config.repack !== false) await saveScriptsBeforeLaunch();
        return config;
      },
    }),
    vscode.commands.registerCommand('torirs.pauseZone', async () => {
      const where = await askWhere('Pause the zone at this tile, or the one this player stands in');
      if (where) await torirsRequest('torirs/pauseZone', where);
    }),
    vscode.commands.registerCommand('torirs.resumeZone', async () => {
      const where = await askWhere('Resume the zone paused at this tile, or the one this player stands in');
      if (where) await torirsRequest('torirs/resumeZone', where);
    }),
    vscode.commands.registerCommand('torirs.pauseInstance', async () => {
      const where = await askWhere('Pause the map instance holding this tile, or this player');
      if (where) await torirsRequest('torirs/pauseInstance', where);
    }),
    vscode.commands.registerCommand('torirs.pauseWorld', async () => {
      await torirsRequest('torirs/pauseWorld', {});
    }),
    vscode.commands.registerCommand('torirs.runTrigger', async () => {
      const script = await vscode.window.showInputBox({
        prompt: 'Script to run',
        placeHolder: '[proc,my_proc]  or  opnpc1,hans',
      });
      if (!script) return;
      const player = await vscode.window.showInputBox({
        prompt: 'As which player? (empty: none)',
      });
      if (player === undefined) return;
      const npc = await vscode.window.showInputBox({
        prompt: 'With which npc slot? (empty: none)',
        validateInput: (v) => (v === '' || /^\d+$/.test(v) ? null : 'an npc slot number, or empty'),
      });
      if (npc === undefined) return;
      const stop = await vscode.window.showQuickPick(['Stop on its first line', 'Run to a breakpoint'], {
        placeHolder: 'How should it start?',
      });
      if (!stop) return;
      const args = { script, stopOnEntry: stop.startsWith('Stop') };
      if (player) args.player = player;
      if (npc !== '') args.npc = Number(npc);
      await torirsRequest('torirs/runTrigger', args);
    }),
  );
}

// ---------------------------------------------------------------------------
// Run | Debug above each script, the way a test runner puts them above a test.
//
// A lens on every `[trigger,subject]` header of a server script (.rs2). Run
// starts the script with no stops at all (breakpoints, steps and errors pass
// it by); Debug starts it under the debugger, stopping on its first line
// unless `runescript.debug.stopOnEntry` is off, and then at any breakpoint.
// Either one attaches to the server first if no ToriRS session is open, then
// asks for exactly what the trigger needs: the player who clicks, the npc,
// loc, ground item or backpack item clicked, and the script's own arguments.
// The pickers are filled by `torirs/candidates`, so they show what is in the
// world now, nearest first, and only things the script's subject accepts.
// ---------------------------------------------------------------------------

const HEADER_RE = /^\[([a-z_0-9]+),([^\]\s]+)\](?:\(([^)]*)\))?/;

function parseHeader(text) {
  const m = HEADER_RE.exec(text);
  if (!m) return null;
  const params = [];
  if (m[3] && m[3].trim() !== '') {
    for (const piece of m[3].split(',')) {
      const words = piece.trim().split(/\s+/);
      if (words.length < 2) continue;
      params.push({ type: words[0], name: words[1] });
    }
  }
  return { trigger: m[1], subject: m[2], params };
}

// What a trigger runs on. `player`: the clicking player, `npc`/`loc`/`obj`/
// `held`: the thing clicked ('subject': it must match the header's subject),
// `player2`: the other player, `use`: the backpack item used on the target
// (a ...u trigger reads it as last_useitem).
// `optional` marks what a proc or label may be given but does not need.
function triggerNeeds(trigger) {
  const t = trigger;
  const variant = (re) => re.test(t);
  if (t === 'proc' || t === 'label' || t === 'debugproc')
    return { player: 'optional', npc: 'optional', args: true };
  if (variant(/^ai_(op|ap)npc[1-5]$/)) return { npc: 'subject' };
  if (variant(/^ai_(op|ap)loc[1-5]$/)) return { npc: 'subject', loc: 'any' };
  if (variant(/^ai_(op|ap)obj[1-5]$/)) return { npc: 'subject', obj: 'any' };
  if (variant(/^ai_(op|ap)player[1-5]$/)) return { npc: 'subject', player: 'required' };
  if (variant(/^ai_/)) return { npc: 'subject' };
  if (variant(/^(op|ap)npc[1-5t]$/)) return { player: 'required', npc: 'subject' };
  if (variant(/^(op|ap)npcu$/)) return { player: 'required', npc: 'subject', use: true };
  if (variant(/^(op|ap)loc[1-5t]$/)) return { player: 'required', loc: 'subject' };
  if (variant(/^(op|ap)locu$/)) return { player: 'required', loc: 'subject', use: true };
  if (variant(/^(op|ap)obj[1-5t]$/)) return { player: 'required', obj: 'subject' };
  if (variant(/^(op|ap)obju$/)) return { player: 'required', obj: 'subject', use: true };
  if (variant(/^(op|ap)player[1-5t]$/)) return { player: 'required', player2: true };
  if (variant(/^(op|ap)playeru$/)) return { player: 'required', player2: true, use: true };
  if (t === 'opheldu') return { player: 'required', held: 'subject', use: true };
  if (variant(/^opheld[1-5t]$/)) return { player: 'required', held: 'subject' };
  if (variant(/^inv_button[1-5d]$/)) return { player: 'required', held: 'any' };
  if (t === 'queue' || t === 'softtimer' || t === 'timer') return { player: 'required', args: true };
  return { player: 'required' };
}

class RunLensProvider {
  constructor() {
    this.changed = new vscode.EventEmitter();
    this.onDidChangeCodeLenses = this.changed.event;
    vscode.workspace.onDidChangeConfiguration((e) => {
      if (e.affectsConfiguration('runescript.codeLens.runDebug')) this.changed.fire();
    });
  }

  provideCodeLenses(document) {
    if (!document.uri.path.endsWith('.rs2')) return [];
    if (!vscode.workspace.getConfiguration('runescript').get('codeLens.runDebug', true)) return [];
    const lenses = [];
    for (let line = 0; line < document.lineCount; line++) {
      const text = document.lineAt(line).text;
      if (text.charCodeAt(0) !== 91 /* [ */) continue;
      const header = parseHeader(text);
      if (!header) continue;
      const range = new vscode.Range(line, 0, line, 0);
      const script = `[${header.trigger},${header.subject}]`;
      lenses.push(
        new vscode.CodeLens(range, {
          title: '$(play) Run',
          tooltip: `Run ${script} on the server, ignoring breakpoints`,
          command: 'torirs.runScript',
          arguments: [document.uri, line, 'run'],
        }),
        new vscode.CodeLens(range, {
          title: '$(debug-alt) Debug',
          tooltip: `Run ${script} under the debugger`,
          command: 'torirs.runScript',
          arguments: [document.uri, line, 'debug'],
        }),
      );
    }
    return lenses;
  }
}

// The session to send requests to: the active ToriRS one, any other open
// ToriRS one, or one started now with the workspace's own attach
// configuration (else the default port).
let torirsSessions = new Set();

async function ensureTorirsSession(folder) {
  const active = vscode.debug.activeDebugSession;
  if (active && active.type === 'torirs') return active;
  for (const session of torirsSessions) return session;

  const launch = vscode.workspace.getConfiguration('launch', folder ? folder.uri : undefined);
  const configs = (launch.get('configurations') || []).filter((c) => c.type === 'torirs');
  const config = configs[0] || { type: 'torirs', request: 'attach', name: 'Attach to ToriRS server' };

  const started = new Promise((resolve) => {
    const sub = vscode.debug.onDidStartDebugSession((session) => {
      if (session.type !== 'torirs') return;
      sub.dispose();
      resolve(session);
    });
    setTimeout(() => {
      sub.dispose();
      resolve(null);
    }, 10000);
  });
  const ok = await vscode.debug.startDebugging(folder, config);
  if (!ok) {
    vscode.window.showErrorMessage('ToriRS Debug: could not attach to the server (is it running with --debug-port?).');
    return null;
  }
  const session = await started;
  if (!session) vscode.window.showErrorMessage('ToriRS Debug: the server did not answer the attach.');
  return session;
}

async function askServer(session, command, args) {
  try {
    return await session.customRequest(command, args || {});
  } catch (err) {
    vscode.window.showErrorMessage(`ToriRS Debug: ${err.message || err}`);
    return undefined;
  }
}

// One QuickPick over `torirs/candidates`. `remembered` is a key of the item
// picked last time for this script (it goes to the top, marked); `extra` are
// rows put before the list (e.g. "nobody" for an optional player). Returns
// the picked item, `null` if the list was empty, or `undefined` on Escape.
async function pickCandidate(session, query, title, remembered, extra) {
  const answer = await askServer(session, 'torirs/candidates', query);
  if (answer === undefined) return undefined;
  const items = (answer.items || answer.body?.items || []).map((item) => ({
    label: item.label,
    description: item.detail,
    item,
    key: candidateKey(item),
  }));
  if (items.length === 0 && !(extra && extra.length)) return null;
  const rows = (extra || []).map((row) => Object.assign({ key: candidateKey(row.item) }, row)).concat(items);
  if (rows.length === 1) return rows[0].item;
  // Last time's choice goes on top, where Enter takes it.
  const last = remembered === undefined ? -1 : rows.findIndex((row) => row.key === remembered);
  if (last > 0) rows.unshift(rows.splice(last, 1)[0]);
  if (last >= 0) rows[0].detail = 'picked last time';
  const picked = await vscode.window.showQuickPick(rows, {
    title,
    placeHolder: title,
    matchOnDescription: true,
  });
  if (!picked) return undefined;
  return picked.item;
}

function candidateKey(item) {
  if (!item) return '';
  if (item.none) return 'none';
  if (item.player !== undefined) return `player:${item.player}`;
  if (item.npc !== undefined) return `npc:${item.npc}`;
  if (item.obj !== undefined) return `obj:${item.obj}`;
  if (item.held !== undefined) return `held:${item.held}`;
  if (item.loc) return `loc:${item.loc.x},${item.loc.z},${item.loc.level},${item.loc.id}`;
  return '';
}

function nothingThere(what, subject) {
  const which = subject === '_' ? '' : ` matching ${subject}`;
  vscode.window.showWarningMessage(`ToriRS Debug: there is no ${what}${which} to run this on.`);
}

const NONE_ROW = (what) => ({ label: `$(circle-slash) No ${what}`, item: { none: true } });

async function runScript(context, uri, line, mode) {
  const document = await vscode.workspace.openTextDocument(uri);
  const header = parseHeader(document.lineAt(line).text);
  if (!header) {
    vscode.window.showWarningMessage('ToriRS Debug: that line is no longer a script header.');
    return;
  }
  const script = `[${header.trigger},${header.subject}]`;
  const needs = triggerNeeds(header.trigger);
  const memoryKey = `torirs.run.${script}`;
  const memory = context.workspaceState.get(memoryKey) || {};
  const picked = {};

  const session = await ensureTorirsSession(vscode.workspace.getWorkspaceFolder(uri));
  if (!session) return;

  const request = { script };
  let near = null; // { near: name } or { x, z, level }: where loc/obj searches look from

  if (needs.player) {
    const optional = needs.player === 'optional';
    const player = await pickCandidate(
      session,
      { kind: 'player' },
      optional ? `${script}: as which player?` : `${script}: which player clicks?`,
      memory.player,
      optional ? [NONE_ROW('player')] : undefined,
    );
    if (player === undefined) return;
    if (player === null) {
      vscode.window.showWarningMessage('ToriRS Debug: nobody is logged in to run this as.');
      return;
    }
    picked.player = candidateKey(player);
    if (!player.none) {
      request.player = player.player;
      near = { near: player.player };
    }
  }

  if (needs.npc) {
    const optional = needs.npc === 'optional';
    const subject = optional ? '_' : header.subject;
    const query = Object.assign({ kind: 'npc', subject }, near || {});
    const npc = await pickCandidate(
      session,
      query,
      `${script}: which npc?`,
      memory.npc,
      optional ? [NONE_ROW('npc')] : undefined,
    );
    if (npc === undefined) return;
    if (npc === null) return nothingThere('npc', subject);
    picked.npc = candidateKey(npc);
    if (!npc.none) {
      request.npc = npc.npc;
      if (!near && npc.at) near = { x: npc.at.x, z: npc.at.z, level: npc.at.level };
    }
  }

  if (needs.player2) {
    const other = await pickCandidate(
      session,
      { kind: 'player' },
      `${script}: on which other player?`,
      memory.player2,
    );
    if (other === undefined) return;
    if (other === null) return nothingThere('other player', '_');
    picked.player2 = candidateKey(other);
    request.player2 = other.player;
  }

  for (const kind of ['loc', 'obj']) {
    if (!needs[kind]) continue;
    const subject = needs[kind] === 'subject' ? header.subject : '_';
    if (kind === 'loc' && !near) {
      vscode.window.showWarningMessage('ToriRS Debug: a loc is looked for around a player or npc; there is none.');
      return;
    }
    const query = Object.assign({ kind, subject }, near || {});
    const what = kind === 'loc' ? 'loc' : 'ground item';
    const thing = await pickCandidate(session, query, `${script}: which ${what}?`, memory[kind]);
    if (thing === undefined) return;
    if (thing === null) return nothingThere(`${what} nearby`, subject);
    picked[kind] = candidateKey(thing);
    request[kind] = thing[kind];
  }

  if (needs.held) {
    const subject = needs.held === 'subject' ? header.subject : '_';
    const held = await pickCandidate(
      session,
      { kind: 'held', subject, near: request.player },
      `${script}: which backpack item?`,
      memory.held,
    );
    if (held === undefined) return;
    if (held === null) return nothingThere(`item in ${request.player}'s backpack`, subject);
    picked.held = candidateKey(held);
    request.held = held.held;
  }

  if (needs.use) {
    const used = await pickCandidate(
      session,
      { kind: 'held', subject: '_', near: request.player },
      needs.held ? `${script}: which backpack item is used on it?` : `${script}: which backpack item is used?`,
      memory.use,
    );
    if (used === undefined) return;
    if (used === null) return nothingThere(`item in ${request.player}'s backpack`, '_');
    picked.use = candidateKey(used);
    request.useHeld = used.held;
  }

  if (needs.args && header.params.length) {
    request.args = [];
    const lastArgs = memory.args || {};
    for (const param of header.params) {
      const value = await vscode.window.showInputBox({
        title: `${script}: ${param.type} ${param.name}`,
        prompt: argPrompt(param.type),
        value: lastArgs[param.name] !== undefined ? lastArgs[param.name] : '',
        ignoreFocusOut: true,
      });
      if (value === undefined) return;
      request.args.push({ type: param.type, value });
    }
    picked.args = {};
    header.params.forEach((param, i) => (picked.args[param.name] = request.args[i].value));
  }

  if (mode === 'run') {
    request.noStop = true;
  } else {
    request.stopOnEntry = vscode.workspace.getConfiguration('runescript').get('debug.stopOnEntry', true);
  }

  await context.workspaceState.update(memoryKey, picked);
  const answer = await runWhenFree(session, request);
  if (answer === undefined) return;
  const outcome = answer.outcome || answer.body?.outcome;
  const said = {
    finished: `${script} ran to its end.`,
    waiting: `${script} is waiting (a delay, a dialogue or a p_* wait); it carries on in the world.`,
    held: `${script} is stopped in the debugger.`,
    aborted: `${script} stopped on an error; see the Debug Console.`,
    dropped: `${script} was dropped: ${answer.why || answer.body?.why || 'another script was already waiting'}.`,
  }[outcome] || `${script}: ${outcome}`;
  if (outcome === 'aborted') vscode.window.showErrorMessage(`ToriRS: ${said}`);
  else if (outcome === 'dropped') vscode.window.showWarningMessage(`ToriRS: ${said}`);
  else vscode.window.setStatusBarMessage(`ToriRS: ${said}`, 6000);
}

// A click made while its player is in a p_delay is latched until the delay
// ends; do the same with a run the server refuses for that reason, rather than
// make the user click again. Ticks are 600 ms; give up after a few tries.
async function runWhenFree(session, request) {
  for (let attempt = 0; ; attempt++) {
    try {
      return await session.customRequest('torirs/runTrigger', request);
    } catch (err) {
      const message = String(err.message || err);
      const delay = /p_delay for (\d+) more tick/.exec(message);
      if (!delay || attempt >= 4) {
        vscode.window.showErrorMessage(`ToriRS Debug: ${message}`);
        return undefined;
      }
      vscode.window.setStatusBarMessage(`ToriRS: waiting out ${request.player}'s p_delay…`, 3000);
      await new Promise((resolve) => setTimeout(resolve, Number(delay[1]) * 600 + 150));
    }
  }
}

function argPrompt(type) {
  switch (type) {
    case 'int': return 'A number.';
    case 'string': return 'Text, as it is (no quotes).';
    case 'boolean': return 'true or false.';
    case 'coord': return 'x z [level], or 0_50_50_22_18, or a packed coord.';
    default: return `The ${type}'s name (as in its config file), its id, or null.`;
  }
}

function registerRunLenses(context) {
  context.subscriptions.push(
    vscode.languages.registerCodeLensProvider({ language: 'runescript', pattern: '**/*.rs2' }, new RunLensProvider()),
    vscode.commands.registerCommand('torirs.runScript', (uri, line, mode) => {
      if (!uri) {
        // From the palette: the script the cursor is in.
        const editor = vscode.window.activeTextEditor;
        if (!editor) return;
        uri = editor.document.uri;
        line = editor.selection.active.line;
        while (line > 0 && !parseHeader(editor.document.lineAt(line).text)) line--;
        mode = mode || 'debug';
      }
      return runScript(context, uri, line, mode);
    }),
    vscode.commands.registerCommand('torirs.runScriptNoDebug', () =>
      vscode.commands.executeCommand('torirs.runScript', undefined, undefined, 'run'),
    ),
    vscode.debug.onDidStartDebugSession((session) => {
      if (session.type === 'torirs') torirsSessions.add(session);
    }),
    vscode.debug.onDidTerminateDebugSession((session) => torirsSessions.delete(session)),
  );
}

function deactivate() {
  stop();
}

module.exports = { activate, deactivate };
