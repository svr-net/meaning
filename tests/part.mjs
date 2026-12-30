// A part of a Conforma space as its file holds it (conforma/include/conforma/space_file.hpp), read here by code of its own, so that what
// the engine says of the grammar and the words is checked against their bytes.
//   readPart(bytes) -> [{ name, tags, links: [[label, end]] }], the entries in the order they are kept
const LIES_IN = 128, LINKS_IN = 64, LINKS_OUT = 32, TAGS = 16, BY_NAME = 8, GRADE = 7;

export function readPart(bytes) {
  const data = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.length);
  if (data.toString('latin1', 0, 8) !== 'CFSPACE\0') throw new Error('not a space');
  const settings = 16 + 5, record = settings + data.readUInt32LE(17) + 4;  // a record: its type, its length, its bytes and their checksum
  if (data[record] !== 14) throw new Error('not a part of a space');
  let at = record + 5;
  const dim = data.readUInt32LE(settings);
  const number = () => { let x = 0, by = 1; for (let b = 128; b >= 128; by *= 128) { b = data[at++]; x += (b & 127) * by; } return x; };
  const near = from => { const x = number(); return from + (x % 2 ? -(x + 1) / 2 : x / 2); };
  const each = (n, fn) => Array.from({ length: n }, fn);
  const texts = () => each(number(), () => { const n = number(); at += n; return data.toString('utf8', at - n, at); });
  const names = texts(), things = names.concat(texts()), labels = texts();
  number();  // how many links there are
  const entries = names.map((name, i) => {
    const what = data[at++], grade = what & GRADE;
    if (grade === 4) at += 8;  // a radius
    if (grade === 2 || grade === 3) { each(grade, () => near(i)); at += 8; at += 8 * number(); }
    if (!(what & BY_NAME)) at += 8 * dim;
    if (what & LIES_IN) { let last = i; each(number(), () => { at++; last = near(last); }); }
    const tags = what & TAGS ? each(number(), () => labels[number()]) : [];
    const links = way => what & way ? each(number(), () => { const label = labels[number()]; return [label, things[near(i)]]; }) : [];
    const out = links(LINKS_OUT);
    links(LINKS_IN);
    return { name, tags, links: out };
  });
  if (at !== record + 5 + data.readUInt32LE(record + 1)) throw new Error('a part that does not end where it says');
  return entries;
}
