// Downloads a sample of FineWeb-Edu documents into tests/data/fineweb-edu/*.txt plus an index.json listing them.
// Usage: [HF_TOKEN=hf_...] node tests/fetch-fineweb.mjs [count=20]   (needs network access to huggingface.co)
// HF_TOKEN is only sent to huggingface.co as a bearer token; it is never written to disk or the site.
import { mkdirSync, writeFileSync } from 'node:fs';
const count = +(process.argv[2] || 20), dir = new URL('./data/fineweb-edu/', import.meta.url);
mkdirSync(dir, { recursive: true });
const u = `https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=${Math.min(count, 100)}`;
const token = (process.env.HF_TOKEN || '').trim();
const res = await fetch(u, token ? { headers: { Authorization: `Bearer ${token}` } } : {});
if (!res.ok) throw new Error(`${u}: ${res.status}`);
const { rows } = await res.json();
const index = rows.map(({ row }, i) => {
  const file = `doc${String(i).padStart(3, '0')}.txt`;
  writeFileSync(new URL(file, dir), row.text);
  return { file, id: row.id, url: row.url, score: row.score, bytes: Buffer.byteLength(row.text), title: row.text.replace(/\s+/g, ' ').trim().slice(0, 100) };
});
writeFileSync(new URL('index.json', dir), JSON.stringify(index));
console.log(`wrote ${rows.length} documents to tests/data/fineweb-edu${token ? ' (authenticated)' : ''}`);
