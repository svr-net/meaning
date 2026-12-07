// The QPU simulator's WebGPU backend: plumbing only. The kernel (WGSL), the encoded plan and every check come from C++
// (src/qpu.cpp, through meaning.js's qpu); this finds a device, keeps GPU buffers in a pool, uploads a plan, dispatches one
// pass per plan step (all batch items at once: workgroup_id.y is the item) and reads the amplitudes back through a staging
// buffer. Without WebGPU (no navigator.gpu, no adapter, or any error) openGPU says why and the page uses the CPU backend.
export async function openGPU() {
  const info = { backend: 'cpu-fallback', reason: '', adapter: null, limits: null, device: null };
  try {
    if (!globalThis.navigator || !navigator.gpu) { info.reason = 'navigator.gpu is not available (no WebGPU in this browser, or not a secure context)'; return info; }
    const adapter = await navigator.gpu.requestAdapter();
    if (!adapter) { info.reason = 'no WebGPU adapter'; return info; }
    const a = adapter.info || (adapter.requestAdapterInfo ? await adapter.requestAdapterInfo() : {}) || {};
    info.adapter = { vendor: a.vendor || '', architecture: a.architecture || '', device: a.device || '', description: a.description || '', fallback: !!(adapter.isFallbackAdapter || a.isFallbackAdapter) };
    const device = await adapter.requestDevice();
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
    const [, , n, B, S] = h, off = [h[10], h[11], h[12], h[13], h[14]], N = 2 ** n, bytes = B * N * 8;
    const usage = { amp: U.STORAGE | U.COPY_SRC, data: U.STORAGE | U.COPY_DST, uni: U.UNIFORM | U.COPY_DST, read: U.MAP_READ | U.COPY_DST };
    const amp = take(bytes, usage.amp), stage = take(bytes, usage.read), params = take(S * 256, usage.uni);
    const data = [0, 1, 2, 3].map(i => { const b = take(off[i + 1] - off[i], usage.data); device.queue.writeBuffer(b, 0, plan, off[i], off[i + 1] - off[i]); return b; });
    const p = new Uint32Array(S * 64);
    for (let s = 0; s < S; s++) p.set([s, n, S, B], s * 64);
    device.queue.writeBuffer(params, 0, p);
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
