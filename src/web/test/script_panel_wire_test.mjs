/*
 * The Script panel's wire and colour, in Node (make -C src test-web-script-panel):
 *
 *   - the maped frames it writes decode as torirs_maped.h says (HELLO, a
 *     TEXT_SPLICE in the v2 command encoding, a FACT_CMD and FACT_DOC_TEXT
 *     read back);
 *   - splicesFor turns any replacement into splices of at most 1024 bytes,
 *     cut at character boundaries, that rebuild the same text when applied in
 *     order, multi-byte text included;
 *   - the copy hash is ToriRSMapEd_LinksFileHash's;
 *   - REQ_LINKS encodes as ToriRSMapEd_LinksQueryEncode writes it, and a
 *     FACT_LINKS answer to Make world's version (MAKE_COPY, PLAN_COPY), laid
 *     out as torirs_maped_links_wire.c handle_links writes it, decodes field
 *     for field (OK with the official file's bytes, ALREADY, REFUSED, the
 *     server's refusal with no plan, a torn or overlong answer as bad);
 *   - with the grammars built (build/script_grammars, `make script-grammars`),
 *     the runescript highlights query names a header's trigger and a string in
 *     quest_thistlewick-shaped text, and an incremental reparse after an edit
 *     agrees with a fresh parse.
 */
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { readFileSync, existsSync } from 'node:fs';
import path from 'node:path';
import {
  Writer, Reader, frame, splitFrames, encodeSplice, decodeFactCmd, decodeDocText, splicesFor,
  charIndexOfByte, linksFileHash, utf8, SPLICE_MAX, DOC, CMD_TEXT_SPLICE,
  REQ, FACT, CAP, LINKS_OP, COPY, encodeLinks, decodeFactLinks, decodeFactHello
} from '../maped_wire.mjs';

let checks = 0;
const check = (cond, what) => { assert.ok(cond, what); checks++; };

/* Frames. */
{
  const hello = frame(1, new Writer().u32(2).u32(2).u32(0).done());
  const [frames, rest] = splitFrames(hello);
  check(frames.length === 1 && frames[0].type === 1 && frames[0].payload.length === 12 && rest.length === 0,
    'a HELLO is one 8+12 byte frame');
  const torn = splitFrames(hello.subarray(0, 10));
  check(torn[0].length === 0 && torn[1].length === 10, 'a torn frame waits for the rest');
}

/* The splice as a CMD, then as the FACT_CMD the server would broadcast. */
{
  const cmd = encodeSplice(DOC.TEXT, 'rs2:torirs/a.rs2', 7, 'ab', 'éx');
  const r = new Reader(cmd);
  check(r.u32() === DOC.TEXT && r.string() === 'rs2:torirs/a.rs2' && r.u32() === CMD_TEXT_SPLICE, 'kind, key, cmd kind');
  check(r.u32() === 1 && r.u32() === 1, 'a splice has both halves');
  const len = r.u32();
  check(len === 12 + 2 + 3 && r.u32() === 7 && r.u32() === 2 && r.u32() === 3, 'offset and byte lengths (UTF-8)');
  const fact = new Writer().u32(41).u32(0).bytes(cmd).done();
  const d = decodeFactCmd(fact);
  check(!d.bad && d.seq === 41 && d.direction === 0 && d.key === 'rs2:torirs/a.rs2', 'FACT_CMD decodes');
  check(d.splice.offset === 7 && utf8.decode(d.splice.after) === 'éx', 'its splice decodes');
  assert.throws(() => encodeSplice(DOC.TEXT, 'k', 0, 'x'.repeat(600), 'y'.repeat(600)), /more than 1024/);
  checks++;
}

/* FACT_DOC_TEXT. */
{
  const text = utf8.encode('[opnpc1,thistle]\n');
  const p = new Writer().u32(0).u32(DOC.TEXT).string('rs2:torirs/x.rs2').string('').u32(1).u32(1)
    .u32(text.length + 1).bytes(text).done();
  const d = decodeDocText(p);
  check(!d.bad && d.status === 0 && d.dirty === 1 && utf8.decode(d.parts[0]) === '[opnpc1,thistle]\n', 'DOC_TEXT decodes');
}

