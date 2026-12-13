// The extension's direct repack route (maped_client.js), checked with node
// alone. Two parts:
//
//   node test_maped_client.js                 the decoders, against frames
//                                             built here (no server)
//   node test_maped_client.js <maped port> [everything]
//                                             also a real Submit with origin
//                                             debugger on a running editor
//                                             session (its session.json's
//                                             ports.maped); prints the
//                                             outcome, exits 0 when it is
//                                             applied or nothingToDo
'use strict';

const client = require('./maped_client');

let failed = 0;
function check(ok, what) {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${what}`);
  if (!ok) failed++;
}

function str(text) {
  const bytes = Buffer.from(text, 'utf8');
  const out = Buffer.alloc(4 + bytes.length);
  out.writeUInt32LE(bytes.length, 0);
  bytes.copy(out, 4);
  return out;
}

{
  const words = [7, 1234, 1, 1, 0, 4, 3, 0, 9, 1500, 1200, 0];
  const head = Buffer.alloc(4 * words.length);
  words.forEach((w, i) => head.writeUInt32LE(w, 4 * i));
  const rows = Buffer.alloc(4);
  rows.writeUInt32LE(2, 0);
  const body = Buffer.concat([head, str('the compile failed'), rows,
    str('server/scripts/torirs/a/scripts/a.rs2:12: unknown proc ~x'), str('a warning line')]);
  const job = client.decodeSubmit(body);
  check(job && job.id === 7 && job.nonce === 1234 && job.state === 4 && job.outcome === 3 && job.generation === 9,
    'FACT_SUBMIT decodes its words');
  check(job && job.message === 'the compile failed' && job.rows.length === 2, 'and its message and rows');
  const diags = client.diagnosticsOf(job.rows);
  check(diags.length === 1 && diags[0].line === 12 && diags[0].file.endsWith('a.rs2'),
    'file:line rows become diagnostics; other rows are not');
  check(client.decodeSubmit(body.slice(0, 20)) === null, 'a short frame is not a job');
}

async function live(port, everything) {
  const lines = [];
  try {
    const repack = await client.submitForDebugger({ port, everything, onLine: (l) => lines.push(l), timeoutMs: 20 * 60 * 1000 });
    console.log(JSON.stringify(repack));
    check(repack.outcome === 'applied' || repack.outcome === 'nothingToDo',
      `a Submit from the debugger on 127.0.0.1:${port} ended ${repack.outcome} (job ${repack.job}, generation ${repack.generation})`);
    check(/from the debugger/.test(repack.queued || ''), `the editor queued it as the debugger's ("${repack.queued}")`);
  } catch (err) {
    check(false, `the editor server answered: ${err.message}`);
  }
  check((await client.reachable('127.0.0.1', port)) === true, 'reachable() finds the editor server');
}

(async () => {
  if (process.argv[2]) await live(Number(process.argv[2]), process.argv[3] === 'everything');
  console.log(`test_maped_client: ${failed ? `${failed} failed` : 'all passed'}`);
  process.exit(failed ? 1 : 0);
})();
