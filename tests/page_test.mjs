// The page in a real browser: the site (a directory, served here on a loopback port, or a deployed URL) opened in Chrome
// without a window. Once loaded, the page checks itself: it puts an example into a branch of its own, asks it, and writes "ok"
// in #selfcheck when what follows is in the answer. Then this test uses the page as a reader would: puts its text, asks,
// finds, and puts a FineWeb-Edu sample when the site has one. With EXPECT_BUILD, the footer must name that commit.
//   node tests/page_test.mjs SITE_DIR|URL      (playwright-core; CHROME: the browser's path, else the installed Chrome)
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { extname, join, resolve } from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
let pw;
try { pw = require('playwright-core'); } catch { pw = require('playwright'); }
const target = process.argv[2];
if (!target) { console.error('usage: node tests/page_test.mjs SITE_DIR|URL'); process.exit(2); }
let url = target, server;
if (!/^https?:/.test(target)) {
  const root = resolve(target), types = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.json': 'application/json' };
  server = createServer(async (req, res) => {
    try {
      const path = join(root, decodeURIComponent(new URL(req.url, 'http://x').pathname).replace(/^\/$/, '/index.html'));
      if (!path.startsWith(root)) throw new Error('outside');
      const body = await readFile(path);
      res.writeHead(200, { 'content-type': types[extname(path)] || 'application/octet-stream', 'content-length': body.length });
      res.end(body);
    } catch { res.writeHead(404); res.end(); }
  });
  await new Promise(ok => server.listen(0, '127.0.0.1', ok));
  url = `http://127.0.0.1:${server.address().port}/index.html`;
}
let failed = 0;
const check = (what, ok, why = '') => { console.log((ok ? 'ok ' : 'FAIL ') + what + (ok ? '' : ': ' + why)); if (!ok) failed = 1; };
const browser = await pw.chromium.launch(process.env.CHROME ? { executablePath: process.env.CHROME } : { channel: 'chrome' });
try {
  const page = await browser.newPage();
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('selfcheck').textContent !== '', null, { timeout: 60000 }).catch(() => {});
  check('the page checked itself', await page.textContent('#selfcheck') === 'ok', (await page.textContent('#selfcheck')) + ' ' + errors.join('; '));
  check("the engine's version is shown", /^4\./.test(await page.textContent('#version')), await page.textContent('#version'));
  if (process.env.EXPECT_BUILD) {
    const short = process.env.EXPECT_BUILD.slice(0, 7);
    check('the footer names commit ' + short, (await page.textContent('#build')).includes(short), await page.textContent('#build'));
  }
  await page.waitForFunction(() => document.querySelectorAll('#nest circle.sph').length > 0, null, { timeout: 60000 }).catch(() => {});
  const spheres = await page.evaluate(() => document.querySelectorAll('#nest circle.sph').length);
  check('the example space is drawn', spheres >= 5, spheres + ' ' + await page.textContent('#space-pick'));
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('dog ('))?.dispatchEvent(new MouseEvent('click')));
  const picked = await page.textContent('#space-pick');
  check('a sphere picked shows what holds it, by the links', picked.includes('Held by (over): mammal, animal') && picked.includes('poodle'), picked);
  const run = async (button, part) => {
    await page.evaluate(() => { document.getElementById('out').textContent = ''; });
    await page.click('#' + button);
    await page.waitForFunction(() => document.getElementById('out').textContent !== '' && document.getElementById('status').textContent === '', null, { timeout: 60000 });
    const out = await page.textContent('#out');
    check(button, out.includes(part), out.slice(0, 400));
  };
  await page.fill('#branch', 'page-test');
  await run('put', 'wrote');
  await run('ask', 'Marie Curie born_in Poland');
  await run('path', 'Poland located_in Europe');
  await run('findings', 'placed apart');
  await run('verify', 'ok: ');
  const sample = await (await fetch(url.replace(/index\.html.*$/, 'fineweb/rows.json'))).text();
  if (sample.length > 100) await run('fw-rows', 'wrote'); else console.log('skip FineWeb-Edu: no sample in this site');
  check('no error on the page', errors.length === 0, errors.join('; '));
} finally {
  await browser.close();
  if (server) server.close();
}
process.exit(failed);
