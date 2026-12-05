// E2E: documents -> HTTP API -> libgit2 git repo -> store listing. Uses FineWeb-Edu docs from tests/data/fineweb-edu
// (node tests/fetch-fineweb.mjs) plus built-in documents so it also runs offline.
import assert from 'node:assert/strict';
import { existsSync, mkdtempSync, readdirSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { spawnSync } from 'node:child_process';
import { createServer } from '../server.mjs';

if (!existsSync('build/meaning-store')) { console.log('skip e2e: build/meaning-store missing'); process.exit(0); }
const dir = new URL('./data/fineweb-edu/', import.meta.url);
const docs = existsSync(dir) ? readdirSync(dir).filter(f => f.endsWith('.txt')).map(f => [f, readFileSync(new URL(f, dir), 'utf8')]) : [];
console.log(`e2e: ${docs.length} fineweb-edu documents`);
docs.push(['builtin-a', 'Author: Ana Ray\nDate: 2025-03-01\nService Alpha depends on Service Beta. We decided to use Postgres because it is reliable.']);

const repo = mkdtempSync(`${tmpdir()}/meaning-e2e-`);
const server = createServer(repo);
await new Promise(r => server.listen(0, r));
const base = `http://localhost:${server.address().port}`;
const put = (ref, body) => fetch(`${base}/api/put?ref=${encodeURIComponent(ref)}`, { method: 'POST', body }).then(r => r.json());
try {
  assert.equal((await (await fetch(`${base}/api/health`)).json()).store, 'git');
  assert.equal((await fetch(`${base}/api/put`, { method: 'POST', body: 'x' })).status, 400);
  for (const [ref, text] of docs) assert.match((await put(ref, text)).commit, /^[0-9a-f]{40}$/, ref);
  for (const [ref, text] of docs) assert.equal((await put(ref, text)).commit, 'unchanged', ref);
  const revised = docs[docs.length - 1][1] + ' Policy X supersedes Policy Y.';
  assert.match((await put('builtin-a', revised)).commit, /^[0-9a-f]{40}$/);
  const items = await (await fetch(`${base}/api/store`)).json();
  assert.equal(items.length, docs.length);
  assert.equal(items.find(i => i.ref === 'builtin-a').versions.length, 2);
  assert.ok(items.find(i => i.ref === 'builtin-a').latest.relationships.some(x => x.predicate === 'supersedes'));
  assert.ok(items.every(i => i.latest.source.ref === i.ref));
  const log = spawnSync('git', ['-C', repo, 'rev-list', '--count', 'HEAD']).stdout.toString().trim();
  assert.equal(+log, docs.length + 1);
  const html = await (await fetch(`${base}/`)).text(); assert.match(html, /api\/store/);
  console.log(`ok e2e: ${docs.length} documents stored, versioned and listed via git`);
} finally { server.close(); rmSync(repo, { recursive: true }); }
