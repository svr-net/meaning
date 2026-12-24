// The page in a real browser: the site (a directory, served here on a loopback port, or a deployed URL) opened in Chrome
// without a window. Once loaded, the page checks itself: it puts an example into a branch of its own, asks it, and writes "ok"
// in #selfcheck when what follows is in the answer. Then this test uses the page as a reader would: puts its text, asks,
// finds, and puts a FineWeb-Edu sample when the site has one. With EXPECT_BUILD, the footer must name that commit. Then the
// page again with ?math=gpu, where the browser's WebGPU runs the engine's kernels if it has one (EXPECT_WEBGPU=1: it must):
// the page checks itself the same, and an answer is the CPU's.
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
// --enable-unsafe-webgpu: WebGPU, which a browser without a window keeps behind the flag.
const browser = await pw.chromium.launch({ ...(process.env.CHROME ? { executablePath: process.env.CHROME } : { channel: 'chrome' }),
                                           args: ['--enable-unsafe-webgpu'] });
try {
  const page = await browser.newPage();
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  await page.goto(url);
  await page.waitForFunction(() => document.getElementById('selfcheck').textContent !== '', null, { timeout: 60000 }).catch(() => {});
  check('the page checked itself', await page.textContent('#selfcheck') === 'ok', (await page.textContent('#selfcheck')) + ' ' + errors.join('; '));
  check("the engine's version is shown", /^6\./.test(await page.textContent('#version')), await page.textContent('#version'));
  if (process.env.EXPECT_BUILD) {
    const short = process.env.EXPECT_BUILD.slice(0, 7);
    check('the footer names commit ' + short, (await page.textContent('#build')).includes(short), await page.textContent('#build'));
  }
  await page.waitForFunction(() => document.querySelectorAll('#nest circle.sph').length > 0, null, { timeout: 60000 }).catch(() => {});
  const spheres = await page.evaluate(() => document.querySelectorAll('#nest circle.sph').length);
  check('the example space is drawn', spheres >= 5, spheres + ' ' + await page.textContent('#space-pick'));
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('dog ('))?.dispatchEvent(new MouseEvent('click')));
  const picked = await page.textContent('#space-pick');
  check('a sphere picked shows what holds it, by the links', picked.includes('Held by (over): mammal, animal') && /Held by \(over\):[^.]*pet/.test(picked) && picked.includes('poodle'), picked);
  // dog lies in mammal and in pet: drawn inside both circles, where they cross
  const lens = await page.evaluate(() => {
    const c = Object.fromEntries([...document.querySelectorAll('#nest circle.sph')].map(e => [e.textContent.split(' (')[0], { x: +e.getAttribute('cx'), y: +e.getAttribute('cy'), r: +e.getAttribute('r') }]));
    const inside = (a, b) => Math.hypot(a.x - b.x, a.y - b.y) + a.r <= b.r + 0.5;
    return c.dog && c.mammal && c.pet ? [inside(c.dog, c.mammal), inside(c.dog, c.pet), inside(c.pet, c.mammal) || inside(c.mammal, c.pet)].join(' ') : 'missing';
  });
  check('a sphere in two holders is drawn where they cross', lens === 'true true false', lens);
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('pet ('))?.dispatchEvent(new MouseEvent('click')));
  const pet = await page.textContent('#space-pick');
  check('a sphere picked shows what it crosses', /Crosses: [^.]*mammal/.test(pet) && /Crosses: [^.]*animal/.test(pet), pet);
  const press = async (on, button) => {
    await on.evaluate(() => { document.getElementById('out').textContent = ''; });
    await on.click('#' + button);
    await on.waitForFunction(() => document.getElementById('out').textContent !== '' && document.getElementById('status').textContent === '', null, { timeout: 120000 });
    return on.textContent('#out');
  };
  const run = async (button, part) => {
    const out = await press(page, button);
    check(button, out.includes(part), out.slice(0, 400));
    return out;
  };
  await page.fill('#branch', 'page-test');
  await run('put', 'wrote');
  const cpuAsk = await run('ask', 'Marie Curie be born in Warsaw');
  await run('path', 'Poland be located in Europe');
  await run('findings', 'denied, yet follows');
  await run('verify', 'ok: ');
  // the whole branch drawn: only names (and a tree's world), and from one of them on into its own space
  const drawn = () => page.waitForFunction(() => document.getElementById('status').textContent === '' && document.getElementById('space-pick').textContent !== '', null, { timeout: 60000 });
  await page.evaluate(() => { document.getElementById('space-pick').textContent = ''; });
  await page.click('#draw-branch'); await drawn();
  const labels = await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].map(e => e.textContent.split(' (')[0]));
  check('the whole branch is drawn by its names', labels.includes('mammal') && labels.length <= 100 && !labels.includes('group'), labels.join(', '));
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('mammal ('))?.dispatchEvent(new MouseEvent('click')));
  const on = await page.textContent('#space-pick button').catch(() => '');
  await page.click('#space-pick button'); await drawn();
  check('a sphere picked leads on to its own space', on === 'Draw the space of mammal' && /^\d+ (sphere|of the)/.test(await page.textContent('#space-pick')), on);
  const sample = await (await fetch(url.replace(/index\.html.*$/, 'fineweb/rows.json'))).text();
  if (sample.length > 100) await run('fw-rows', 'wrote'); else console.log('skip FineWeb-Edu: no sample in this site');
  check('no error on the page', errors.length === 0, errors.join('; '));

  // The page again in the same browser: the branch saved in IndexedDB is listed at once and answers as before, handed to
  // the engine when it is first asked; the grammar comes from IndexedDB, kept under its SHA-256, not downloaded again.
  const fetched = [];
  page.on('request', r => fetched.push(new URL(r.url()).pathname.replace(/^.*\//, '')));
  const t0 = Date.now();
  await page.reload();
  await page.waitForFunction(() => /^6\./.test(document.getElementById('version').textContent), null, { timeout: 60000 }).catch(() => {});
  console.log('measured: reloaded with a saved branch, the version shown in ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  await page.waitForFunction(() => document.getElementById('selfcheck').textContent !== '', null, { timeout: 60000 }).catch(() => {});
  const listed = await page.evaluate(() => [...document.querySelectorAll('#branches option')].map(o => o.value));
  check('a saved branch is listed after a reload', listed.includes('page-test'), listed.join(' '));
  await page.fill('#branch', 'page-test');
  const again = await press(page, 'ask');
  check('a saved branch answers after a reload as before', again === cpuAsk, again.slice(0, 400));
  check('the grammar is not downloaded again after a reload', fetched.includes('en.grammar.sha256') && !fetched.includes('en.grammar'),
        fetched.filter(f => f.startsWith('en.grammar')).join(' ') || 'neither en.grammar.sha256 nor en.grammar asked for');
  check('no error on the page after a reload', errors.length === 0, errors.join('; '));

  // The same page with the engine's kernels on the gpu chain.
  const gpu = await browser.newPage();
  const gpuErrors = [];
  gpu.on('pageerror', e => gpuErrors.push(e.message));
  await gpu.goto(url.replace(/index\.html.*$/, 'index.html?math=gpu'));
  await gpu.waitForFunction(() => document.getElementById('selfcheck').textContent !== '', null, { timeout: 120000 }).catch(() => {});
  check('math gpu: the page checked itself', await gpu.textContent('#selfcheck') === 'ok', (await gpu.textContent('#selfcheck')) + ' ' + gpuErrors.join('; '));
  const level = (await gpu.textContent('#version-foot')).replace(/^.*math /, '');
  console.log('measured: math gpu ran on ' + level);
  check('math gpu: a level of the gpu chain', /^gpu /.test(level), level);
  if (process.env.EXPECT_WEBGPU === '1') check('math gpu: the browser\'s WebGPU', level.startsWith('gpu (WebGPU'), level);
  await gpu.fill('#branch', 'page-test');
  await press(gpu, 'put');
  const gpuAsk = await press(gpu, 'ask');
  check('math gpu: ask answers as on the CPU', gpuAsk === cpuAsk, gpuAsk.slice(0, 400));
  check('math gpu: no error on the page', gpuErrors.length === 0, gpuErrors.join('; '));
} finally {
  await browser.close();
  if (server) server.close();
}
process.exit(failed);
