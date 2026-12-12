// SliceLab: loaded first on the Dig page, before any Crate-Digger script.
//
// Crate-Digger's page normally talks to its own helper program over /api/... . Inside
// SliceLab there is no helper: SliceLab serves the page itself, so this script answers
// those calls here, and passes "Send to Edit" straight to SliceLab.
//
// It also makes every request to Wikimedia Commons follow Wikimedia's rules for apps:
// say who we are (Api-User-Agent), one request at a time, wait when asked to (429 and
// Retry-After), and don't ask for the same thing twice in a few minutes.
(function () {
  'use strict';

  // ---------- Calling SliceLab ----------
  // Same protocol as JUCE's own index.js (native functions registered in DigPage.cpp).
  const waiting = new Map();
  let nextId = 0, listening = false;
  function callSliceLab(name, ...params) {
    const juce = window.__JUCE__;
    if (!juce || !juce.backend) return Promise.reject(new Error('SliceLab isn’t connected to this page.'));
    if (!listening) {
      listening = true;
      juce.backend.addEventListener('__juce__complete', ({ promiseId, result }) => {
        const done = waiting.get(promiseId);
        if (done) { waiting.delete(promiseId); done(result); }
      });
    }
    return new Promise((resolve) => {
      const id = nextId++;
      waiting.set(id, resolve);
      juce.backend.emitEvent('__juce__invoke', { name, params, resultId: id });
    });
  }
  window.SliceLab = { call: callSliceLab, info: (window.__JUCE__ && window.__JUCE__.initialisationData) || {} };
  const info = (key, fallback) => {
    const v = window.SliceLab.info[key];
    return Array.isArray(v) ? v[0] : (v == null ? fallback : v);
  };

  const json = (body, status = 200) =>
    new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } });

  function toBase64(bytes) {
    let out = '';
    for (let i = 0; i < bytes.length; i += 0x8000)
      out += String.fromCharCode.apply(null, bytes.subarray(i, i + 0x8000));
    return btoa(out);
  }

  // "Send to Edit": the page sends one JSON line (title, credit, bpm, key), a newline,
  // then the WAV. SliceLab checks it and loads it onto the Edit page.
  async function sendToSliceLab(body) {
    const bytes = new Uint8Array(await new Response(body).arrayBuffer());
    const nl = bytes.indexOf(10);
    if (nl < 0) return json({ ok: false, says: 'The sample didn’t arrive in one piece.' });
    const meta = new TextDecoder().decode(bytes.subarray(0, nl));
    const result = await callSliceLab('sliceLabSend', meta, toBase64(bytes.subarray(nl + 1)));
    return json(result && typeof result === 'object' ? result : { ok: false, says: 'SliceLab didn’t answer.' });
  }

  // ---------- Wikimedia Commons ----------
  const WIKIMEDIA_API = /^https:\/\/commons\.wikimedia\.org\/w\/api\.php/;
  const CACHE_MS = 10 * 60 * 1000, CACHE_MAX = 200;
  const cache = new Map();          // url -> { at, text }
  let queue = Promise.resolve();    // one Wikimedia request at a time
  let quietUntil = 0;               // after a 429, nothing goes out before this
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  function politeWikimedia(url, init) {
    const hit = cache.get(url);
    if (hit && Date.now() - hit.at < CACHE_MS)
      return Promise.resolve(new Response(hit.text, { status: 200, headers: { 'Content-Type': 'application/json' } }));
    const run = queue.then(async () => {
      const headers = new Headers((init && init.headers) || {});
      headers.set('Api-User-Agent', info('userAgent', 'SliceLab'));
      for (let attempt = 0; ; attempt++) {
        const wait = quietUntil - Date.now();
        if (wait > 0) await sleep(wait);
        const res = await realFetch(url, Object.assign({}, init, { headers }));
        if (res.status !== 429 && res.status !== 503) {
          if (!res.ok) return res;
          const text = await res.text();
          if (cache.size >= CACHE_MAX) cache.delete(cache.keys().next().value);
          cache.set(url, { at: Date.now(), text });
          return new Response(text, { status: res.status, headers: res.headers });
        }
        if (attempt >= 3) return res;
        const after = Number(res.headers.get('Retry-After'));
        quietUntil = Date.now() + 1000 * Math.min(60, after > 0 ? after : 5 * (attempt + 1));
      }
    });
    queue = run.catch(() => {});
    return run;
  }

  // ---------- fetch ----------
  const realFetch = window.fetch.bind(window);
  window.fetch = function (input, init) {
    const url = typeof input === 'string' ? input : (input && input.url) || String(input);
    const method = ((init && init.method) || (input && input.method) || 'GET').toUpperCase();
    const local = new URL(url, location.href);

    if (local.origin === location.origin && local.pathname.startsWith('/api/')) {
      const path = local.pathname;
      if (path === '/api/live') return Promise.resolve(json({ live: false }));
      if (path === '/api/export/status')
        return Promise.resolve(json({ ok: true, folder: null, name: null, sliceLab: true, sliceLabDig: true }));
      if (path === '/api/export/slicelab' && method === 'POST')
        return sendToSliceLab(init && init.body).catch((e) => json({ ok: false, says: e.message || String(e) }));
      // Your own sample folders come later; stems, Live and folder export aren't part of Dig.
      return Promise.resolve(json({ ok: false, says: 'Not available in SliceLab.' }, 404));
    }
    if (method === 'GET' && WIKIMEDIA_API.test(url)) return politeWikimedia(url, init);
    return realFetch(input, init);
  };
})();
