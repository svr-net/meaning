// Browser smoke test against a deployed page: node tests/page-e2e.mjs <url>
import { chromium } from 'playwright';

const url = process.argv[2] || process.env.PAGE_URL;
if (!url) { console.error('usage: page-e2e.mjs <url>'); process.exit(2); }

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
}