/* splicesFor round trips. */
function applyAll(text, splices) {
  let bytes = utf8.encode(text);
  for (const s of splices) {
    check(s.before.length + s.after.length <= SPLICE_MAX, 'each splice fits EDITOR_CMD_SPLICE_MAX');
    const head = bytes.subarray(0, s.offset);
    const was = bytes.subarray(s.offset, s.offset + s.before.length);
    assert.deepEqual(Array.from(was), Array.from(s.before), 'the before bytes are where the splice says');
    const out = new Uint8Array(bytes.length - s.before.length + s.after.length);
    out.set(head, 0);
    out.set(s.after, s.offset);
    out.set(bytes.subarray(s.offset + s.before.length), s.offset + s.after.length);
    bytes = out;
    utf8.decode(bytes); /* every intermediate state is whole characters */
  }
  return utf8.decode(bytes);
}
{
  const base = 'line one\n// café 中文 😀\n' + 'x'.repeat(3000) + '\nend\n';
  const cases = [
    [0, 0, 'A'], [5, 8, 'TWO'], [9, 30, ''], [12, 12, 'ééé'],
    [20, 2500, 'short'], [0, base.length, 'yé'.repeat(1500)], [base.length, base.length, '\n// tail\n']
  ];
  for (const [from, to, insert] of cases) {
    const want = base.slice(0, from) + insert + base.slice(to);
    check(applyAll(base, splicesFor(base, from, to, insert)) === want, `splicesFor(${from}, ${to}, ${insert.length} chars)`);
  }
  check(splicesFor(base, 3, 3, 'k').length === 1, 'a keystroke is one splice');
  check(charIndexOfByte('aéb', 3) === 2 && charIndexOfByte('😀z', 4) === 2, 'byte -> UTF-16 index');
}

/* The copy hash: FNV-1a 64 with torirs_maped_links.c's basis, %016llx. */
check(linksFileHash(new Uint8Array(0)) === (1469598103934665603n).toString(16).padStart(16, '0'), 'empty file hash is the basis');
check(linksFileHash(utf8.encode('a')) === ((1469598103934665603n ^ 97n) * 1099511628211n & ((1n << 64n) - 1n)).toString(16).padStart(16, '0'),
  'one byte');

/* REQ_LINKS / FACT_LINKS (torirs_maped_links.h "over the wire"). */
{
  check(REQ.LINKS === 23 && FACT.LINKS === 141 && CAP.LINKS === 16384, 'REQ_LINKS 23, FACT_LINKS 141, CAP_LINKS');
  check(LINKS_OP.PLAN_COPY === 6 && LINKS_OP.MAKE_COPY === 7, 'PLAN_COPY 6, MAKE_COPY 7');
  const official = 'server/scripts/osrs243/skill_cooking/scripts/cooking.rs2';
  const q = encodeLinks({ op: LINKS_OP.MAKE_COPY, file: official });
  const r = new Reader(q);
  check(r.u32() === 7, 'the op first');
  const strings = [r.string(), r.string(), r.string(), r.string(), r.string(), r.string(), r.string()];
  check(strings.slice(0, 6).every((s) => s === '') && strings[6] === official,
    'type, name, category, trigger, feature, quest empty; file the official path');
  check(r.u32() === 0 && r.u32() === 0 && r.u32() === 0 && r.u32() === 0 && r.at === q.length && !r.bad,
    'x, z, level, has_tile, and nothing after');
  const tile = new Reader(encodeLinks({ op: LINKS_OP.TILE, x: 3222, z: -1, level: 2, hasTile: true }));
  tile.u32();
  for (let i = 0; i < 7; i++) { tile.string(); }
  check(tile.u32() === 3222 && (tile.u32() | 0) === -1 && tile.u32() === 2 && tile.u32() === 1, 'i32 fields as u32, has_tile 1');

  /* FACT_HELLO v2 carries the capabilities; v1 has none. */
  check(decodeFactHello(new Writer().u32(2).u32(1).u32(9).u32(CAP.LINKS | 1).done()).capabilities === (CAP.LINKS | 1),
    'FACT_HELLO v2: capabilities');
  check(decodeFactHello(new Writer().u32(1).u32(1).u32(9).done()).capabilities === 0, 'FACT_HELLO v1: none');

  /* What handle_links writes for MAKE_COPY: status, world, why, rows, then
   * the plan: copy status, official, copy, hash, why, i32 line, size_plus,
   * the official file's bytes. */
  const version = 'server/scripts/torirs/skill_cooking/scripts/cooking.rs2';
  const text = utf8.encode('[opheld1,raw_shrimps]\n// café\n');
  const answer = (copyStatus, why, bytes, rows) => {
    const w = new Writer().u32(0).string('torirs').string('').u32(rows ? 1 : 0);
    if (rows) {
      w.string('[opnpc1,cook]').string('opnpc1').string('cook').string(official).u32(12).u32(1).u32(2).u32(1)
        .u32(-1 >>> 0).string('official');
    }
    w.u32(copyStatus).string(official).string(copyStatus === COPY.REFUSED ? '' : version)
      .string('42510cd20a6204c3').string(why).u32(12).u32(bytes ? bytes.length + 1 : 0);
    if (bytes) { w.bytes(bytes); }
    return w.done();
  };
  const ok = decodeFactLinks(LINKS_OP.MAKE_COPY, answer(COPY.OK, '', text, true));
  check(!ok.bad && ok.status === 0 && ok.world === 'torirs' && ok.rows.length === 1, 'FACT_LINKS MAKE_COPY OK decodes');
  check(ok.rows[0].rel === official && ok.rows[0].line === 12 && ok.rows[0].effective === 1 && ok.rows[0].configRank === -1
    && ok.rows[0].note === 'official', 'its row, field for field');
  check(ok.copy.status === COPY.OK && ok.copy.official === official && ok.copy.copy === version
    && ok.copy.hash === '42510cd20a6204c3' && ok.copy.line === 12, 'the plan: official, the world\'s version, hash, line');
  check(utf8.decode(ok.copy.officialText) === '[opheld1,raw_shrimps]\n// café\n', 'the official file\'s bytes');
  const same = decodeFactLinks(LINKS_OP.PLAN_COPY, answer(COPY.OK, '', text, false));
  check(!same.bad && same.copy.copy === version && same.rows.length === 0, 'PLAN_COPY: the same layout');
  const empty = decodeFactLinks(LINKS_OP.MAKE_COPY, answer(COPY.OK, '', new Uint8Array(0), false));
  check(!empty.bad && empty.copy.officialText.length === 0, 'an empty official file is size_plus 1, not "unread"');
  const unread = decodeFactLinks(LINKS_OP.MAKE_COPY, answer(COPY.OK, '', null, false));
  check(!unread.bad && unread.copy.officialText === null, 'size_plus 0: the server could not read it');
  const already = decodeFactLinks(LINKS_OP.MAKE_COPY, answer(COPY.ALREADY, `torirs already has its version of ${official}`, text, false));
  check(!already.bad && already.copy.status === COPY.ALREADY && already.copy.copy === version, 'ALREADY names the world\'s file');
  const refused = decodeFactLinks(LINKS_OP.MAKE_COPY, answer(COPY.REFUSED, 'a .spawn is not a script', null, false));
  check(!refused.bad && refused.copy.status === COPY.REFUSED && refused.copy.why === 'a .spawn is not a script', 'REFUSED says why');
  /* links_server_ensure failed: REFUSED, no world, the why, no rows, no plan. */
  const down = decodeFactLinks(LINKS_OP.MAKE_COPY, new Writer().u32(5).string('').string('no script.packsources').u32(0).done());
  check(!down.bad && down.status === 5 && down.why === 'no script.packsources' && down.copy === undefined, 'the server\'s refusal has no plan');
  const whole = answer(COPY.OK, '', text, false);
  check(decodeFactLinks(LINKS_OP.MAKE_COPY, whole.subarray(0, whole.length - 3)).bad, 'a torn answer is bad');
  const longer = new Uint8Array(whole.length + 1);
  longer.set(whole, 0);
  check(decodeFactLinks(LINKS_OP.MAKE_COPY, longer).bad, 'bytes left over are bad (ToriRSMapEd_ReaderDone)');
}

