// Golden set: questions over the demo sources with hand-checked answers, and the checker that compares an answer with them.
// Shared by tests/golden.mjs (native and wasm reasoners) and the page's "Golden set" panel, which runs it in a fresh module.
//
// Every expected value below was worked out by hand from the sources, not copied from the reasoner's output: when an answer
// and its golden answer disagree, one of them is wrong, and the case's `why` says what the golden answer rests on.
//
// A case runs one op (`run`: an analyzer call or a reasoning op with its arguments) and checks parts of its answer. Each check
// picks a value from the answer (`get`) and compares it with the golden value in one of these ways:
//   same: the same members, in any order       has: contains each of these (members of a list, or words of a text)
//   none: contains none of these               eq: exactly this value       near: this number, to within 0.001
//   lt: a number below this one

// The demo knowledge base: small engineering notes, committed in this order (demo/arch twice). The page's "Load demo sources"
// stores exactly these.
export const SOURCES = [
  ['demo/arch', 'Date: 2025-01-10\nCheckout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Reporting Job depends on Ledger DB. ' +
    'Latency of Checkout Service is 200 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service.\n'],
  ['demo/ops', 'Date: 2025-02-10\nLatency of Checkout Svc is 450 ms. However, the Metrics Pipeline baseline is skewed. Ledger DB blocks Archive Job. Error rate of Payment Gateway is 2% in EU. ' +
    'Uptime of Ledger DB was 99% in Q3 2024.\n'],
  ['demo/sre', 'Date: 2025-02-12\nError rate of Payment Gateway is 5% in US. Error rate of Payment Gateway is 3%. Report Tool depends on Legacy Billing. We decided to keep Legacy Billing for refunds.\n'],
  ['demo/plan', 'Date: 2025-03-01\nPayment Gateway supersedes Legacy Billing. We will migrate Ledger DB in Q3. Checkout Service must not exceed 300 ms. Team Alpha owns Checkout Service.\n'],
  ['demo/arch', 'Date: 2025-04-01\nCheckout Service depends on Payment Gateway. Payment Gateway reportedly depends on Ledger DB. Ledger DB depends on Checkout Service. ' +
    'Latency of Checkout Service is now 250 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service.\n'],
  ['demo/org', 'Date: 2025-05-01\nTeam Beta owns Checkout Service.\n'],
  ['demo/cache', 'Date: 2025-05-20\nDo not cache past 15 minutes. Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Security (Priya) flagged a PCI-DSS rule. ' +
    'Archive Job depends on Payment Gateway. Ledger DB no longer blocks Archive Job.\n'],
  ['demo/review', 'Date: 2025-06-02\nWe will set the cache TTL to 30 minutes for Checkout Service. The proposal was approved by Priya. Checkout Service does not use Redis on iOS clients. ' +
    'Archive Job does not depend on Payment Gateway.\n'],
  ['demo/slo', 'Date: 2025-06-05\nAvailability of Ledger DB must be at least 99.9%. Availability of Ledger DB was 99.5% in H1 2025. Report Tool is deprecated. ' +
    'Load Test Report contradicts Metrics Pipeline.\n']];

// The golden set commits each version as c1..c9, at midnight (UTC) of its Date line.
export const COMMITS = SOURCES.map((_, i) => `c${i + 1}`);
const day = text => String(Date.parse(text.match(/^Date: (\S+)/)[1] + 'T00:00:00Z') / 1000);
export const INGEST = SOURCES.map(([ref, text], i) => ['ingest', ref, COMMITS[i], day(text), text]);

// A statement's id: hash() of src/meaning.cpp over "<source ref>|<statement>" (FNV-1a 64 with the offset basis written there,
// 1469598103934665603), so a case can name a statement.
export function statementId(ref, text) {
  let h = 1469598103934665603n;
  for (const b of new TextEncoder().encode(`${ref}|${text}`)) h = BigInt.asUintN(64, (h ^ BigInt(b)) * 0x100000001b3n);
  return h.toString(16).padStart(16, '0');
}

const stmts = r => [...r.claims, ...r.decisions, ...r.caveats];
const first = r => stmts(r)[0];
const ents = r => r.entities.map(e => `${e.id} (${e.type})`);
const rels = r => r.relationships.map(x => `${x.subject_id} ${x.predicate} ${x.object_id}` + (x.polarity === 'negative' ? ` (${x.negation})` : ''));
const qty = q => [q.value, q.unit, q.comparator, q.base_value, q.base_unit, q.about ?? null];
const texts = xs => xs.map(x => x.text);
const edge = e => `${e.subject} ${e.predicate} ${e.object}` + (e.polarity === 'negative' ? ` (${e.negation})` : '');
const pair = c => c.b ? `${c.reason}, ${c.type}: ${c.a.text} | ${c.b.text}` : `${c.reason}: ${c.entities.join(' contradicts ')}`;
const overrides = h => `${h.kind}: ` + (h.kind === 'explicit' ? `${h.newer} supersedes ${h.older}` : h.kind === 'update' ? `${h.older.text} -> ${h.newer.text}` :
  h.kind === 'retraction' ? h.relation : `${h.delta.from} -> ${h.delta.to}`);
const ARCH2 = 'Latency of Checkout Service is now 250 ms.';

