// Browser smoke test of the page: node tests/page-e2e.mjs <url | site directory>
// Given a directory (a local build such as the Docker "site" output), it serves that directory
// on a loopback port first, so a PR can test its own build before anything is deployed.
import { chromium } from 'playwright';
import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { extname, join, resolve, sep } from 'node:path';

const target = process.argv[2] || process.env.PAGE_URL;
if (!target) { console.error('usage: page-e2e.mjs <url | site directory>'); process.exit(2); }

// Explicit types: module scripts and streaming wasm compilation refuse a wrong Content-Type.
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.mjs': 'text/javascript',
  '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css', '.txt': 'text/plain; charset=utf-8' };

async function serve(dir) {
  const root = resolve(dir);
  const server = createServer(async (req, res) => {
    try {
      let file = join(root, decodeURIComponent(new URL(req.url, 'http://localhost').pathname));
      if (file !== root && !file.startsWith(root + sep)) throw new Error('outside the site');
      if ((await stat(file)).isDirectory()) file = join(file, 'index.html');
      const body = await readFile(file);
      res.writeHead(200, { 'content-type': TYPES[extname(file)] || 'application/octet-stream' });
      res.end(body);
    } catch {
      res.writeHead(404);
      res.end();
    }
  });
  await new Promise(done => server.listen(0, '127.0.0.1', done));
  return server;
}

const isDir = !/^https?:\/\//.test(target) && (await stat(target).catch(() => null))?.isDirectory();
const server = isDir ? await serve(target) : null;
const url = server ? `http://127.0.0.1:${server.address().port}/` : target;

const browser = await chromium.launch();
const page = await browser.newPage();
const errors = [];
page.on('pageerror', e => errors.push(e.message));
try {
  await page.goto(url, { waitUntil: 'load' });
  await page.waitForFunction(() => /^(WebAssembly ready|Error)/.test(document.getElementById('status').textContent), null, { timeout: 60000 });
  const status = await page.textContent('#status');
  if (status !== 'WebAssembly ready.') throw new Error('page status: ' + status);

  await page.fill('#ref', 'e2e-note');
  await page.fill('#src', 'We decided to use Postgres. However, this is unverified.');
  await page.click('#run');
  await page.waitForFunction(() => document.getElementById('out').textContent.trim().length > 0, null, { timeout: 30000 });
  // Editing after Extract must not store text whose analysis was never shown (or reason over the old analysis).
  await page.fill('#src', 'We decided to use Postgres. However, this is unverified. Billing App depends on Ledger DB.');
  if (!(await page.isDisabled('#save'))) throw new Error('Store stayed enabled after the source was edited');
  await page.click('#run');
  await page.click('#save');
  await page.waitForFunction(() => /^Committed/.test(document.getElementById('status').textContent), null, { timeout: 30000 });
  if (errors.length) throw new Error('page errors: ' + errors.join('; '));
  console.log('page e2e passed');
} finally {
  await browser.close();
  server?.close();
}