/* Colour, when the grammars are built. */
const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '../../..');
const wasmDir = process.env.SCRIPT_GRAMMARS_OUT || path.join(repo, 'build/script_grammars');
const grammar = path.join(wasmDir, 'tree-sitter-runescript.wasm');
if (!existsSync(grammar)) {
  console.log(`script_panel_wire_test: SKIP colour: no ${grammar} (make -C src script-grammars)`);
} else {
  const { Parser, Language, Query } = await import('../vendor/web-tree-sitter.js');
  await Parser.init({ locateFile: (n) => path.join(here, '../vendor', n) });
  const lang = await Language.load(readFileSync(grammar));
  const query = new Query(lang, readFileSync(path.join(repo, 'tools/tree-sitter-runescript/queries/highlights.scm'), 'utf8'));
  const parser = new Parser();
  parser.setLanguage(lang);
  const text = '[opnpc1,thistlewick]\nmes("Hello there.");\n';
  let tree = parser.parse(text);
  const caps = query.captures(tree.rootNode).map((c) => `${c.name}:${c.node.text}`);
  check(caps.includes('keyword.function:opnpc1'), `the trigger is keyword.function (${caps.join(' ')})`);
  check(caps.some((c) => c.startsWith('string') && c.includes('Hello there.')), 'the string is a string');
  /* Incremental: insert a comment line at the top. */
  const ins = '// added\n';
  tree.edit({ startIndex: 0, oldEndIndex: 0, newEndIndex: ins.length,
    startPosition: { row: 0, column: 0 }, oldEndPosition: { row: 0, column: 0 }, newEndPosition: { row: 1, column: 0 } });
  const next = ins + text;
  const again = parser.parse(next, tree);
  const fresh = parser.parse(next);
  check(again.rootNode.toString() === fresh.rootNode.toString(), 'an incremental reparse equals a fresh one');
  check(query.captures(again.rootNode).some((c) => c.name === 'comment'), 'the new line is a comment');
}

console.log(`script_panel_wire_test: ${checks} checks passed`);
