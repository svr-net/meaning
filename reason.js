// Deterministic reasoning layer over analyzed records (claims, decisions, caveats, entities, relationships).
// Pure JS, no LLM: runs in the browser or Node. Every result carries evidence (source_ref, commit, claim/edge id, provenance).
//
//   const r = createReasoner({ aliases: { 'Checkout Service': ['checkout-svc', 'payment-checkout'] } });
//   r.add(record, { commit, time });          // add one analyzed record (one version of one source)
//   await r.load(store);                      // or load the latest record of every source in a git store
//   r.query({ entity, kind, predicate, from, to })   r.entity(name)   r.diff(oldRec, newRec)
//   r.supersessions()   r.caveatsFor(entity)   r.qualify(factId)   r.conflicts()
//   r.traverse(entity, { predicates, direction, maxDepth })   r.impact(entity)
//   const f = r.fork(); f.add(hypothetical); r.violations(f) / r.merge(f)   // what-if on a branch

// Standard edge predicates, so rules run without an LLM. Maps extractor predicates onto the canonical set.
export const PREDICATES = ['supersedes', 'contradicts', 'depends_on', 'constrained_by', 'invalidates'];
const PRED_ALIAS = { deprecates: 'supersedes', blocks: 'constrained_by', governs: 'constrained_by', replaces: 'supersedes' };
const predicate = p => PRED_ALIAS[p] || p;
const WORD_ALIAS = { svc: 'service', srv: 'service', db: 'database', config: 'configuration' };

// Canonical key: lowercase, split on non-alphanumerics, expand common abbreviations.
const normalize = s => String(s).toLowerCase().split(/[^a-z0-9]+/).filter(Boolean).map(w => WORD_ALIAS[w] || w).join(' ');
const NEG = /\b(not|never|no|cannot|can't|isn't|aren't|won't|doesn't|don't|without)\b/g;
const NUM = /\d+(?:\.\d+)?/g;
const num = s => (s.match(NUM) || []).join(',');
const skeleton = s => normalize(s.replace(NEG, ' ').replace(NUM, '#'));
const negated = s => ((s.toLowerCase().match(NEG) || []).length % 2) === 1;
const time = f => f.time ?? (f.valid_from ? Date.parse(f.valid_from) / 1000 : 0);

