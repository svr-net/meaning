// The page in a real browser: the site (a directory, served here on a loopback port, or a deployed URL) opened in Chrome
// without a window. Once loaded, the page checks itself: it puts an example into a branch of its own, asks it, and writes "ok"
// in #selfcheck when what follows is in the answer. Then this test uses the page as a reader would: puts its text, asks,
// finds, and puts a FineWeb-Edu sample when the site has one. With EXPECT_BUILD, the footer must name that commit. Then the
// page again with ?math=gpu, where the browser's WebGPU runs the engine's kernels if it has one (EXPECT_WEBGPU=1: it must):
// the page checks itself the same, and an answer is the CPU's. Before that, tandem.html, which replays recorded output: its
// sentences and questions are put to the site's engine, and what it shows must be what the engine says.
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
const release = /RELEASE: String = "([^"]+)"/.exec(await readFile(new URL('../src/engine/program.conforma', import.meta.url), 'utf8'))[1];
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
  check("the engine's version is shown", await page.textContent('#version') === release, await page.textContent('#version'));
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
  // the page opens with a question to the example answered; a kind of question shows what it takes, and no more
  check('a first answer is there', (await page.textContent('#out')).includes('Marie Curie be born in Warsaw') && await page.inputValue('#branch') === 'example', await page.textContent('#out'));
  const takes = {};
  for (const kind of ['ask', 'path', 'impact', 'like', 'findings', 'find']) { await page.click('#' + kind); takes[kind] = await page.evaluate(() => ['name', 'kind', 'name2'].filter(id => document.getElementById(id).offsetParent).join(' ')); }
  check('each kind of question shows what it takes', JSON.stringify(takes) === JSON.stringify({ ask: 'name', path: 'name name2', impact: 'name', like: 'name', findings: '', find: 'name kind name2' }), JSON.stringify(takes));
  await page.waitForFunction(() => document.getElementById('status').textContent === '', null, { timeout: 60000 });
  await page.fill('#branch', 'page-test');
  await page.fill('#name2', 'Warsaw');
  await run('put', 'wrote');
  await run('find', 'Marie Curie be born in Warsaw');   // the fields as the page fills them in
  const cpuAsk = await run('ask', 'Marie Curie be born in Warsaw');
  await page.click('#find');
  await page.fill('#name', '?'); await page.fill('#name2', 'Warsaw');
  await run('go', 'Marie Curie be born in Warsaw');
  await page.fill('#name', 'Marie Curie'); await page.fill('#name2', 'Europe');
  await run('path', 'Poland be located in Europe');
  await run('findings', 'denied, yet follows');
  await run('verify', 'ok: ');
  // the questions beside the example text: a branch of its own, the fields filled in, and an answer
  const asked = async (label, ...parts) => {
    await page.evaluate(() => { document.getElementById('out').textContent = ''; });
    await page.click(`#examples button:text-is("${label}")`);
    await page.waitForFunction(() => document.getElementById('out').textContent !== '' && document.getElementById('status').textContent === '', null, { timeout: 60000 }).catch(() => {});
    const out = await page.textContent('#out');
    check('the question "' + label + '"', parts.every(p => out.includes(p)), out.slice(0, 400));
  };
  await asked('What is toxic?', 'lead be toxic to child', 'toxicity of mercury', 'toxicity = toxic + -ity');
  await asked('Who produces what?', 'Norway produce oil', 'producer = produce + -er');
  await asked('What is a producer?', 'produce + -er', 'production');
  await asked('Is a poodle an animal?', 'mammal');
  await asked('Where was Marie Curie born?', 'Marie Curie be born in Warsaw');
  await asked('Who discovered polonium?', 'Marie Curie discover polonium');   // "She discovered polonium, ..."
  await asked('What joins Marie Curie and Europe?', 'Poland be located in Europe');
  // the index: whatever is typed, its entry and where that is kept; and every part of it counted
  const entry = async press => {
    await page.evaluate(() => { document.getElementById('entry-out').textContent = ''; });
    await press();
    await page.waitForFunction(() => document.getElementById('entry-out').textContent !== '' && document.getElementById('status').textContent === '', null, { timeout: 60000 }).catch(() => {});
    return page.textContent('#entry-out');
  };
  for (const [name, is, kept] of [['MV', 'u:MV\n  is         a link of the grammar', 'Conforma'], ['-ness', '-ness\n  is         a suffix', 'Conforma'],
                                  ['modal', '=modal\n  is         a list or a rule of phrases', 'Conforma'], ['whales', 's:whale\n  is         a stem, a form of one or a name', 'the store'],
                                  ['Marie Curie', 'Marie Curie\n  is         a name of the texts', 'the store'], ['1867', '1867\n  is         a figure of the texts', 'the store']]) {
    const told = await entry(async () => { await page.fill('#entry', name); await page.press('#entry', 'Enter'); });
    check(`the index: "${name}" and where it is kept`, told.includes(is + '\n  kept in    ' + kept + '\n'), told.slice(0, 300));
  }
  const parts = await entry(() => page.click('#count'));
  check('the index: every part of it is counted and found', parts.includes('every one is found through the index'), parts);
  console.log('measured: ' + parts.trim().split('\n').at(-1).replace(/ +/g, ' '));
  await page.fill('#branch', 'page-test');
  // the whole branch drawn: only names (and a tree's world), and from one of them on into its own space
  const drawn = () => page.waitForFunction(() => document.getElementById('status').textContent === '' && !/^Drawing/.test(document.getElementById('space-note').textContent), null, { timeout: 60000 });
  await page.click('#draw-branch'); await drawn();
  check('what was drawn is told beside the buttons', /^Branch page-test: \d+ spheres/.test(await page.textContent('#space-note')), await page.textContent('#space-note'));
  const labels = await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].map(e => e.textContent.split(' (')[0]));
  check('the whole branch is drawn by its names', labels.includes('mammal') && labels.length <= 100 && !labels.includes('group'), labels.join(', '));
  check('and by its kinds of link, a world of their own', labels.includes('be') && labels.includes('located'), labels.join(', '));
  // a kind of link picked shows its wordings, and leads on to the facts that say it
  await page.evaluate(() => { [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('located ('))?.dispatchEvent(new MouseEvent('click')); });
  const said = await page.textContent('#space-pick');
  check('a kind of link picked shows how it is worded', /Wordings in it: [^.]*be located in/.test(said), said);
  await page.evaluate(() => { document.getElementById('out').textContent = ''; [...document.querySelectorAll('#space-pick button')].find(b => b.textContent === 'Find the facts that say be located in')?.click(); });
  await page.waitForFunction(() => document.getElementById('out').textContent !== '' && document.getElementById('status').textContent === '', null, { timeout: 60000 }).catch(() => {});
  check('and leads on to the facts that say it', (await page.textContent('#out')).includes('Warsaw be located in Poland'), (await page.textContent('#out')).slice(0, 300));
  await page.fill('#name', 'Marie Curie'); await page.fill('#kind', 'is born in'); await page.fill('#name2', 'Europe');
  // a small sphere picked is drawn from near by; the names are back with the whole picture
  await page.evaluate(() => [...document.querySelectorAll('#space-pick button')].find(b => b.textContent === 'Show the whole picture')?.click());
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => c.textContent.startsWith('mammal ('))?.dispatchEvent(new MouseEvent('click')));
  const on = await page.textContent('#space-pick button').catch(() => '');
  await page.click('#space-pick button'); await drawn();
  check('a sphere picked leads on to its own space', on === 'Draw the space of mammal' && /^Branch page-test, the space of mammal: \d+ (sphere|of the)/.test(await page.textContent('#space-note')), on);
  // a word of two texts: what one text says follows, what takes both is told apart, and the word is drawn as each text uses it
  await page.fill('#branch', 'two-texts');
  await page.fill('#text', 'A neuron is a cell. A cell is a part.'); await run('put', 'wrote');
  await page.fill('#text', 'A cell is a phone. A phone is a device.'); await run('put', 'wrote');
  await page.fill('#name', 'neuron');
  const neuron = await press(page, 'ask');
  check('what one text says follows, and what takes two is told apart', neuron.includes('  follows\n    neuron be part, by way of cell\n  across texts, if the name in brackets means the same in both\n    neuron be phone, by way of [cell]\n'), neuron);
  await page.click('#draw-branch'); await drawn();
  await page.evaluate(() => [...document.querySelectorAll('#nest circle.sph')].find(c => /^cell in [0-9a-f]{12}:0 \(/.test(c.textContent))?.dispatchEvent(new MouseEvent('click')));
  check('a word is drawn as a text uses it, and leads on to the space of the word', await page.textContent('#space-pick button').catch(() => '') === 'Draw the space of cell', await page.textContent('#space-pick'));
  await page.fill('#branch', 'page-test');
  // a long text is read in workers: the page goes on, and a question is answered before the reading ends
  const own = await page.inputValue('#text');
  await page.fill('#text', Array.from({ length: 160 }, (_, i) => `Chapter ${i}.\n` + own).join('\n'));
  await page.fill('#name', 'Warsaw');
  const meanwhile = await page.evaluate(async () => {
    const el = id => document.getElementById(id), wait = ms => new Promise(ok => setTimeout(ok, ms));
    let last = performance.now(), frozen = 0;
    const beat = setInterval(() => { const n = performance.now(); frozen = Math.max(frozen, n - last); last = n; }, 10);
    const was = el('branch').value;
    el('branch').value = 'long'; el('put').click();
    await wait(50);
    el('branch').value = was; el('out').textContent = ''; el('ask').click();
    while (el('out').textContent === '') await wait(10);
    const reading = el('status').textContent, answer = el('out').textContent;
    while (el('status').textContent !== '') await wait(20);
    clearInterval(beat);
    return { reading, answer, after: el('out').textContent, frozen: Math.round(frozen) };
  });
  check('a question is answered while a text is read', meanwhile.reading.startsWith('reading') && meanwhile.answer.startsWith('ask\nWarsaw'), JSON.stringify(meanwhile).slice(0, 300));
  check('what was read is told above that answer', meanwhile.after.startsWith('put into long') && meanwhile.after.includes(meanwhile.answer), meanwhile.after.slice(0, 200));
  check('the page never stands still for a second while it reads', meanwhile.frozen < 1000, meanwhile.frozen + ' ms');
  await page.fill('#text', own);
  const sample = await (await fetch(url.replace(/index\.html.*$/, 'fineweb/rows.json'))).text();
  if (sample.length > 100) await run('fw-rows', 'wrote'); else console.log('skip FineWeb-Edu: no sample in this site');
  check('no error on the page', errors.length === 0, errors.join('; '));

  // A branch cut into sections, put through the same meaning.js: its files are in IndexedDB, each once, and go with it.
  const cut = await page.evaluate(async () => {
    const { loadMeaning } = await import(new URL('meaning.js', location.href)), m = await loadMeaning();
    const text = Array.from({ length: 400 }, (_, i) => `Town${i} is a town. Town${i} is located in Region${i % 20}. Region${i % 20} is a region.`).join('\n');
    const kept = () => new Promise((ok, no) => {
      const r = indexedDB.open('conforma meaning-core');
      r.onerror = no;
      r.onsuccess = () => {
        const q = r.result.transaction('files').objectStore('files').getAllKeys();
        q.onsuccess = () => { r.result.close(); ok(q.result); };
      };
    });
    const told = await m.put('page-cut', text, { section: 100 });
    const before = await kept();
    await m.put('page-gone', text.replaceAll('Town', 'Village'), { section: 100 });
    const both = (await kept()).length;
    await m.deleteBranch('page-gone');
    return { told, before, both, after: await kept(), ask: await m.ask('page-cut', 'Region3') };
  });
  check('a branch of sections is kept file by file', cut.told.includes(' sections of ') && cut.before.includes('/store/page-cut.meaning') && cut.before.filter(k => /^\/store\/sections\/..\/[0-9a-f]{64}\.(section|index)$/.test(k)).length > 3, cut.told + ' ' + cut.before.join(' '));
  check('its sections go with a branch', cut.both > cut.before.length + 3 && cut.after.join() === cut.before.join(), cut.both + ' ' + cut.after.join(' '));

  // A branch as a release up to 10.0.0 kept it, in a database of its own: the page's next visit has it in the store.
  await page.evaluate(async () => {
    const { loadMeaning } = await import(new URL('meaning.js', location.href)), m = await loadMeaning({ persist: null });
    await m.put('page-old', 'A heron is a bird. A bird is an animal.');
    const file = await m.exportProgram('page-old');
    await new Promise((ok, no) => {
      const r = indexedDB.open('meaning', 3);
      r.onupgradeneeded = () => { for (const s of ['programs', 'sections', 'grammars']) r.result.createObjectStore(s); };
      r.onerror = no;
      r.onsuccess = () => {
        const t = r.result.transaction('programs', 'readwrite');
        t.objectStore('programs').put(file, 'page-old');
        t.oncomplete = () => { r.result.close(); ok(); };
      };
    });
  });

  // The page again in the same browser: the branch saved in IndexedDB is listed at once and answers as before, its file read when
  // it is first asked; the words come from IndexedDB, kept under their SHA-256, not downloaded again.
  const fetched = [];
  page.on('request', r => fetched.push(new URL(r.url()).pathname.replace(/^.*\//, '')));
  const t0 = Date.now();
  await page.reload();
  await page.waitForFunction(v => document.getElementById('version').textContent === v, release, { timeout: 60000 }).catch(() => {});
  console.log('measured: reloaded with a saved branch, the version shown in ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  await page.waitForFunction(() => document.getElementById('selfcheck').textContent !== '', null, { timeout: 60000 }).catch(() => {});
  const listed = await page.evaluate(() => [...document.querySelectorAll('#branches option')].map(o => o.value));
  check('a saved branch is listed after a reload', listed.includes('page-test'), listed.join(' '));
  await page.fill('#branch', 'page-test');
  const again = await press(page, 'ask');
  check('a saved branch answers after a reload as before', again === cpuAsk, again.slice(0, 400));
  await page.fill('#branch', 'page-old');
  await page.fill('#name', 'heron');
  const older = await press(page, 'ask');
  check('a branch kept by an earlier release is carried over', listed.includes('page-old') && older.includes('heron be animal'), listed.join(' ') + ' ' + older.slice(0, 300));
  await page.fill('#branch', 'page-cut');
  await page.fill('#name', 'Region3');
  const sectioned = await press(page, 'ask');
  check('a branch of sections answers after a reload as before', cut.ask.includes('Town3 be located in Region3') && sectioned.includes(cut.ask.trim()), sectioned.slice(0, 400));
  check('the words are not downloaded again after a reload: the store has them', fetched.includes('en.words.sha256') && !fetched.includes('en.words.gz'),
        fetched.filter(f => f.startsWith('en.')).join(' ') || 'no file of the language asked for');
  check('no error on the page after a reload', errors.length === 0, errors.join('; '));

  // The page on a phone, with a finger: what a button of the space does is seen where it is pressed, names are drawn at a size
  // that can be read, and a sphere too small for its name is brought closer.
  const phone = await (await browser.newContext({ viewport: { width: 412, height: 839 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true })).newPage();
  const phoneErrors = [];
  phone.on('pageerror', e => phoneErrors.push(e.message));
  await phone.goto(url);
  await phone.waitForFunction(() => document.querySelectorAll('#nest circle.sph').length > 0 && document.getElementById('status').textContent === '', null, { timeout: 120000 }).catch(() => {});
  const seen = id => phone.evaluate(i => { const r = document.getElementById(i).getBoundingClientRect(); return r.top >= 0 && r.top < innerHeight; }, id);
  const still = () => phone.waitForFunction(() => document.getElementById('status').textContent === '', null, { timeout: 60000 });
  await phone.fill('#branch', 'main');
  await phone.tap('#draw-branch'); await still();
  const empty = await phone.textContent('#space-note');
  check('phone: a branch with nothing in it is told beside the button', /^Branch main has nothing in it yet/.test(empty) && await seen('space-note'), empty);
  await phone.tap('#space-note button'); await still();
  const now = await phone.textContent('#space-note');
  check('phone: the text there is read and drawn at once', /^Branch main: \d+ spheres/.test(now) && await seen('space-note'), now);
  const px = await phone.evaluate(() => Math.min(...[...document.querySelectorAll('#nest text')].map(t => t.getBoundingClientRect().height)));
  check('phone: names are drawn at a size that can be read', px >= 13, px + ' px high');
  const dog = () => phone.evaluate(() => { const c = [...document.querySelectorAll('#nest circle.sph')].find(e => e.textContent.startsWith('dog (')), r = c.getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2, w: r.width, named: [...document.querySelectorAll('#nest text')].some(t => t.textContent === 'dog') }; });
  await phone.locator('#nest').scrollIntoViewIfNeeded();
  const small = await dog();
  await phone.touchscreen.tap(small.x, small.y);
  const large = await dog();
  check('phone: a small sphere tapped is brought closer, with its name', small.w < 60 && large.w > 100 && large.named && /^dog \(/.test(await phone.textContent('#space-pick')),
        JSON.stringify([small, large]) + ' ' + await phone.textContent('#space-pick'));
  await phone.tap('#space-pick button:last-child');
  check('phone: and the whole picture is one tap away', Math.abs((await dog()).w - small.w) < 1, JSON.stringify(await dog()));
  // the menu is the same on the three pages, each marked on its own, and leads to parts that are there
  const menus = [];
  for (const at of ['index', 'tandem', 'codemap']) {
    const text = await (await fetch(url.replace(/index\.html.*$/, at + '.html'))).text(), nav = /<nav class="toc".*?<\/nav>/s.exec(text)[0];
    menus.push([nav.replace(/ aria-current="page"/, '').replace(/index\.html#/g, '#'), (nav.match(/href="[^"]*" aria-current="page"/) || ['none'])[0]].join(' marks '));
  }
  check('one menu on every page', new Set(menus.map(m => m.split(' marks ')[0])).size === 1 && menus[0].endsWith('href="#try" aria-current="page"') === false && menus[1].endsWith('href="tandem.html" aria-current="page"') && menus[2].endsWith('href="codemap.html" aria-current="page"'), menus.join('\n'));
  check('and its parts are on the page', await phone.evaluate(() => [...document.querySelectorAll('nav.toc a[href^="#"]')].length === 3 && [...document.querySelectorAll('nav.toc a[href^="#"]')].every(a => document.getElementById(a.hash.slice(1)))), '');
  check('phone: the page is no wider than the screen', await phone.evaluate(() => document.documentElement.scrollWidth <= innerWidth), '');
  check('phone: no error on the page', phoneErrors.length === 0, phoneErrors.join('; '));
  await phone.close();

  // The drawing of the whole index: its facts, its entries and the sizes of its files are what the engine gives now.
  const whole = await page.evaluate(async () => {
    const svg = document.querySelector('.whole svg'), m = await (await import('./meaning.js')).loadMeaning({ persist: '' });
    await m.put('whole', svg.dataset.text);
    const mb = async name => ((await new Response((await fetch(name)).body.pipeThrough(new DecompressionStream('gzip'))).arrayBuffer()).byteLength / 1e6).toFixed(2) + ' MB';
    return { facts: [...svg.querySelectorAll('[data-fact]')].map(f => f.dataset.fact).sort().join('; '), read: (await m.facts('whole')).trim().split('\n').map(l => l.split('\t')[0]).sort().join('; '),
             entries: [svg.dataset.entries, /^entries\t(\d+)/m.exec(await m.space('whole'))[1]], bytes: [+svg.dataset.bytes, (await m.exportProgram('whole')).length],
             drawn: svg.textContent, sizes: [await mb('en.grammar.gz'), await mb('en.words.gz')], words: (await (await fetch('en.words.sha256')).text()).slice(0, 8) };
  });
  check('the whole index: the facts drawn are those the engine reads', whole.facts === whole.read, 'drawn ' + whole.facts + ', read ' + whole.read);
  check('the whole index: its entries', whole.entries[0] === whole.entries[1] && whole.drawn.includes('524 entries') && whole.drawn.includes('110,763 entries'), whole.entries.join(', '));
  check('the whole index: the sizes of the files', whole.bytes[0] === whole.bytes[1] && whole.drawn.includes(whole.bytes[1] + ' bytes') && whole.sizes.every(s => whole.drawn.includes(s)) && whole.drawn.includes(whole.words), JSON.stringify([whole.bytes, whole.sizes]));

  // Meaning and Conforma in tandem: the facts, the answers and the file's size it shows are what the engine gives now.
  const tandem = await browser.newPage({ viewport: { width: 380, height: 800 } });
  const tandemErrors = [];
  tandem.on('pageerror', e => tandemErrors.push(e.message));
  await tandem.goto(url.replace(/index\.html/, 'tandem.html'));
  const shown = await tandem.evaluate(() => {
    const each = (id, read) => [...document.querySelectorAll('#' + id + ' button')].map(b => { b.click(); return { asked: b.textContent, ...read() }; });
    const said = p => [...p.childNodes].filter(n => n.nodeName !== 'SMALL').map(n => n.textContent).join('') + ' @' + /at byte (\d+)/.exec(p.textContent)[1];
    return { sentences: each('sentences', () => ({ facts: [...document.querySelectorAll('#facts .fact')].map(said), links: document.querySelectorAll('#links path').length })),
             questions: each('questions', () => ({ answer: document.getElementById('answer').textContent, drawn: document.querySelectorAll('#drawn circle').length })),
             bytes: +/The file is (\d+) bytes/.exec(document.body.textContent)[1], wide: document.documentElement.scrollWidth > innerWidth };
  });
  const given = await tandem.evaluate(async ({ text, questions }) => {
    const m = await (await import('./meaning.js')).loadMeaning({ persist: null });
    await m.put('tandem', text);
    const answers = [];
    for (const q of questions) {
      const [verb, a, ...rest] = q.split(' ');
      answers.push(verb === 'find' ? await m.find('tandem', a, rest.join(' '), '') : verb === 'ask' ? await m.ask('tandem', a) : await m.path('tandem', a, rest[0]));
    }
    return { facts: await m.facts('tandem'), answers, bytes: (await m.exportProgram('tandem')).length };
  }, { text: shown.sentences.map(s => s.asked).join(' '), questions: shown.questions.map(q => q.asked) });
  const facts = given.facts.trim().split('\n').map(l => l.replace(/\t[0-9a-f]+:(\d+)$/, ' @$1')).sort().join('; ');
  const told = shown.sentences.flatMap(s => s.facts).sort().join('; ');
  check('tandem: the facts shown are those the engine reads', told === facts, 'shown ' + told + ', read ' + facts);
  const plain = s => s.replace(/\t[0-9a-f]+:\d+/g, '').replace(/\s+/g, ' ').trim();
  shown.questions.forEach((q, i) => check('tandem: ' + q.asked + ' is answered as shown', plain(q.answer) === plain(given.answers[i]), 'shown ' + plain(q.answer) + ', answered ' + plain(given.answers[i])));
  check("tandem: the file's size is the one shown", shown.bytes === given.bytes, shown.bytes + ', ' + given.bytes);
  check('tandem: every sentence and question is drawn', shown.sentences.length === 4 && shown.questions.length === 3 && shown.sentences.every(s => s.links > 3) && shown.questions.every(q => q.drawn > 4), JSON.stringify(shown));
  check('tandem: no wider than a phone, no error on the page', !shown.wide && tandemErrors.length === 0, tandemErrors.join('; '));
  await tandem.close();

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
