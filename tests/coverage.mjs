// Which lines of the engine its tests run: the counts of programs built by `conforma build --lines` with a compiler that counts
// (the Dockerfile's `coverage` target), read by gcov and put together, as a line runs when any of the programs ran it. From the
// repository's root:
//   node tests/coverage.mjs LEAST OUT DIR...
//
// LEAST is the least percent of the lines, in all, that must run (exit 1 below it); OUT receives coverage.md, the percent of each
// file and the lines nothing ran; each DIR holds the notes and counts (.gcno, .gcda) of one program.
import { execFileSync } from 'node:child_process';
import { readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { basename, join } from 'node:path';

const [least, out, ...dirs] = process.argv.slice(2);
if (dirs.length === 0) {
  console.error('usage: node tests/coverage.mjs LEAST OUT DIR...');
  process.exit(2);
}
const files = new Map();   // of each file of the engine: how often each of its lines ran
for (const dir of dirs) {
  for (const counts of readdirSync(dir).filter((f) => f.endsWith('.gcda'))) {
    const told = execFileSync('gcov', ['--json-format', '--stdout', counts], { cwd: dir, encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], maxBuffer: 1 << 30 });
    for (const part of told.split('\n').filter((l) => l !== '')) {
      for (const f of JSON.parse(part).files) {
        // words.conforma is made by the build, of tables alone
        if (!/src\/engine\/[a-z_]+\.conforma$/.test(f.file) || f.file.endsWith('/words.conforma')) continue;
        const name = basename(f.file);
        if (!files.has(name)) files.set(name, new Map());
        const lines = files.get(name);
        for (const l of f.lines) lines.set(l.line_number, (lines.get(l.line_number) || 0) + l.count);
      }
    }
  }
}
const pct = (ran, of) => (100 * ran / of).toFixed(1) + '%';
let md = '| File | Lines | Run | |\n|---|---:|---:|---:|\n', missing = '', all = 0, ran = 0;
for (const [name, f] of [...files].sort()) {
  const lines = [...f.keys()].sort((a, b) => a - b);
  const not = lines.filter((n) => f.get(n) === 0);
  all += lines.length;
  ran += lines.length - not.length;
  md += `| ${name} | ${lines.length} | ${lines.length - not.length} | ${pct(lines.length - not.length, lines.length)} |\n`;
  const text = readFileSync(join('src/engine', name), 'utf8').split('\n');
  for (const n of not) missing += `${name}:${n}: ${text[n - 1].trim()}\n`;
}
const enough = all > 0 && 100 * ran >= Number(least) * all;
md = `# Test coverage of the engine\n\n${ran} of ${all} lines run (${pct(ran, all || 1)}); at least ${least}% must: **${enough ? 'passed' : 'failed'}**.\n\n` + md;
writeFileSync(join(out, 'coverage.md'), md + (missing ? `\nLines nothing ran:\n\n\`\`\`\n${missing}\`\`\`\n` : ''));
console.log(md);
process.exit(enough ? 0 : 1);
