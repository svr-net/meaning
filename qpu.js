// The QPU simulator's WebGPU backend: plumbing only. The kernel (WGSL), the encoded plan and every check come from C++
// (src/qpu.cpp, through meaning.js's qpu); this finds a device, keeps GPU buffers in a pool, uploads the plan's sections as
// they are (steps, ops, terms, matrices, and the per-step uniform slots), dispatches one pass per plan step (all batch items
// at once: workgroup_id.y is the item) and reads the amplitudes back through a staging buffer. No compute happens here. Without WebGPU (no navigator.gpu, no adapter, or any error) openGPU says why and the page uses the CPU backend.
export async function openGPU() {
  const info = { backend: 'cpu-fallback', reason: '', adapter: null, limits: null, device: null };
  try {
    if (!globalThis.navigator || !navigator.gpu) { info.reason = 'navigator.gpu is not available (no WebGPU in this browser, or not a secure context)'; return info; }
    const adapter = await navigator.gpu.requestAdapter();
    if (!adapter) { info.reason = 'no WebGPU adapter'; return info; }
    const a = adapter.info || (adapter.requestAdapterInfo ? await adapter.requestAdapterInfo() : {}) || {};
    info.adapter = { vendor: a.vendor || '', architecture: a.architecture || '', device: a.device || '', description: a.description || '', fallback: !!(adapter.isFallbackAdapter || a.isFallbackAdapter) };
    // Timestamp queries, where the adapter has them, time each stage of a pipeline run on the GPU itself.
    const device = await adapter.requestDevice(adapter.features && adapter.features.has('timestamp-query') ? { requiredFeatures: ['timestamp-query'] } : undefined);
    const l = device.limits;
    info.limits = { maxStorageBufferBindingSize: l.maxStorageBufferBindingSize, maxComputeWorkgroupStorageSize: l.maxComputeWorkgroupStorageSize, maxComputeWorkgroupsPerDimension: l.maxComputeWorkgroupsPerDimension };
    device.lost.then(e => { info.backend = 'cpu-fallback'; info.reason = 'device lost: ' + (e && e.message || ''); info.device = null; });
    info.device = device;
    info.backend = 'webgpu';
  } catch (e) { info.reason = 'WebGPU error: ' + (e && e.message || e); }
  return info;
}

// A runner for one device and kernel: run(plan bytes) -> { out: Float32Array (re, im per amplitude, item after item), ms, dispatches }.
export async function makeRunner(device, wgsl) {
  const module = device.createShaderModule({ code: wgsl });
  const ci = module.getCompilationInfo ? await module.getCompilationInfo() : { messages: [] };
  const errs = ci.messages.filter(m => m.type === 'error');
  if (errs.length) throw new Error('WGSL: ' + errs.map(m => `${m.lineNum}:${m.linePos} ${m.message}`).join('; '));
  const ro = { type: 'read-only-storage' }, C = GPUShaderStage.COMPUTE;
  const layout = device.createBindGroupLayout({ entries: [
    { binding: 0, visibility: C, buffer: { type: 'storage' } }, { binding: 1, visibility: C, buffer: ro }, { binding: 2, visibility: C, buffer: ro },
    { binding: 3, visibility: C, buffer: ro }, { binding: 4, visibility: C, buffer: ro }, { binding: 5, visibility: C, buffer: { type: 'uniform', hasDynamicOffset: true } }] });
  const pipeline = device.createComputePipeline({ layout: device.createPipelineLayout({ bindGroupLayouts: [layout] }), compute: { module, entryPoint: 'main' } });
  // Buffer pool: sizes rounded up to a power of two, reused across runs.
  const pool = new Map(), U = GPUBufferUsage;
  const size2 = n => { let s = 256; while (s < n) s *= 2; return s; };
  const take = (n, usage) => { const k = usage + ':' + size2(n), l = pool.get(k); return l && l.length ? l.pop() : device.createBuffer({ size: size2(n), usage }); };
  const give = (b, usage) => { const k = usage + ':' + b.size; if (!pool.has(k)) pool.set(k, []); pool.get(k).push(b); };
  async function run(plan) {
    const h = new Uint32Array(plan.buffer, plan.byteOffset, 16);
    const [, , n, B, S] = h, off = h.subarray(10, 16), N = 2 ** n, bytes = B * N * 8;
    const usage = { amp: U.STORAGE | U.COPY_SRC, data: U.STORAGE | U.COPY_DST, uni: U.UNIFORM | U.COPY_DST, read: U.MAP_READ | U.COPY_DST };
    const upload = (i, use) => { const b = take(off[i + 1] - off[i], use); device.queue.writeBuffer(b, 0, plan, off[i], off[i + 1] - off[i]); return b; };
    const amp = take(bytes, usage.amp), stage = take(bytes, usage.read), data = [0, 1, 2, 3].map(i => upload(i, usage.data)), params = upload(4, usage.uni);
    const group = device.createBindGroup({ layout, entries: [{ binding: 0, resource: { buffer: amp, size: bytes } },
      ...data.map((b, i) => ({ binding: i + 1, resource: { buffer: b, size: off[i + 1] - off[i] } })),
      { binding: 5, resource: { buffer: params, size: 16 } }] });
    device.pushErrorScope('validation');
    const t0 = performance.now();
    const enc = device.createCommandEncoder(), pass = enc.beginComputePass();
    pass.setPipeline(pipeline);
    for (let s = 0; s < S; s++) { pass.setBindGroup(0, group, [s * 256]); pass.dispatchWorkgroups(Math.max(1, N / 256), B); }
    pass.end();
    enc.copyBufferToBuffer(amp, 0, stage, 0, bytes);
    device.queue.submit([enc.finish()]);
    await stage.mapAsync(GPUMapMode.READ, 0, bytes);
    const ms = performance.now() - t0;
    const out = new Float32Array(stage.getMappedRange(0, bytes).slice(0));
    stage.unmap();
    const err = await device.popErrorScope();
    give(amp, usage.amp); give(stage, usage.read); give(params, usage.uni); data.forEach(b => give(b, usage.data));
    if (err) throw new Error('WebGPU: ' + err.message);
    return { out, ms, dispatches: S };
  }
  return { run, pooled: () => [...pool.values()].reduce((a, l) => a + l.length, 0) };
}

