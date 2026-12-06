// Cross-origin isolation for static hosting. The threaded engine (meaning-core.mjs) needs SharedArrayBuffer, which browsers
// only give a cross-origin isolated page: one served with Cross-Origin-Opener-Policy: same-origin and
// Cross-Origin-Embedder-Policy: require-corp. Static hosts such as GitHub Pages cannot set headers, so this file, loaded by the
// page as a plain script, registers itself as a service worker that adds them to every response of its scope, then reloads
// the page once so the worker serves it. A server that sends the headers itself needs none of this (the page is already
// isolated and nothing is registered). Without service workers (or if the reload did not isolate the page), meaning.js loads
// the single-threaded build instead: the same engine, without parallel workers.
if (typeof window === 'undefined') {
  self.addEventListener('install', () => self.skipWaiting());
  self.addEventListener('activate', event => event.waitUntil(self.clients.claim()));
  self.addEventListener('fetch', event => {
    const req = event.request;
    if (req.cache === 'only-if-cached' && req.mode !== 'same-origin') return;
    event.respondWith(fetch(req).then(res => {
      if (res.status === 0) return res;  // opaque: cannot be rewritten
      const headers = new Headers(res.headers);
      headers.set('Cross-Origin-Opener-Policy', 'same-origin');
      headers.set('Cross-Origin-Embedder-Policy', 'require-corp');
      headers.set('Cross-Origin-Resource-Policy', 'same-origin');
      return new Response(res.body, { status: res.status, statusText: res.statusText, headers });
    }));
  });
} else if (!window.crossOriginIsolated && window.isSecureContext && 'serviceWorker' in navigator) {
  const once = 'coi-reloaded';
  navigator.serviceWorker.register(document.currentScript.src).then(reg => {
    // Reload once the worker controls the page; never loop if isolation still fails (the fallback build runs then).
    const reload = () => { if (!sessionStorage.getItem(once)) { sessionStorage.setItem(once, '1'); location.reload(); } };
    if (navigator.serviceWorker.controller) reload();
    else navigator.serviceWorker.addEventListener('controllerchange', reload);
    reg.update();
  }, err => console.warn('coi: service worker not registered, running single-threaded', err));
} else if (window.crossOriginIsolated) sessionStorage.removeItem('coi-reloaded');
