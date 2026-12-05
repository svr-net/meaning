// Dependency-free server: serves the static site and exposes the libgit2 git store (build/meaning-store) as an HTTP API.
// Run: make store && node server.mjs [port] [repo-dir]   (env MEANING_REPO also sets the repo dir)
import http from 'node:http';
import { readFile } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import { extname, join, normalize } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = fileURLToPath(new URL('.', import.meta.url));
const BIN = join(ROOT, 'build', 'meaning-store');
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm' };
const STATIC = new Set(['/index.html', '/meaning.js', '/meaning.wasm']);

export function createServer(repo) {
  const git = (args, input = '') => {
    const r = spawnSync(BIN, [repo, ...args], { input, maxBuffer: 1 << 28 });
    return { ok: r.status === 0, out: r.stdout.toString(), err: r.stderr.toString() };
  };
  const json = (res, code, body) => { res.writeHead(code, { 'content-type': 'application/json' }); res.end(JSON.stringify(body)); };
  return http.createServer(async (req, res) => {
    const url = new URL(req.url, 'http://x');
    try {
      if (url.pathname === '/api/health') return json(res, 200, { store: 'git' });
      if (url.pathname === '/api/put' && req.method === 'POST') {
        const chunks = []; for await (const c of req) chunks.push(c);
        const ref = url.searchParams.get('ref') || '';
        if (!ref) return json(res, 400, { error: 'ref required' });
        const r = git(['put', ref], Buffer.concat(chunks));
        return r.ok ? json(res, 200, { commit: r.out.trim() }) : json(res, 500, { error: r.err });
      }
      if (url.pathname === '/api/store') {
        const items = git(['list']).out.split('\n').filter(Boolean).map(l => {
          const latest = JSON.parse(l), versions = git(['log', latest.source.ref]).out.split('\n').filter(Boolean)
            .map(x => { const [commit, time] = x.split(' '); return { commit, time: +time }; });
          return { ref: latest.source.ref, versions, latest };
        });
        return json(res, 200, items);
      }
      const p = url.pathname === '/' ? '/index.html' : url.pathname;
      if (!STATIC.has(normalize(p))) return json(res, 404, { error: 'not found' });
      res.writeHead(200, { 'content-type': TYPES[extname(p)] }); res.end(await readFile(join(ROOT, p)));
    } catch (e) { json(res, 500, { error: String(e.message) }); }
  });
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const port = +(process.argv[2] || 8080), repo = process.argv[3] || process.env.MEANING_REPO || join(ROOT, 'store-repo');
  createServer(repo).listen(port, () => console.log(`meaning on http://localhost:${port} (git store: ${repo})`));
}
