// Downloads a sample of FineWeb-Edu documents for the e2e test into tests/data/fineweb-edu/*.txt
// Usage: node tests/fetch-fineweb.mjs [count=20]   (needs network access to huggingface.co)
import { mkdirSync, writeFileSync } from 'node:fs';
const count = +(process.argv[2] || 20), dir = new URL('./data/fineweb-edu/', import.meta.url);
mkdirSync(dir, { recursive: true });
const u = `https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=${Math.min(count, 100)}`;
const res = await fetch(u); if (!res.ok) throw new Error(`${u}: ${res.status}`);
const { rows } = await res.json();
rows.forEach(({ row }, i) => writeFileSync(new URL(`doc${String(i).padStart(3, '0')}.txt`, dir), row.text));
console.log(`wrote ${rows.length} documents to tests/data/fineweb-edu`);