export function createReasoner({ aliases = {} } = {}) {
  const canon = new Map(); // normalized alias -> canonical display name
  const learn = (name, alts) => { canon.set(normalize(name), name); for (const a of alts) canon.set(normalize(a), name); };
  for (const [name, alts] of Object.entries(aliases)) learn(name, alts);
  const resolve = name => canon.get(normalize(name)) ?? (canon.set(normalize(name), name), name);

  const state = { facts: [], edges: [], versions: new Map() }; // versions: source_ref -> [{commit,time,record}]

  function add(record, { commit = null, time: t = null } = {}) {
    const ref = record.source.ref, valid_from = record.source.applies || null;
    (state.versions.get(ref) || state.versions.set(ref, []).get(ref)).push({ commit, time: t, record });
    // A newer version of a source replaces that source's earlier facts as "current" but keeps them as history.
    for (const f of state.facts) if (f.source_ref === ref && f.current) f.current = false;
    for (const e of state.edges) if (e.source_ref === ref && e.current) e.current = false;
    for (const kind of ['claim', 'decision', 'caveat']) {
      for (const c of record[kind + 's'] || []) {
        state.facts.push({ id: c.id, kind, text: c.claim, confidence: c.confidence, status: c.status, valid_from: c.valid_from || valid_from,
          entities: [...new Set((c.tags || []).map(resolve))], source_ref: ref, commit, time: t, provenance: c.provenance, current: true });
      }
    }
    for (const r of record.relationships || []) {
      state.edges.push({ id: r.id, subject: resolve(r.subject), predicate: predicate(r.predicate), object: resolve(r.object),
        source_ref: ref, commit, time: t, provenance: r.provenance, current: true });
    }
    return state.facts.length;
  }

  // Load the latest record of each source from a git store (meaning.js openStore).
  async function load(store) {
    const recs = [];
    for await (const rec of store.list()) recs.push(rec);
    for (const rec of recs) {
      let head = null;
      for await (const v of store.log(rec.source.ref)) { head = v; break; }
      add(rec, head ? { commit: head.commit, time: head.time } : {});
    }
  }

  const ev = x => ({ id: x.id, source_ref: x.source_ref, commit: x.commit, provenance: x.provenance });
  const inWindow = (f, from, to) => { const t = time(f); return (from == null || t >= from) && (to == null || t <= to); };

  // Query by entity, kind (claim|decision|caveat), predicate (edges), commit and time range. Current records only unless history:true.
  function query({ entity, kind, predicate: p, commit, from, to, history = false } = {}) {
    const e = entity && resolve(entity);
    const keep = x => (history || x.current) && (!commit || x.commit === commit) && inWindow(x, from, to);
    const facts = p ? [] : state.facts.filter(f => keep(f) && (!kind || f.kind === kind) && (!e || f.entities.includes(e)));
    const edges = (kind && !p) ? [] : state.edges.filter(x => keep(x) && (!p || x.predicate === predicate(p)) && (!e || x.subject === e || x.object === e));
    return { facts, edges };
  }

  // Unified, cross-source profile for one canonical entity.
  function entity(name) {
    const e = resolve(name), { facts, edges } = query({ entity: e });
    return { entity: e, aliases: [...canon].filter(([, v]) => v === e).map(([k]) => k), sources: [...new Set([...facts, ...edges].map(x => x.source_ref))],
      claims: facts.filter(f => f.kind === 'claim'), decisions: facts.filter(f => f.kind === 'decision'), caveats: facts.filter(f => f.kind === 'caveat'), relationships: edges };
  }

  // What changed between two versions of a source record (by atomic id).
  function diff(oldRec, newRec) {
    const flat = r => new Map(['claims', 'decisions', 'caveats'].flatMap(k => (r[k] || []).map(c => [c.id, { kind: k.slice(0, -1), id: c.id, text: c.claim }]))
      .concat((r.relationships || []).map(x => [x.id, { kind: 'relationship', id: x.id, text: `${x.subject} ${x.predicate} ${x.object}` }])));
    const a = flat(oldRec), b = flat(newRec);
    return { added: [...b.values()].filter(x => !a.has(x.id)), removed: [...a.values()].filter(x => !b.has(x.id)),
      unchanged: [...b.values()].filter(x => a.has(x.id)).length };
  }

  // Diff the stored versions of one source: introduced_in tells when a claim first appeared.
  function history(ref) {
    const vs = state.versions.get(ref) || [], out = [];
    vs.forEach((v, i) => out.push({ commit: v.commit, time: v.time, changes: i ? diff(vs[i - 1].record, v.record) : diff({ source: {} }, v.record) }));
    return out;
  }
  function introducedIn(ref, id) { return (state.versions.get(ref) || []).find(v => [...(v.record.claims || []), ...(v.record.decisions || []), ...(v.record.caveats || []), ...(v.record.relationships || [])].some(c => c.id === id)) || null; }

  // Entities replaced by a newer assertion ("X supersedes Y", or deprecated claims), so current state outweighs stale records.
  function supersessions() {
    const out = state.edges.filter(e => e.current && e.predicate === 'supersedes').map(e => ({ newer: e.subject, older: e.object, evidence: ev(e) }));
    const stale = new Set(out.map(s => s.older));
    for (const f of state.facts) if (f.current && f.status === 'deprecated') for (const t of f.entities) stale.add(t);
    return { supersedes: out, stale: [...stale] };
  }

  // Active caveats and constraints that touch an entity.
  function caveatsFor(name) {
    const e = resolve(name);
    return { caveats: state.facts.filter(f => f.current && f.kind === 'caveat' && f.entities.includes(e)),
      constraints: state.edges.filter(x => x.current && x.predicate === 'constrained_by' && (x.subject === e || x.object === e)) };
  }

  // Guardrail: discount a fact's confidence by the caveats on its entities (and stale entities), and say why.
  function qualify(id) {
    const f = state.facts.find(x => x.id === id && x.current);
    if (!f) return null;
    const stale = new Set(supersessions().stale), reasons = [], seen = new Set();
    for (const t of f.entities) {
      for (const c of caveatsFor(t).caveats) if (c.id !== f.id && !seen.has(c.id)) { seen.add(c.id); reasons.push({ type: 'caveat', entity: t, text: c.text, evidence: ev(c) }); }
      for (const c of caveatsFor(t).constraints) if (!seen.has(c.id)) { seen.add(c.id); reasons.push({ type: 'constraint', entity: t, text: `${c.subject} ${c.predicate} ${c.object}`, evidence: ev(c) }); }
      if (stale.has(t)) reasons.push({ type: 'stale', entity: t });
    }
    const confidence = Math.max(0.05, +(f.confidence * Math.pow(0.8, reasons.length)).toFixed(3));
    return { fact: f, confidence, qualified: reasons.length > 0, reasons, evidence: ev(f) };
  }

  // Contradictions: current facts from different sources about the same entity, in overlapping time windows,
  // that say the same thing with different numbers or opposite polarity.
  function conflicts() {
    const cur = state.facts.filter(f => f.current && f.kind !== 'caveat'), out = [];
    for (let i = 0; i < cur.length; i++) for (let j = i + 1; j < cur.length; j++) {
      const a = cur[i], b = cur[j];
      if (a.source_ref === b.source_ref) continue;
      const shared = a.entities.filter(t => b.entities.includes(t));
      if (!shared.length || skeleton(a.text) !== skeleton(b.text)) continue;
      if (a.valid_from && b.valid_from && a.valid_from.slice(0, 4) !== b.valid_from.slice(0, 4)) continue;
      const reason = negated(a.text) !== negated(b.text) ? 'polarity' : num(a.text) !== num(b.text) ? 'value' : null;
      if (reason) out.push({ entities: shared, reason, a: { text: a.text, ...ev(a) }, b: { text: b.text, ...ev(b) } });
    }
    for (const e of state.edges) if (e.current && e.predicate === 'contradicts') out.push({ entities: [e.subject, e.object], reason: 'asserted', a: ev(e), b: null });
    return out;
  }

  // Multi-hop traversal. direction: 'out' (A -> B), 'in' (who points at A), 'both'. Returns reachable entities with evidence-chained paths.
  function traverse(name, { predicates = null, direction = 'out', maxDepth = 3 } = {}) {
    const start = resolve(name), want = predicates && new Set(predicates.map(predicate));
    const edges = state.edges.filter(e => e.current && (!want || want.has(e.predicate)));
    const seen = new Map([[start, []]]), out = [];
    let frontier = [start];
    for (let d = 1; d <= maxDepth && frontier.length; d++) {
      const next = [];
      for (const n of frontier) for (const e of edges) {
        const hops = [];
        if (direction !== 'in' && e.subject === n) hops.push(e.object);
        if (direction !== 'out' && e.object === n) hops.push(e.subject);
        for (const to of hops) if (!seen.has(to)) {
          const path = [...seen.get(n), { from: n, to, predicate: e.predicate, evidence: ev(e) }];
          seen.set(to, path); next.push(to); out.push({ entity: to, depth: d, path });
        }
      }
      frontier = next;
    }
    return out;
  }
  // Everything that (transitively) depends on, or is constrained by, the given entity.
  const impact = (name, opts = {}) => traverse(name, { predicates: ['depends_on', 'constrained_by'], direction: 'in', maxDepth: 5, ...opts });

  // What-if: fork the knowledge, inject hypothetical records, then compare.
  function fork() {
    const f = createReasoner({ aliases: {} });
    for (const [k, v] of canon) f._canon.set(k, v);
    f._load(state.facts.map(x => ({ ...x })), state.edges.map(x => ({ ...x })), new Map([...state.versions].map(([k, v]) => [k, [...v]])));
    return f;
  }
  // Hard violations introduced by a fork: new conflicts, and new dependencies on stale entities.
  function violations(other) {
    const key = c => JSON.stringify([c.reason, c.a.id, c.b && c.b.id]), have = new Set(conflicts().map(key)), out = [];
    for (const c of other.conflicts()) if (!have.has(key(c))) out.push({ type: 'conflict', ...c });
    const stale = new Set(other.supersessions().stale), mine = new Set(edgeKeys());
    for (const e of other._state.edges) if (e.current && e.predicate === 'depends_on' && stale.has(e.object) && !mine.has(e.id + e.source_ref)) out.push({ type: 'depends_on_stale', edge: `${e.subject} depends_on ${e.object}`, evidence: ev(e) });
    return out;
  }
  const edgeKeys = () => state.edges.map(e => e.id + e.source_ref);
  // Merge a fork back only if it introduces no hard violations.
  function merge(other) {
    const v = violations(other);
    if (v.length) return { merged: false, violations: v };
    state.facts = other._state.facts; state.edges = other._state.edges; state.versions = other._state.versions;
    for (const [k, val] of other._canon) canon.set(k, val);
    return { merged: true, violations: [] };
  }

  return { add, load, query, entity, diff, history, introducedIn, supersessions, caveatsFor, qualify, conflicts, traverse, impact, resolve, fork, violations, merge,
    _canon: canon, _state: state, _load(facts, edges, versions) { state.facts = facts; state.edges = edges; state.versions = versions; } };
}