// The reasoning pipeline (src/qpipe.cpp makes the plan, the kernel and every check): one staging upload copied on the GPU into
// prog, work and params; every dispatch in one command encoder, one compute pass per stage; one copy of the work buffer (and in
// verify mode the segments' amplitudes) into one readback buffer; one mapAsync. A plan run again (same hash) stays resident:
// nothing is uploaded, the work buffer is reset from a GPU-side copy. run(plan bytes) -> { bytes: the readback, telemetry }.
export async function makePipeline(device, wgsl) {
  const module = device.createShaderModule({ code: wgsl });
  const ci = module.getCompilationInfo ? await module.getCompilationInfo() : { messages: [] };
  const errs = ci.messages.filter(m => m.type === 'error');
  if (errs.length) throw new Error('WGSL: ' + errs.map(m => `${m.lineNum}:${m.linePos} ${m.message}`).join('; '));
  const C = GPUShaderStage.COMPUTE, U = GPUBufferUsage, rw = { type: 'storage' };
  const layout = device.createBindGroupLayout({ entries: [{ binding: 0, visibility: C, buffer: rw }, { binding: 1, visibility: C, buffer: rw },
    { binding: 2, visibility: C, buffer: { type: 'read-only-storage' } }, { binding: 3, visibility: C, buffer: rw }, { binding: 4, visibility: C, buffer: { type: 'uniform', hasDynamicOffset: true } }] });
  const pipeline = device.createComputePipeline({ layout: device.createPipelineLayout({ bindGroupLayouts: [layout] }), compute: { module, entryPoint: 'main' } });
  const ts = device.features.has('timestamp-query'), qs = ts ? device.createQuerySet({ type: 'timestamp', count: 8 }) : null;
  const qbuf = ts ? device.createBuffer({ size: 256, usage: U.QUERY_RESOLVE | U.COPY_SRC }) : null;
  const pool = new Map(), size2 = n => { let s = 256; while (s < n) s *= 2; return s; };
  const totals = { runs: 0, uploads: 0, upload_bytes: 0, readbacks: 0, readback_bytes: 0, dispatches: 0, submits: 0, buffers_created: 0, buffers_reused: 0, resident_hits: 0 };
  let res = null;  // the resident plan's buffers
  const take = (n, usage, c) => {
    const k = usage + ':' + size2(n), l = pool.get(k);
    if (l && l.length) { c.buffers_reused++; return l.pop(); }
    c.buffers_created++;
    return device.createBuffer({ size: size2(n), usage });
  };
  const release = r => { for (const [b, u] of r.owned) { const k = u + ':' + b.size; if (!pool.has(k)) pool.set(k, []); pool.get(k).push(b); } };
  async function run(plan) {
    const h = new Uint32Array(plan.buffer, plan.byteOffset, 32), hash = h[2] + ':' + h[3];
    const [ndisp, progW, workW, amps, ncopy, rbBytes] = [h[5], h[7], h[8], h[9], h[10], h[11]], [oD, oC, oP, oW, oS, end] = h.subarray(15, 21);
    const c = { uploads: 0, upload_bytes: 0, readbacks: 0, readback_bytes: 0, dispatches: 0, compute_passes: 0, submits: 0, map_async: 0, buffers_created: 0, buffers_reused: 0, resident_hit: false };
    const enc = device.createCommandEncoder();
    let up = null;
    if (res && res.hash === hash) c.resident_hit = true;
    else {
      if (res) release(res);
      const r = { hash, owned: [] }, own = (n, u) => { const b = take(n, u, c); r.owned.push([b, u]); return b; };
      r.sa = own(amps * 8, U.STORAGE | U.COPY_SRC); r.sb = own(amps * 8, U.STORAGE | U.COPY_SRC);
      r.prog = own(progW * 4, U.STORAGE | U.COPY_DST); r.work = own(workW * 4, U.STORAGE | U.COPY_SRC | U.COPY_DST);
      r.work0 = own(workW * 4, U.COPY_SRC | U.COPY_DST); r.params = own(end - oS, U.UNIFORM | U.COPY_DST);
      r.rbAt = Math.ceil(rbBytes / 256) * 256;
      r.rb = own(r.rbAt + 64, U.MAP_READ | U.COPY_DST);
      // The one upload: prog, work and params are contiguous in the plan.
      up = device.createBuffer({ size: end - oP, usage: U.MAP_WRITE | U.COPY_SRC, mappedAtCreation: true });
      new Uint8Array(up.getMappedRange()).set(plan.subarray(oP, end));
      up.unmap();
      c.uploads++; c.upload_bytes += end - oP; c.buffers_created++;
      enc.copyBufferToBuffer(up, 0, r.prog, 0, progW * 4);
      enc.copyBufferToBuffer(up, oW - oP, r.work0, 0, workW * 4);
      enc.copyBufferToBuffer(up, oS - oP, r.params, 0, end - oS);
      r.group = device.createBindGroup({ layout, entries: [{ binding: 0, resource: { buffer: r.sa, size: amps * 8 } }, { binding: 1, resource: { buffer: r.sb, size: amps * 8 } },
        { binding: 2, resource: { buffer: r.prog, size: progW * 4 } }, { binding: 3, resource: { buffer: r.work, size: workW * 4 } }, { binding: 4, resource: { buffer: r.params, size: 64 } }] });
      res = r;
    }
    enc.copyBufferToBuffer(res.work0, 0, res.work, 0, workW * 4);
    const d = new Uint32Array(plan.buffer, plan.byteOffset + oD, ndisp * 4), stages = [];
    for (let i = 0; i < ndisp;) {
      const stage = d[4 * i + 3];
      stages.push(stage);
      const pass = enc.beginComputePass(ts ? { timestampWrites: { querySet: qs, beginningOfPassWriteIndex: 2 * stage, endOfPassWriteIndex: 2 * stage + 1 } } : undefined);
      pass.setPipeline(pipeline);
      for (; i < ndisp && d[4 * i + 3] === stage; i++) { pass.setBindGroup(0, res.group, [d[4 * i] * 256]); pass.dispatchWorkgroups(d[4 * i + 1], d[4 * i + 2]); c.dispatches++; }
      pass.end();
      c.compute_passes++;
    }
    const cp = new Uint32Array(plan.buffer, plan.byteOffset + oC, ncopy * 4), src = [res.work, res.sa, res.sb];
    for (let k = 0; k < ncopy; k++) enc.copyBufferToBuffer(src[cp[4 * k]], cp[4 * k + 1], res.rb, cp[4 * k + 2], cp[4 * k + 3]);
    if (ts) { enc.resolveQuerySet(qs, 0, 8, qbuf, 0); enc.copyBufferToBuffer(qbuf, 0, res.rb, res.rbAt, 64); }
    device.pushErrorScope('validation');
    const t0 = performance.now();
    device.queue.submit([enc.finish()]);
    c.submits++;
    const span = ts ? res.rbAt + 64 : rbBytes;
    await res.rb.mapAsync(GPUMapMode.READ, 0, span);
    const ms = performance.now() - t0;
    c.map_async++; c.readbacks++; c.readback_bytes += span;
    const bytes = new Uint8Array(res.rb.getMappedRange(0, rbBytes).slice(0));
    let stages_ms = null;
    if (ts) {
      const t = new BigUint64Array(res.rb.getMappedRange(res.rbAt, 64).slice(0));
      stages_ms = [0, 1, 2, 3].map(s => stages.includes(s) && t[2 * s + 1] >= t[2 * s] ? Number(t[2 * s + 1] - t[2 * s]) / 1e6 : null);
    }
    res.rb.unmap();
    if (up) up.destroy();
    const err = await device.popErrorScope();
    if (err) throw new Error('WebGPU: ' + err.message);
    totals.runs++;
    for (const k of ['uploads', 'upload_bytes', 'readbacks', 'readback_bytes', 'dispatches', 'submits', 'buffers_created', 'buffers_reused']) totals[k] += c[k];
    totals.resident_hits += c.resident_hit ? 1 : 0;
    return { bytes, telemetry: { ms, ...c, timestamps: ts, stages_ms, crossOriginIsolated: !!globalThis.crossOriginIsolated, totals: { ...totals } } };
  }
  return { run, totals: () => ({ ...totals }) };
}
