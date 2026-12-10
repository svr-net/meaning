// Meaning micro-programs (src/mmprog.cpp): the deflate codec, the frame and every way a damaged program is refused, both
// profiles over the demo (byte-identical round trips, every source and record back, the same capsule ops), the exactness
// anchors, deterministic compiling on the actor kernels, deltas across commits, re-execution in Classical, QPU Space and
// Parity, a tampered program caught by the VM, the reasoner ops, and a source alone in its own workspace. Included by
// tests/run.cpp.
namespace mmprog_test {
using namespace check;

const std::vector<mm::Version>& demo() { static const std::vector<mm::Version> vs = mm::demo_versions(); return vs; }
mm::Compiled compiled(int profile, size_t first = 0) {
  mm::Options o;
  o.profile = profile;
  auto vs = demo();
  if (first) vs.resize(first);
  return mm::compile(vs, o);
}
size_t count_op(const mm::Program& p, uint8_t op) { size_t n = 0; for (auto& x : p.ins) n += x.op == op; return n; }
std::string refusal(const std::string& wire) { mm::Program p; std::string why; return mm::decode(wire, p, why) ? "" : why; }

TEST("mmprog: deflate round-trips nothing, one byte, long runs, text, noise and every byte value; inflate refuses a cut or overlong stream") {
  std::string noise, all, text;
  uint32_t x = 12345;
  for (int i = 0; i < 100000; i++) { x = x * 1664525u + 1013904223u; noise += (char)(x >> 24); }
  for (int r = 0; r < 300; r++) for (int b = 0; b < 256; b++) all += (char)b;
  for (auto& v : demo()) text += v.source + v.record;
  const std::vector<std::string> ins = {"", "a", std::string(70000, 'x'), text, noise, all};
  for (size_t i = 0; i < ins.size(); i++) {
    const std::string& s = ins[i];
    const std::string z = mm::z::deflate(s);
    std::string out, why;
    OK(mm::z::inflate(z, out, s.size(), why), "input " + std::to_string(i) + ": " + why);
    OK(out == s, "input " + std::to_string(i) + " comes back byte for byte");
    OK(z.size() <= s.size() + s.size() / 500 + 16, "input " + std::to_string(i) + ": at most stored-block overhead");
  }
  OK(mm::z::deflate(std::string(70000, 'x')).size() < 400, "a long run is a few back-references");
  OK(mm::z::deflate(text).size() * 4 < text.size(), "the demo's sources and records deflate to under a quarter");
  const std::string z = mm::z::deflate(text);
  std::string out, why;
  OK(!mm::z::inflate(z.substr(0, z.size() / 2), out, text.size(), why));
  EQS(why, "truncated deflate stream");
  OK(!mm::z::inflate(z, out, text.size() - 1, why));
  EQS(why, "deflate stream longer than its header says");
}

TEST("mmprog: the frame says what it is; every truncation and every damaged byte is refused with its reason") {
  const mm::Compiled L = compiled(mm::LOSSLESS);
  const std::string& w = L.wire;
  EQS(w.substr(0, 4), "MMPG");
  EQN((unsigned char)w[4], 1); EQN((unsigned char)w[5], 0); EQN((unsigned char)w[6], 1); EQN((unsigned char)w[7], 0);  // version, lossless-full, deflate
  EQS(refusal(w), "");
  EQS(refusal("MMPX" + w.substr(4)), "not a meaning micro-program (bad magic: want \"MMPG\")");
  std::string v = w; v[4] = 2;
  EQS(refusal(v), "micro-program version 2 is not supported (this build reads 1)");
  std::string pr = w; pr[5] = 7;
  EQS(refusal(pr), "unknown micro-program profile 7");
  std::string fl = w; fl[6] |= 0x40;
  EQS(refusal(fl), "bad micro-program header (unknown flags)");
  EQS(refusal(w + "!"), "bad micro-program (1 bytes after its checksum)");
  size_t cut_ok = 0, flip_ok = 0, cuts = 0, flips = 0;
  for (size_t n = 0; n < w.size(); n += 1 + w.size() / 97, cuts++) cut_ok += starts(refusal(w.substr(0, n)), n < 4 ? "not a meaning micro-program" : "truncated micro-program");
  for (size_t i = 4; i < w.size(); i += 1 + w.size() / 89, flips++) { std::string d = w; d[i] ^= 0x10; flip_ok += !refusal(d).empty(); }
  EQN(cut_ok, cuts);
  EQN(flip_ok, flips);
  std::string d = w; d[w.size() / 2] ^= 1;
  OK(starts(refusal(d), "checksum mismatch (CRC-32 "), refusal(d));
}

TEST("mmprog: both profiles round-trip byte for byte; lossless-full keeps every raw source, micro-compact no text; both expand to the same ops") {
  const J r = parse(reason_impl("mmprog.demo", "norun"));
  EQ(at(r, "round_trip"), R"({"lossless-full": true, "micro-compact": true})");
  EQN(D(r, "records_identical"), 16); EQN(D(r, "sources_identical"), 16);
  EQ(at(r, "profiles_expand_alike"), "true");
  EQ(at(r, "ok"), "true");
  mm::Program pl, pc;
  std::string why;
  OK(mm::decode(compiled(mm::LOSSLESS).wire, pl, why), why);
  OK(mm::decode(compiled(mm::COMPACT).wire, pc, why), why);
  EQN(count_op(pl, mm::SRC), 16); EQN(count_op(pl, mm::STMT), 0);  // derived on expand, not stored
  EQN(count_op(pc, mm::SRC), 0); EQN(count_op(pc, mm::REC), 0); OK(count_op(pc, mm::STMT) > 0);
  size_t i = 0;
  for (auto& x : pl.ins) if (x.op == mm::SRC) { OK(x.b == demo()[i].source, "source " + std::to_string(i) + " verbatim"); i++; }
  EQS(S(r, "micro-compact.profile"), "micro-compact"); EQ(at(r, "micro-compact.verbatim_text"), "false");
  for (auto k : {"raw_source_bytes", "micro_program_bytes", "ratio_vs_raw", "savings_vs_json_pct", "op_count", "dictionary_entries", "n_eff", "alpha_eff"})
    OK(has(r, std::string("lossless-full.") + k) && has(r, std::string("micro-compact.") + k), std::string("telemetry has ") + k);
}

TEST("mmprog: exactness anchors: capsule, commit, source and record ids; rule bounds as exact lexemes; provenance spans") {
  mm::Program pc;
  std::string why;
  OK(mm::decode(compiled(mm::COMPACT).wire, pc, why), why);
  std::vector<const mm::Ins*> caps;
  for (auto& x : pc.ins) if (x.op == mm::CAPSULE) caps.push_back(&x);
  EQN(caps.size(), 16);
  for (size_t i = 0; i < caps.size() && i < demo().size(); i++) {
    const mm::Version& v = demo()[i];
    EQS(caps[i]->s[1], v.commit); EQN(caps[i]->n[0], v.time);
    EQS(caps[i]->s[3], cap::git_blob_id(v.record), "record id is the git blob id");
    EQS(mm::unlex(caps[i]->s[0]), v.ref);
  }
  std::set<std::string> bounds;
  for (auto& x : pc.ins) if (x.op == mm::BOUND) for (auto& s : x.s) bounds.insert(s);
  OK(bounds.count("300") && bounds.count("ms"), "the 300 ms rule's bound is kept as its lexemes");
  size_t spans = 0;
  for (auto& x : pc.ins) if (x.op == mm::STMT) spans += x.n.size() >= 2 && x.n[1] >= 0;
  OK(spans > 50, "statements carry their spans");
  const J ins = parse(mm::inspect_json(compiled(mm::LOSSLESS).wire, "", 8));
  EQN(at(ins, "capsules").a.size(), 16);
  EQS(S(ins, "capsules.0.record_id"), cap::git_blob_id(demo()[0].record));
  EQS(S(ins, "capsules.0.source_id"), demo()[0].ref);
  EQN(at(ins, "ops").a.size(), 8);
}

TEST("mmprog: compiling is deterministic: the same bytes on the actor kernels and on one thread, every time") {
  const std::string a = compiled(mm::LOSSLESS).wire, c = compiled(mm::COMPACT).wire;
  actor::inline_only() = true;
  const std::string a1 = compiled(mm::LOSSLESS).wire, c1 = compiled(mm::COMPACT).wire;
  actor::inline_only() = false;
  OK(a == a1 && c == c1, "one thread gives the same bytes");
  OK(a == compiled(mm::LOSSLESS).wire, "and so does compiling again");
  printf("  digests: lossless-full %s, micro-compact %s\n", mm::hex16(mm::digest_of(compiled(mm::LOSSLESS).p)).c_str(), mm::hex16(mm::digest_of(compiled(mm::COMPACT).p)).c_str());
}

TEST("mmprog: deltas across commits apply to their base and give the target exactly; a wrong base is refused") {
  const mm::Compiled A = compiled(mm::LOSSLESS, 12), B = compiled(mm::LOSSLESS);
  const std::string d = mm::make_delta(A.p, B.p, true);
  OK(d.size() * 5 < B.wire.size(), "four commits' delta is under a fifth of the program");
  mm::Program out;
  std::string why;
  OK(mm::apply(A.p, d, out, why), why);
  EQN(mm::digest_of(out), mm::digest_of(B.p));
  OK(mm::encode(out, true) == B.wire, "applied, it encodes to the target's bytes");
  OK(!mm::apply(B.p, d, out, why));
  OK(starts(why, "delta base mismatch"), why);
  // Through the reasoner ops (programs as base64): delta, then apply, gives the target's digest.
  const J env = parse(reason_impl("mmprog.delta", cap::b64(A.wire) + "\t" + cap::b64(B.wire)));
  EQ(at(env, "delta"), "true");
  EQS(S(env, "target_digest"), mm::hex16(mm::digest_of(B.p)));
  const J back = parse(reason_impl("mmprog.apply", cap::b64(A.wire) + "\t" + S(env, "program")));
  EQS(S(back, "digest"), mm::hex16(mm::digest_of(B.p)));
  const J run = parse(mm::run_json("parity", d, A.wire));
  EQ(at(run, "match"), "true");
  EQ(at(run, "program.delta"), "true");
}

TEST("mmprog: re-execution in Classical, QPU Space and Parity matches for both profiles") {
  for (int profile : {mm::LOSSLESS, mm::COMPACT}) {
    const J r = parse(mm::run_json("all", compiled(profile).wire, ""));
    const std::string name = mm::profile_name(profile);
    EQ(at(r, "match"), "true", name);
    EQN(at(r, "modes").a.size(), 3, name);
    for (auto& m : at(r, "modes").a) {
      EQ(at(m, "vm.families"), R"({"conflicts": true, "guardrails": true, "impact": true, "rule_bounds": true, "supersessions": true, "what_if": true})", name + " " + S(m, "mode"));
      EQN(D(m, "vm.kernel_rows"), 6888);
      if (profile == mm::LOSSLESS) EQN(D(m, "reasoner.identical"), D(m, "reasoner.answers"), S(m, "mode"));
      else EQ(at(m, "reasoner"), "null");
    }
    EQ(at(r, "modes.2.vm.parity.identical"), "true", name);
    EQN(D(r, "modes.2.vm.parity.mask_diff"), 0);
  }
}

TEST("mmprog: a tampered program is caught: chunks that miss factors, an oversized kernel, an answer that is not the program's") {
  mm::Program p;
  std::string why;
  OK(mm::decode(compiled(mm::COMPACT).wire, p, why), why);
  mm::Program cut = p, big = p, wrong = p;
  for (auto& x : cut.ins) if (x.op == mm::FUSE_ROT) { x.n[0] = 0; break; }
  for (auto& x : big.ins) if (x.op == mm::RM_KERNEL) { x.n[0] = 40; break; }
  for (auto& x : wrong.ins) if (x.op == mm::CONFLICT_TAG) { x.s[1] = "resolved-by-tampering"; break; }
  const J a = parse(mm::run_json("parity", mm::encode(cut, true), "")), b = parse(mm::run_json("classical", mm::encode(big, true), "")),
          c = parse(mm::run_json("classical", mm::encode(wrong, true), ""));
  EQ(at(a, "match"), "false");
  OK(contains(js(at(a, "modes.0.vm.problems")), "chunk"), js(at(a, "modes.0.vm.problems")));  // factors outside a chunk, or chunks that miss factors
  EQ(at(b, "match"), "false");
  OK(contains(js(at(b, "modes.0.vm.problems")), "is too large"), js(at(b, "modes.0.vm.problems")));
  EQ(at(c, "match"), "false");
  EQ(at(c, "modes.0.vm.families.conflicts"), "false");
}

TEST("mmprog: reasoner ops: compile one source from text, inspect it, load a lossless-full program, refuse to load a micro-compact one") {
  const std::string spec = R"({"source":"text","ref":"note-1","text":"Checkout Service depends on Payment Gateway. Latency of Checkout Service must not exceed 300 ms."})";
  const J env = parse(reason_impl("mmprog.compile", spec));
  EQS(S(env, "format"), "meaning-mmprog");
  EQN(D(env, "telemetry.capsules"), 1); EQN(D(env, "telemetry.sources"), 1);
  const std::string text = js(env);
  const J ins = parse(reason_impl("mmprog.inspect", text));
  EQS(S(ins, "capsules.0.source_id"), "note-1");
  const J compact = parse(reason_impl("mmprog.compile", R"({"source":"text","ref":"note-1","profile":"micro-compact","text":"A uses B."})"));
  OK(contains(S(parse(reason_impl("mmprog.load", js(compact))), "error"), "micro-compact"));
  const J loaded = parse(reason_impl("mmprog.load", text));
  EQN(D(loaded, "loaded"), 1);
  OK(D(loaded, "facts") >= 2, js(loaded));
  OK(contains(S(parse(reason_impl("mmprog.run", "sideways\t" + text)), "error"), "mode"), "an unknown mode is an error");
  reason_impl("reset", "");
}
TEST("mmprog: a source alone in its own workspace is reasoned over there: the same lanes, checks and kernels as in main") {
  // The page compiles a FineWeb-Edu document under "Workspace: fineweb": its program must carry its lanes, not none.
  const std::string text = "Checkout Service depends on Payment Gateway. Latency of Checkout Service is 450 ms.\\n"
                           "Latency of Checkout Service must not exceed 300 ms. Payment Gateway uses Ledger DB.";
  auto compile = [&](const std::string& head) {
    return parse(reason_impl("mmprog.compile", "{\"source\":\"text\",\"ref\":\"note-ws\",\"text\":\"" + head + text + "\"}"));
  };
  const J main_ = compile(""), own = compile("Workspace: fineweb\\n");
  OK(D(main_, "telemetry.lanes") >= 4, js(main_));
  EQN(D(own, "telemetry.lanes"), D(main_, "telemetry.lanes"));
  OK(D(own, "telemetry.ops.CHK_BOUND") >= 1, js(own));
  EQS(js(at(own, "telemetry.ops")), js(at(main_, "telemetry.ops")));
  reason_impl("reset", "");
}
}  // namespace mmprog_test