export const CASES = [
  // ---- Extraction: what the analyzer reads from one sentence ----
  { id: 'x-bound', group: 'Extraction', q: 'Latency of Checkout Service must not exceed 300 ms.', run: ['analyze', 'Latency of Checkout Service must not exceed 300 ms.'],
    why: 'A bound is a rule with a comparator ("must not exceed" is at most), in the base unit (0.3 s); its "not" is part of the bound, not a denial.',
    checks: [{ what: 'modality', get: r => first(r).modality, eq: 'rule' }, { what: 'polarity', get: r => first(r).polarity, eq: 'positive' },
      { what: 'quantity [value, unit, comparator, base value, base unit, about]', get: r => qty(first(r).quantities[0]), eq: [300, 'ms', '<=', 0.3, 's', 'latency'] },
      { what: 'entities', get: ents, same: ['checkout-service (service)'] }] },
  { id: 'x-denial', group: 'Extraction', q: 'Archive Job does not depend on Payment Gateway.', run: ['analyze', 'Archive Job does not depend on Payment Gateway.'],
    why: 'A denial keeps the relation as a triple with negative polarity, from the verb\'s base form after "does not".',
    checks: [{ what: 'relations', get: rels, eq: ['archive-job depends_on payment-gateway (not)'] }, { what: 'polarity', get: r => first(r).polarity, eq: 'negative' }] },
  { id: 'x-no-longer', group: 'Extraction', q: 'Ledger DB no longer blocks Archive Job.', run: ['analyze', 'Ledger DB no longer blocks Archive Job.'],
    why: '"No longer" is its own negation: it retracts what was true before rather than denying it outright.',
    checks: [{ what: 'relations', get: rels, eq: ['ledger-database blocks archive-job (no_longer)'] }] },
  { id: 'x-passive', group: 'Extraction', q: 'Checkout Service is blocked by Fraud Check.', run: ['analyze', 'Checkout Service is blocked by Fraud Check.'],
    why: 'A passive verb gives the same triple as the active one (Fraud Check blocks Checkout Service), marked as reversed in the text.',
    checks: [{ what: 'relations', get: rels, eq: ['fraud-check blocks checkout-service'] }, { what: 'direction', get: r => r.relationships[0].direction, eq: 'reverse' }] },
  { id: 'x-hedge', group: 'Extraction', q: 'Payment Gateway reportedly depends on Ledger DB.', run: ['analyze', 'Payment Gateway reportedly depends on Ledger DB.'],
    why: '"Reportedly" hedges: the dependency is kept at strength 0.6 and the statement is less certain than a plain one (0.8).',
    checks: [{ what: 'relation strength', get: r => r.relationships[0].weight, eq: 0.6 }, { what: 'statement confidence', get: r => first(r).confidence, lt: 0.8 }] },
  { id: 'x-decision', group: 'Extraction', q: 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.',
    run: ['analyze', 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.'],
    why: 'A "Decision:" line is decided; whoever "is shipping" it owns it; "10-minute" before "cache" is a 600 s TTL.',
    checks: [{ what: 'modality', get: r => first(r).modality, eq: 'decided' }, { what: 'actors', get: r => first(r).actors.map(a => `${a.name} (${a.role})`), eq: ['Marcus (owner)'] },
      { what: 'quantity [value, unit, comparator, base value, base unit, about]', get: r => qty(first(r).quantities[0]), eq: [10, 'min', '=', 600, 's', 'ttl'] }] },
  { id: 'x-team-standard', group: 'Extraction', q: 'Security (Priya) flagged a PCI-DSS rule.', run: ['analyze', 'Security (Priya) flagged a PCI-DSS rule.'],
    why: 'The name in parentheses is the person who flagged it, the name before them their team; PCI-DSS is the standard PCI DSS.',
    checks: [{ what: 'actors', get: r => first(r).actors.map(a => `${a.name} (${a.role}, team ${a.team})`), eq: ['Priya (flagged_by, team Security)'] },
      { what: 'standards', get: r => first(r).standards, eq: ['PCI DSS'] }, { what: 'entities', get: ents, same: ['pci-dss (standard)', 'priya (person)', 'security (team)'] }] },
  { id: 'x-client', group: 'Extraction', q: 'Checkout Service does not use Redis on iOS clients.', run: ['analyze', 'Checkout Service does not use Redis on iOS clients.'],
    why: 'iOS is a client platform: scope, not an entity; the relation is denied.',
    checks: [{ what: 'scope', get: r => first(r).scope, eq: { client: 'iOS' } }, { what: 'relations', get: rels, eq: ['checkout-service uses redis (not)'] }] },
  { id: 'x-region', group: 'Extraction', q: 'Error rate of Payment Gateway is 2% in EU.', run: ['analyze', 'Error rate of Payment Gateway is 2% in EU.'],
    why: 'EU is a region (scope, not an entity) and the figure measures the error rate.',
    checks: [{ what: 'scope', get: r => first(r).scope, eq: { region: 'EU' } },
      { what: 'quantity [value, unit, comparator, base value, base unit, about]', get: r => qty(first(r).quantities[0]), eq: [2, '%', '=', 2, '%', 'error_rate'] },
      { what: 'entities', get: ents, same: ['payment-gateway (service)'] }] },
  { id: 'x-variants', group: 'Extraction', q: 'Checkout Svc calls Auth API. checkout-service is slow. Checkout Service v2.4 shipped.',
    run: ['analyze', 'Checkout Svc calls Auth API. checkout-service is slow. Checkout Service v2.4 shipped.'],
    why: 'An abbreviation, an identifier and a versioned name are one entity; the version is kept apart.',
    checks: [{ what: 'entities', get: ents, same: ['auth-api (api)', 'checkout-service (service)'] },
      { what: 'versions of checkout-service', get: r => r.entities.find(e => e.id === 'checkout-service').versions, eq: ['v2.4'] },
      { what: 'first entity of each statement', get: r => stmts(r).map(s => s.entity_ids[0]), eq: ['checkout-service', 'checkout-service', 'checkout-service'] }] },
  { id: 'x-lower-bound', group: 'Extraction', q: 'Uptime must be at least 99.9% on iOS and Android clients.', run: ['analyze', 'Uptime must be at least 99.9% on iOS and Android clients.'],
    why: '"At least" is a lower bound; uptime is measured as availability; both platforms are the client scope.',
    checks: [{ what: 'quantity [value, unit, comparator, base value, base unit, about]', get: r => qty(first(r).quantities[0]), eq: [99.9, '%', '>=', 99.9, '%', 'availability'] },
      { what: 'scope', get: r => first(r).scope, eq: { client: 'iOS, Android' } }, { what: 'modality', get: r => first(r).modality, eq: 'rule' }] },
  { id: 'x-units', group: 'Extraction', q: 'We will set the cache TTL to 30 minutes for Checkout Service. Ledger DB holds 4 TB.',
    run: ['analyze', 'We will set the cache TTL to 30 minutes for Checkout Service. Ledger DB holds 4 TB.'],
    why: 'TTL is what the figure measures and TB its unit: neither is an entity. "We will" proposes.',
    checks: [{ what: 'entities', get: ents, same: ['checkout-service (service)', 'ledger-database (datastore)'] },
      { what: 'modality of the TTL statement', get: r => stmts(r).find(s => s.claim.startsWith('We will')).modality, eq: 'proposal' },
      { what: 'figures in base units', get: r => stmts(r).flatMap(s => s.quantities || []).map(q => `${q.base_value} ${q.base_unit}${q.about ? ' ' + q.about : ''}`), same: ['1800 s ttl', '4000000000000 B'] }] },
  { id: 'x-names', group: 'Extraction', q: 'Team Beta owns Checkout Service. Dr. Lee approved the U.S. rollout.',
    run: ['analyze', 'Team Beta owns Checkout Service. Dr. Lee approved the U.S. rollout.'],
    why: '"Team" before a name makes a team and "Dr." a person; "U.S." is the region US, as "EU" is a region.',
    checks: [{ what: 'entities', get: ents, same: ['checkout-service (service)', 'dr-lee (person)', 'team-beta (team)'] },
      { what: 'scope of the rollout', get: r => stmts(r)[1].scope, eq: { region: 'US' } },
      { what: 'relations', get: rels, eq: ['team-beta owns checkout-service'] }] },
  { id: 'x-environment', group: 'Extraction', q: 'Checkout Service fails in the dev environment.', run: ['analyze', 'Checkout Service fails in the dev environment.'],
    why: '"The dev environment" is the development environment.',
    checks: [{ what: 'scope', get: r => first(r).scope, eq: { environment: 'development' } }] },

  // ---- Supersession ----
  { id: 's-hard', group: 'Supersession', q: 'What replaced what?', run: ['supersessions'],
    why: 'plan says Payment Gateway supersedes Legacy Billing; arch\'s second version says latency is "now" 250 ms (ops said 450 ms); org names a new owner; ' +
      'cache says Ledger DB no longer blocks Archive Job. Each is superseded by the commit that said it.',
    checks: [{ what: 'overrides', get: r => r.hard.map(overrides), same: ['explicit: Payment Gateway supersedes Legacy Billing',
      'update: Latency of Checkout Svc is 450 ms. -> Latency of Checkout Service is now 250 ms.', 'retraction: Ledger DB blocks Archive Job', 'owner_change: Team Alpha -> Team Beta'] },
      { what: 'superseding commits', get: r => r.hard.map(h => `${h.kind} @${h.superseding_commit}`), same: ['explicit @c4', 'update @c5', 'owner_change @c6', 'retraction @c7'] },
      { what: 'the update', get: r => r.hard.find(h => h.kind === 'update').delta, eq: { reason: 'value', from: '450', to: '250' } },
      { what: 'aging over 365 days', get: r => texts(r.soft.map(x => x.fact)), eq: [] }] },
  { id: 's-aging', group: 'Supersession', q: 'Which observations are older than 100 days on 2025-06-05?', run: ['supersessions', '100', '2025-06-05'],
    why: 'ops (2025-02-10) and sre (2025-02-12) are 115 and 113 days old; the Q3 2024 uptime dates from the end of its quarter (248 days). ' +
      'The replaced 450 ms and the retracted block are not aging: they are superseded. The H1 2025 figure was observed on 2025-06-05.',
    checks: [{ what: 'aging [statement, days]', get: r => r.soft.map(x => `${x.fact.text} ${x.age_days}`), same: ['Error rate of Payment Gateway is 2% in EU. 115',
      'Uptime of Ledger DB was 99% in Q3 2024. 248', 'Error rate of Payment Gateway is 5% in US. 113', 'Error rate of Payment Gateway is 3%. 113', 'Report Tool depends on Legacy Billing. 113'] },
      { what: 'not aging', get: r => texts(r.soft.map(x => x.fact)), none: ['Latency of Checkout Svc is 450 ms.', 'Ledger DB blocks Archive Job.', 'Availability of Ledger DB was 99.5% in H1 2025.'] }] },

  // ---- Conflicts ----
  { id: 'c-now', group: 'Conflicts', q: 'Which statements contradict each other?', run: ['conflicts'],
    why: 'The EU error rate (ops) and the unscoped one (sre) may describe the same traffic: open. The EU and US rates differ by region: a context difference. ' +
      'cache says Archive Job depends on Payment Gateway, review denies it: open. slo asserts a contradiction. The latency 450 -> "now" 250 is an update, ' +
      'not a conflict, and sre\'s own 5% US and 3% are not compared with each other.',
    checks: [{ what: 'open', get: r => r.filter(c => c.status === 'open').map(pair), same: ['value, scope_overlap: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',
      'polarity, direct: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.', 'asserted: Load Test Report contradicts Metrics Pipeline'] },
      { what: 'context differences', get: r => r.filter(c => c.status === 'context_difference').map(pair),
        same: ['value, scope_conditional: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 5% in US.'] },
      { what: 'how they differ', get: r => r.find(c => c.status === 'context_difference').scope_diff, eq: [{ dimension: 'region', a: 'EU', b: 'US' }] },
      { what: 'statements in a conflict', get: r => r.flatMap(c => [c.a?.text, c.b?.text]).filter(Boolean),
        none: ['Latency of Checkout Svc is 450 ms.', ARCH2, 'Latency of Checkout Service is 200 ms.'] }] },
  { id: 'c-history', group: 'Conflicts', q: 'How did each conflict open and close?', run: ['conflicts.history'],
    why: 'arch said 200 ms and ops 450 ms from c2 until arch\'s next version (c5) stopped saying 200 ms; the error rates conflict from c3 (sre); ' +
      'the Archive Job relation from c8 (review). The lifecycle covers statements and relations; the asserted contradiction is listed by conflicts.',
    checks: [{ what: 'lifecycle', get: r => r.conflicts.map(c => `${c.status} ${c.opened.commit}${c.closed ? '..' + c.closed.commit : ''}: ${c.a.text} | ${c.b.text}`), same: [
      'closed c2..c5: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.',
      'context_difference c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 5% in US.',
      'open c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',
      'open c8: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.'] },
      { what: 'closed by', get: r => texts(r.conflicts.find(c => c.status === 'closed').closed_by.statements), eq: ['Latency of Checkout Service is 200 ms.'] }] },

  // ---- Rule bounds ----
  { id: 'r-violations', group: 'Rule bounds', q: 'Which figures break a rule?', run: ['rule_violations'],
    why: 'A 30-minute TTL (1800 s) is past "do not cache past 15 minutes" (<= 900 s), and 99.5% is under "at least 99.9%": definite. ' +
      'The bare 300 ms bound on Checkout Service does not say it bounds the cache TTL, so the 10- and 30-minute caches only may break it. ' +
      'The replaced 450 ms breaks nothing, 250 ms is within 300 ms, and the Q3 2024 uptime is from before the rule\'s period.',
    checks: [{ what: 'violations', get: r => r.violations.map(v => `${v.certainty}: ${v.statement.text} / ${v.rule.text}`), same: [
      'definite: We will set the cache TTL to 30 minutes for Checkout Service. / Do not cache past 15 minutes.',
      'definite: Availability of Ledger DB was 99.5% in H1 2025. / Availability of Ledger DB must be at least 99.9%.',
      'possible: We will set the cache TTL to 30 minutes for Checkout Service. / Checkout Service must not exceed 300 ms.',
      'possible: Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. / Checkout Service must not exceed 300 ms.'] },
      { what: 'bounds', get: r => [...new Set(r.violations.map(v => `${v.rule.text} allows ${v.allowed.comparator} ${v.allowed.base_value} ${v.allowed.base_unit}`))],
        same: ['Do not cache past 15 minutes. allows <= 900 s', 'Availability of Ledger DB must be at least 99.9%. allows >= 99.9 %', 'Checkout Service must not exceed 300 ms. allows <= 0.3 s'] },
      { what: 'attribute of the possible ones', get: r => r.violations.filter(v => v.certainty === 'possible').map(v => v.attribute), eq: ['unstated', 'unstated'] },
      { what: 'statements breaking a rule', get: r => r.violations.map(v => v.statement.text),
        none: ['Latency of Checkout Svc is 450 ms.', ARCH2, 'Uptime of Ledger DB was 99% in Q3 2024.'] }] },

  // ---- Impact ----
  { id: 'i-ledger', group: 'Impact', q: 'What does a change to Ledger DB affect?', run: ['impact.report', 'Ledger DB', '5'],
    why: 'Payment Gateway depends on Ledger DB ("reportedly": strength 0.6), and Checkout Service and Archive Job depend on Payment Gateway. ' +
      'Reporting Job\'s dependency was dropped in arch\'s second version, Ledger DB no longer blocks Archive Job, and Retention Policy constrains Ledger DB ' +
      '(a change to Ledger DB does not change the policy). Ledger DB depends on Checkout Service, which closes a cycle.',
    checks: [{ what: 'reached', get: r => r.nodes.map(n => n.entity), same: ['Payment Gateway', 'Checkout Service', 'Archive Job'] },
      { what: 'not reached', get: r => r.nodes.map(n => n.entity), none: ['Reporting Job', 'Retention Policy'] },
      { what: 'path strengths', get: r => r.nodes.map(n => `${n.entity} ${n.strength}`), same: ['Payment Gateway 0.6', 'Checkout Service 0.6', 'Archive Job 0.6'] },
      { what: 'blast radius', get: r => r.blast_radius, near: 1.8 },
      { what: 'cycles', get: r => r.cycles, eq: [['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Ledger DB']] }] },
  { id: 'i-policy', group: 'Impact', q: 'What does a change to Retention Policy affect?', run: ['impact.report', 'Retention Policy', '5'],
    why: 'Retention Policy constrains Ledger DB, so changing it reaches Ledger DB and everything that depends on Ledger DB, each through that constraint.',
    checks: [{ what: 'reached', get: r => r.nodes.map(n => n.entity), same: ['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Archive Job'] },
      { what: 'constraints on the paths', get: r => [...new Set(r.nodes.flatMap(n => n.constraints.map(c => c.edge)))], eq: ['Retention Policy constrains Ledger DB'] },
      { what: 'blast radius', get: r => r.blast_radius, near: 2.8 }] },
  { id: 'i-invalid', group: 'Impact', q: 'What loses confidence if Ledger DB is wrong?', run: ['impact.invalidate', 'Ledger DB'],
    why: 'Statements about Ledger DB lose most (0.8 -> 0.64 for the constraint on it); Payment Gateway\'s depend on it and lose less; nothing gains.',
    checks: [{ what: 'largest drop', get: r => `${r.affected[0].fact.text} ${r.affected[0].before} -> ${r.affected[0].after}`, eq: 'Retention Policy constrains Ledger DB. 0.8 -> 0.64' },
      { what: 'affected', get: r => texts(r.affected.map(a => a.fact)), has: ['Payment Gateway reportedly depends on Ledger DB.', 'Error rate of Payment Gateway is 2% in EU.', 'Uptime of Ledger DB was 99% in Q3 2024.'] },
      { what: 'statements that do not lose confidence', get: r => texts(r.affected.filter(a => !(a.after < a.before)).map(a => a.fact)), eq: [] }] },
  { id: 'i-relation', group: 'Impact', q: 'What if "Metrics Pipeline measures Checkout Service" is wrong?',
    run: ['impact.invalidate', statementId('demo/arch', 'Metrics Pipeline measures Checkout Service.'), 'relation'],
    why: 'The skewed Metrics Pipeline baseline reaches the latency figure only over that measurement: without it the figure is trusted more.',
    checks: [{ what: 'affected', get: r => texts(r.affected.map(a => a.fact)), has: [ARCH2] },
      { what: 'statements that do not gain confidence', get: r => texts(r.affected.filter(a => !(a.after > a.before)).map(a => a.fact)), eq: [] }] },

  // ---- Guardrails ----
  { id: 'g-latency', group: 'Guardrails', q: `Why is "${ARCH2}" trusted less than stated?`, run: ['qualify', statementId('demo/arch', ARCH2)],
    why: 'The 300 ms rule on Checkout Service applies directly (x0.8); the skewed Metrics Pipeline baseline is one hop away over the measurement (x0.9); ' +
      'the constraint on Ledger DB two hops over a 0.6 dependency (1 - 0.2 x 0.25 x 0.6 = x0.97). 0.8 x 0.8 x 0.9 x 0.97 = 0.559.',
    checks: [{ what: 'effective confidence', get: r => r.effective_confidence, near: 0.559 },
      { what: 'guardrails [type, factor]', get: r => r.reasons.map(x => `${x.type} ${x.factor}`), same: ['rule 0.8', 'caveat 0.9', 'constraint 0.97'] },
      { what: 'what they say', get: r => r.reasons.map(x => x.text), same: ['Checkout Service must not exceed 300 ms.', 'However, the Metrics Pipeline baseline is skewed.', 'Retention Policy constrains Ledger DB'] },
      { what: 'the caveat comes via', get: r => r.reasons.find(x => x.type === 'caveat').via.map(v => v.edge), eq: ['Metrics Pipeline measures Checkout Service'] }] },
  { id: 'g-own', group: 'Guardrails', q: 'Does a constraint discount its own statement?', run: ['qualify', statementId('demo/arch', 'Retention Policy constrains Ledger DB.')],
    why: 'A constraint limits what it constrains; the statement of the constraint is not limited by itself.',
    checks: [{ what: 'guardrails', get: r => r.reasons.map(x => x.text), none: ['Retention Policy constrains Ledger DB'] }] },
  { id: 'g-stale', group: 'Guardrails', q: 'Is "Report Tool depends on Legacy Billing." discounted?', run: ['qualify', statementId('demo/sre', 'Report Tool depends on Legacy Billing.')],
    why: 'Report Tool is deprecated (slo) and Legacy Billing superseded (plan): the dependency rests on stale things.',
    checks: [{ what: 'guardrail types', get: r => r.reasons.map(x => x.type), has: ['stale'] }, { what: 'effective confidence', get: r => r.effective_confidence, lt: 0.8 }] },

  // ---- Query ----
  { id: 'q-negative', group: 'Query', q: 'What do the sources deny?', run: ['select', '{"polarity":"negative"}'],
    why: 'Three denials and a prohibition ("do not cache"), and the three denied relations.',
    checks: [{ what: 'statements', get: r => texts(r.facts), same: ['Do not cache past 15 minutes.', 'Ledger DB no longer blocks Archive Job.',
      'Checkout Service does not use Redis on iOS clients.', 'Archive Job does not depend on Payment Gateway.'] },
      { what: 'relations', get: r => r.edges.map(edge), same: ['Ledger DB blocks Archive Job (no_longer)', 'Checkout Service uses Redis (not)', 'Archive Job depends_on Payment Gateway (not)'] }] },
  { id: 'q-client', group: 'Query', q: 'What holds on iOS?', run: ['select', '{"scope":{"client":"iOS"}}'], why: 'Only review scopes a statement to iOS clients.',
    checks: [{ what: 'statements', get: r => texts(r.facts), eq: ['Checkout Service does not use Redis on iOS clients.'] }] },
  { id: 'q-region', group: 'Query', q: 'What holds in the EU?', run: ['select', '{"scope":{"region":"EU"}}'], why: 'Only ops scopes a figure to the EU.',
    checks: [{ what: 'statements', get: r => texts(r.facts), eq: ['Error rate of Payment Gateway is 2% in EU.'] }] },
  { id: 'q-owner', group: 'Query', q: 'What do owners own?', run: ['select', '{"actor_role":"owner"}'],
    why: 'Marcus owns the cache he is shipping; Team Beta owns Checkout Service, having replaced Team Alpha.',
    checks: [{ what: 'statements', get: r => texts(r.facts), eq: ['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.'] },
      { what: 'relations', get: r => r.edges.map(edge), eq: ['Team Beta owns Checkout Service'] }] },
  { id: 'q-standard', group: 'Query', q: 'What invokes PCI?', run: ['select', '{"standard":"PCI"}'], why: 'PCI matches PCI DSS, which only the flagged rule invokes.',
    checks: [{ what: 'statements', get: r => texts(r.facts), eq: ['Security (Priya) flagged a PCI-DSS rule.'] }] },
  { id: 'q-superseded', group: 'Query', q: 'Which statements were superseded?', run: ['select', '{"superseded":true}'],
    why: 'The 450 ms figure by the update, Team Alpha\'s ownership by Team Beta\'s, and the block by its retraction.',
    checks: [{ what: 'statements and how', get: r => r.facts.map(f => `${f.text} (${f.superseded_by.kind})`),
      same: ['Latency of Checkout Svc is 450 ms. (update)', 'Team Alpha owns Checkout Service. (owner_change)', 'Ledger DB blocks Archive Job. (retraction)'] }] },
  { id: 'q-expired-june', group: 'Query', q: 'Which time windows have ended by 2025-06-30?', run: ['select', '{"expired":true,"date":"2025-06-30"}'],
    why: 'Q3 2024 ended on 2024-09-30; H1 2025 runs to 2025-06-30 inclusive; "Q3" without a year names no window that can end.',
    checks: [{ what: 'statements', get: r => texts(r.facts), eq: ['Uptime of Ledger DB was 99% in Q3 2024.'] }] },
  { id: 'q-expired-july', group: 'Query', q: 'Which time windows have ended by 2025-07-01?', run: ['select', '{"expired":true,"date":"2025-07-01"}'],
    why: 'By 2025-07-01 H1 2025 has ended too.',
    checks: [{ what: 'statements', get: r => texts(r.facts), same: ['Uptime of Ledger DB was 99% in Q3 2024.', 'Availability of Ledger DB was 99.5% in H1 2025.'] }] },
  { id: 'q-stale-dep', group: 'Query', q: 'What depends on something superseded?', run: ['select', '{"stale_dependency":true}'],
    why: 'Report Tool depends on Legacy Billing, which Payment Gateway supersedes.',
    checks: [{ what: 'relations', get: r => r.edges.map(edge), eq: ['Report Tool depends_on Legacy Billing'] }, { what: 'statements', get: r => texts(r.facts), eq: [] }] },
  { id: 'q-as-of', group: 'Query', q: 'What was known as of c4 (after plan)?', run: ['select', '{"as_of":"c4"}'],
    why: 'Before arch\'s second version (c5) and org (c6): the 200 ms figure, Reporting Job\'s dependency and Team Alpha\'s ownership stood.',
    checks: [{ what: 'statements', get: r => texts(r.facts), has: ['Latency of Checkout Service is 200 ms.', 'Reporting Job depends on Ledger DB.', 'Team Alpha owns Checkout Service.'] },
      { what: 'not yet stated', get: r => texts(r.facts), none: [ARCH2, 'Team Beta owns Checkout Service.', 'Do not cache past 15 minutes.'] }] },
  { id: 'q-added', group: 'Query', q: 'What did c7 and c8 add?', run: ['select', '{"added_between":["c6","c8"]}'],
    why: 'Everything cache (c7) and review (c8) say: neither source existed before.',
    checks: [{ what: 'statements', get: r => texts(r.facts), same: ['Do not cache past 15 minutes.', 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.',
      'Security (Priya) flagged a PCI-DSS rule.', 'Archive Job depends on Payment Gateway.', 'Ledger DB no longer blocks Archive Job.',
      'We will set the cache TTL to 30 minutes for Checkout Service.', 'The proposal was approved by Priya.', 'Checkout Service does not use Redis on iOS clients.',
      'Archive Job does not depend on Payment Gateway.'] }] },
  { id: 'q-added-as-of', group: 'Query', q: 'What did c2 to c9 add that was already known at c4?', run: ['select', '{"added_between":["c1","c9"],"as_of":"c4"}'],
    why: 'ops, sre and plan (c2-c4) were added after c1 and still stand; arch\'s first statements were there at c1, and org came after c4.',
    checks: [{ what: 'statements', get: r => texts(r.facts), has: ['Error rate of Payment Gateway is 3%.', 'Team Alpha owns Checkout Service.'] },
      { what: 'excluded', get: r => texts(r.facts), none: ['Latency of Checkout Service is 200 ms.', 'Team Beta owns Checkout Service.', ARCH2] }] },
  { id: 'q-conflict', group: 'Query', q: 'Which statements are in an open conflict?', run: ['select', '{"has_conflict":true}'],
    why: 'Both error rates of the open pair, both sides of the Archive Job clash, and the statement that asserts a contradiction.',
    checks: [{ what: 'statements', get: r => texts(r.facts), same: ['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.',
      'Archive Job depends on Payment Gateway.', 'Archive Job does not depend on Payment Gateway.', 'Load Test Report contradicts Metrics Pipeline.'] }] },
  { id: 'q-no-rule', group: 'Query', q: 'Which decisions break no rule?', run: ['select', '{"violates_rule":false,"kind":"decision"}'],
    why: 'Keeping Legacy Billing and migrating Ledger DB have no figures; the cache decisions have TTLs that break, or may break, a bound.',
    checks: [{ what: 'statements', get: r => texts(r.facts), same: ['We decided to keep Legacy Billing for refunds.', 'We will migrate Ledger DB in Q3.'] },
      { what: 'why', get: r => [...new Set(r.facts.flatMap(f => f.why))], has: ['breaks no rule'] }] },
  { id: 'q-bad', group: 'Query', q: 'A filter with an unknown conflict status', run: ['select', '{"conflict_status":"maybe"}'],
    why: 'A bad filter is an error, not an empty answer.',
    checks: [{ what: 'error', get: r => r.error, eq: 'conflict_status is open, resolved or context_difference' }] },

  // ---- Audit ----
  { id: 'a-audit', group: 'Audit', q: 'How healthy is the knowledge?', run: ['audit'],
    why: 'Three open conflicts and one context difference (above); the decision to keep Legacy Billing is about something superseded; the Q3 2024 window has ended; ' +
      'Report Tool depends on Legacy Billing; four rule violations; Reporting Job is only named by arch\'s first version; "do not cache" names nothing.',
    checks: [{ what: 'counts', get: r => Object.fromEntries(['open_conflicts', 'resolved_conflicts', 'context_differences', 'superseded_decisions', 'expired', 'stale_dependencies',
      'rule_violations', 'orphaned_entities', 'ungrounded'].map(k => [k, r.summary[k]])), eq: { open_conflicts: 3, resolved_conflicts: 0, context_differences: 1, superseded_decisions: 1,
      expired: 1, stale_dependencies: 1, rule_violations: 4, orphaned_entities: 1, ungrounded: 1 } },
      { what: 'healthy', get: r => r.ok, eq: false },
      { what: 'orphaned entities', get: r => r.orphaned_entities, eq: ['Reporting Job'] },
      { what: 'superseded decisions', get: r => texts(r.superseded_decisions.map(x => x.fact)), eq: ['We decided to keep Legacy Billing for refunds.'] },
      { what: 'expired', get: r => texts(r.expired.map(x => x.fact)), eq: ['Uptime of Ledger DB was 99% in Q3 2024.'] },
      { what: 'ungrounded', get: r => texts(r.ungrounded), eq: ['Do not cache past 15 minutes.'] },
      { what: 'queries', get: r => [r.queries.open_conflicts, r.queries.rule_violations], eq: [{ conflict_status: 'open' }, { violates_rule: true }] }] },

  // ---- Evolution ----
  { id: 'd-arch', group: 'Evolution', q: 'What did arch\'s second version (c5) change?', run: ['diff', 'c4', 'c5'],
    why: 'The latency went from 200 to "now" 250 ms, Payment Gateway\'s dependency became hedged (1 -> 0.6), Ledger DB now depends on Checkout Service and ' +
      'Reporting Job\'s dependency is gone; the 200 vs 450 ms conflict went with the 200 ms figure.',
    checks: [{ what: 'sources changed', get: r => r.sources_changed, eq: ['demo/arch'] },
      { what: 'modified statements', get: r => r.modified_claims.map(m => `${m.before.text} -> ${m.after.text} (${m.changes.filter(c => c.field !== 'text').map(c => `${c.field} ${c.from} -> ${c.to}`).join(', ')})`),
        eq: ['Latency of Checkout Service is 200 ms. -> Latency of Checkout Service is now 250 ms. (value 200 -> 250)'] },
      { what: 'added relations', get: r => r.added_relations.map(edge), eq: ['Ledger DB depends_on Checkout Service'] },
      { what: 'removed relations', get: r => r.removed_relations.map(edge), eq: ['Reporting Job depends_on Ledger DB'] },
      { what: 'modified relations', get: r => r.modified_relations.map(m => `${edge(m.after)}: ${m.changes.map(c => `${c.field} ${c.from} -> ${c.to}`).join(', ')}`),
        eq: ['Payment Gateway depends_on Ledger DB: weight 1 -> 0.6'] },
      { what: 'resolved conflicts', get: r => r.resolved_conflicts.map(pair), eq: ['value, direct: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.'] }] },
  { id: 'd-ops', group: 'Evolution', q: 'What conflict did ops (c2) open?', run: ['diff', 'c1', 'c2'],
    why: 'ops said 450 ms where arch said 200 ms.',
    checks: [{ what: 'new conflicts', get: r => r.new_conflicts.map(pair), eq: ['value, direct: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.'] }] },
  { id: 'd-commits', group: 'Evolution', q: 'Which commit changed which source?', run: ['commits'], why: 'One source version per commit, in the order stored.',
    checks: [{ what: 'commits', get: r => r.map(c => `${c.commit} ${c.sources.join(', ')}`), eq: SOURCES.map(([ref], i) => `${COMMITS[i]} ${ref}`) }] },

  // ---- Ask ----
  { id: 'k-impact', group: 'Ask', q: 'What depends on Ledger DB?', run: ['ask', 'What depends on Ledger DB?'],
    why: 'Directly Payment Gateway; through it Checkout Service and Archive Job (see Impact).',
    checks: [{ what: 'intent', get: r => r.intent, eq: 'impact' }, { what: 'items', get: r => r.items.map(i => i.entity), same: ['Payment Gateway', 'Checkout Service', 'Archive Job'] },
      { what: 'reproduced by', get: r => `${r.query.op} ${r.query.args.direction}`, eq: 'impact.report affected' }] },
  { id: 'k-deps', group: 'Ask', q: 'What does Checkout Service depend on?', run: ['ask', 'What does Checkout Service depend on?'],
    why: 'Payment Gateway, and through it Ledger DB.',
    checks: [{ what: 'items', get: r => r.items.map(i => `${i.entity} (${i.depth})`), eq: ['Payment Gateway (1)', 'Ledger DB (2)'] }] },
  { id: 'k-owner', group: 'Ask', q: 'Who owns Checkout Service?', run: ['ask', 'Who owns Checkout Service?'],
    why: 'Team Beta (org) replaced Team Alpha (plan) as its owner.',
    checks: [{ what: 'owners', get: r => r.items.map(i => i.name), has: ['Team Beta'] }, { what: 'not owners', get: r => r.items.map(i => i.name), none: ['Team Alpha'] }] },
  { id: 'k-approver', group: 'Ask', q: 'Who approved the proposal?', run: ['ask', 'Who approved the proposal?'], why: 'review: "The proposal was approved by Priya."',
    checks: [{ what: 'items', get: r => r.items.map(i => `${i.name} (${i.role})`), eq: ['Priya (approver)'] }] },
  { id: 'k-flagged', group: 'Ask', q: 'Who flagged the PCI rule?', run: ['ask', 'Who flagged the PCI rule?'], why: 'cache: "Security (Priya) flagged a PCI-DSS rule."',
    checks: [{ what: 'items', get: r => r.items.map(i => `${i.name} (${i.role})`), eq: ['Priya (flagged_by)'] }] },
  { id: 'k-conflicts', group: 'Ask', q: 'Any conflicts?', run: ['ask', 'Any conflicts?'],
    why: 'The three open conflicts; the EU and US rates are named as a difference of context, not a contradiction.',
    checks: [{ what: 'items', get: r => r.items.map(i => `${i.type} ${i.status}`), same: ['scope_overlap open', 'direct open', 'asserted open'] },
      { what: 'answer', get: r => r.answer, has: ['differ by context (region EU vs US)', 'Load Test Report is asserted to contradict Metrics Pipeline'] }] },
  { id: 'k-stale', group: 'Ask', q: 'What is stale?', run: ['ask', 'What is stale?'],
    why: 'The four overrides (see Supersession), and Report Tool, which slo deprecates.',
    checks: [{ what: 'kinds', get: r => r.items.map(i => i.kind), same: ['explicit', 'update', 'retraction', 'owner_change'] },
      { what: 'answer', get: r => r.answer, has: ['Deprecated: "Report Tool is deprecated."', '(450 -> 250)'] }] },
  { id: 'k-rules', group: 'Ask', q: 'Which statements violate a rule?', run: ['ask', 'Which statements violate a rule?'], why: 'Two definite and two possible (see Rule bounds).',
    checks: [{ what: 'certainty', get: r => r.items.map(i => i.certainty).sort(), eq: ['definite', 'definite', 'possible', 'possible'] }] },
  { id: 'k-trust', group: 'Ask', q: 'Can I trust Checkout Service?', run: ['ask', 'Can I trust Checkout Service?'],
    why: 'The current latency figure is discounted to 0.559 (see Guardrails); the 450 ms figure and Team Alpha\'s ownership were replaced, so they come last, marked superseded.',
    checks: [{ what: 'superseded, listed last', get: r => r.items.slice(-2).map(i => `${i.text} (${i.superseded_by?.kind})`),
      same: ['Latency of Checkout Svc is 450 ms. (update)', 'Team Alpha owns Checkout Service. (owner_change)'] },
      { what: 'current latency', get: r => r.items.find(i => i.text === ARCH2).effective_confidence, near: 0.559 },
      { what: 'answer', get: r => r.answer, has: ['superseded (update 450 -> 250)'] }] },
  { id: 'k-history', group: 'Ask', q: 'What changed in demo/arch?', run: ['ask', 'What changed in demo/arch?'],
    why: 'As in Evolution: the latency was modified (200 -> 250), the Payment Gateway dependency hedged, Reporting Job\'s dropped.',
    checks: [{ what: 'answer', get: r => r.answer, has: ['modified [Latency of Checkout Service is 200 ms. -> Latency of Checkout Service is now 250 ms. (value 200 -> 250)',
      'Payment Gateway depends_on Ledger DB (weight 1 -> 0.6)', 'Ledger DB depends_on Checkout Service', 'Reporting Job depends_on Ledger DB'] },
      { what: 'changes', get: r => r.items.map(i => `${i.commit}: ${i.modified} modified`), eq: ['c5: 2 modified'] }] },
  { id: 'k-pg-conflicts', group: 'Ask', q: 'What conflicts exist about Payment Gateway?', run: ['ask', 'What conflicts exist about Payment Gateway?'],
    why: 'The error rates, and the clash over whether Archive Job depends on it.',
    checks: [{ what: 'items', get: r => r.items.map(i => `${i.type} ${i.status}`), same: ['scope_overlap open', 'direct open'] }] },
];

// ---- checking ----
const canon = v => JSON.stringify(v, (k, x) => x && typeof x === 'object' && !Array.isArray(x) ? Object.fromEntries(Object.entries(x).sort(([a], [b]) => a < b ? -1 : 1)) : x);
export const MATCHES = { same: 'exactly', has: 'includes', none: 'excludes', eq: 'equals', near: 'about', lt: 'below' };
function compare(kind, want, got) {
  const list = Array.isArray(got);
  const inGot = w => list ? got.some(g => canon(g) === canon(w)) : typeof got === 'string' && got.includes(w);
  switch (kind) {
    case 'eq': return { ok: canon(got) === canon(want) };
    case 'near': return { ok: typeof got === 'number' && Math.abs(got - want) <= 0.001 };
    case 'lt': return { ok: typeof got === 'number' && got < want };
    case 'has': { const missing = want.filter(w => !inGot(w)); return { ok: !missing.length, missing }; }
    case 'none': { const extra = want.filter(inGot); return { ok: !extra.length, extra }; }
    case 'same': {
      if (!list) return { ok: false };
      const left = got.map(canon), missing = [];
      for (const w of want) { const i = left.indexOf(canon(w)); if (i < 0) missing.push(w); else left.splice(i, 1); }
      return { ok: !missing.length && !left.length, missing, extra: left.map(x => JSON.parse(x)) };
    }
  }
  throw new Error('unknown match ' + kind);
}
// Judges one answer against its case: every check, with the golden value, what the answer gave, and what is missing or extra.
export function judge(c, answer) {
  const checks = c.checks.map(ch => {
    const kind = Object.keys(MATCHES).find(k => k in ch), want = ch[kind];
    let got;
    try { got = ch.get(answer); } catch (e) { return { what: ch.what, kind, want, got: `(no answer: ${e.message})`, ok: false }; }
    return { what: ch.what, kind, want, got, ...compare(kind, want, got) };
  });
  return { id: c.id, group: c.group, q: c.q, run: c.run, why: c.why, ok: checks.every(x => x.ok), checks, answer };
}
// Runs the whole set on a module of its own ({ analyze, reason } from loadMeaning()): its reasoner is reset, loaded with SOURCES
// and asked every case. Returns one judged result per case.
export function runGolden({ analyze, reason }) {
  reason('reset');
  for (const step of INGEST) reason(...step);
  return CASES.map(c => judge(c, c.run[0] === 'analyze' ? analyze(c.run[1], 'golden') : reason(...c.run)));
}
export const summarize = results => ({ cases: results.length, passed: results.filter(r => r.ok).length,
  checks: results.reduce((n, r) => n + r.checks.length, 0), checks_passed: results.reduce((n, r) => n + r.checks.filter(c => c.ok).length, 0),
  groups: [...new Set(results.map(r => r.group))].map(g => ({ group: g, cases: results.filter(r => r.group === g).length, passed: results.filter(r => r.group === g && r.ok).length })) });
