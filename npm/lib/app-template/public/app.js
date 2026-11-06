// {{label}} — tap handling.
// State lives in the Mozhi backend (lib/logic.mz); this window only
// renders what the app returns. On NoxOS v0.4 the same endpoints are
// driven by the native touch surface.
'use strict';

const countEl = document.getElementById('count');

document.getElementById('tap').addEventListener('click', async () => {
  const r = await fetch('/api/tap', { method: 'POST' });
  const data = await r.json();
  countEl.textContent = data.count;
});

document.getElementById('reset').addEventListener('click', async () => {
  const r = await fetch('/api/reset', { method: 'POST' });
  const data = await r.json();
  countEl.textContent = data.count;
});
