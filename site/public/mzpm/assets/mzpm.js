/* ==========================================================================
   mzpm Cloud — shared client library (vanilla JS, no dependencies)
   Talks to the registry REST API at /mzpm/api.
   All rendering is XSS-safe: DOM APIs / textContent everywhere, except the
   markdown-lite renderer which escapes HTML *before* any tag generation and
   only emits http(s) links.
   ========================================================================== */
(function () {
  'use strict';

  var API_BASE = '/mzpm/api';

  /* ------------------------------------------------------------------
     Tiny DOM + format helpers
  ------------------------------------------------------------------ */
  function $(sel, root) { return (root || document).querySelector(sel); }
  function $$(sel, root) { return Array.prototype.slice.call((root || document).querySelectorAll(sel)); }

  function el(tag, props) {
    var children = Array.prototype.slice.call(arguments, 2);
    var node = document.createElement(tag);
    if (props) {
      Object.keys(props).forEach(function (k) {
        var v = props[k];
        if (v === null || v === undefined || v === false) return;
        if (k === 'class') node.className = v;
        else if (k === 'text') node.textContent = v;
        else if (k === 'html') node.innerHTML = v; /* trusted static markup only (icons) */
        else if (k === 'dataset') Object.keys(v).forEach(function (d) { node.dataset[d] = v[d]; });
        else if (k.indexOf('on') === 0 && typeof v === 'function') node.addEventListener(k.slice(2), v);
        else if (k === 'style' && typeof v === 'object') Object.assign(node.style, v);
        else node.setAttribute(k, v === true ? '' : String(v));
      });
    }
    children.forEach(function flatten(c) {
      if (c === null || c === undefined || c === false) return;
      if (Array.isArray(c)) { c.forEach(flatten); return; }
      node.append(c.nodeType ? c : document.createTextNode(String(c)));
    });
    return node;
  }

  function esc(s) {
    return String(s == null ? '' : s)
      .replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;').replace(/'/g, '&#39;');
  }

  function fmtNum(n) {
    if (n === null || n === undefined || isNaN(Number(n))) return '—';
    return Number(n).toLocaleString('en-US');
  }

  function fmtBytes(n) {
    if (n === null || n === undefined || isNaN(Number(n)) || Number(n) < 0) return '—';
    var v = Number(n);
    if (v < 1024) return v + ' B';
    var units = ['KB', 'MB', 'GB', 'TB'];
    var i = -1;
    do { v /= 1024; i++; } while (v >= 1024 && i < units.length - 1);
    return (v >= 100 ? Math.round(v) : v.toFixed(1)) + ' ' + units[i];
  }

  function fmtDate(iso) {
    if (!iso) return '—';
    var d = new Date(iso);
    if (isNaN(d.getTime())) return '—';
    return d.toLocaleDateString('en-US', { year: 'numeric', month: 'short', day: 'numeric' });
  }

  function fmtDateTime(iso) {
    if (!iso) return '—';
    var d = new Date(iso);
    if (isNaN(d.getTime())) return '—';
    return d.toLocaleDateString('en-US', { year: 'numeric', month: 'short', day: 'numeric' }) +
      ', ' + d.toLocaleTimeString('en-US', { hour: '2-digit', minute: '2-digit', hour12: false });
  }

  function fmtAgo(iso) {
    if (!iso) return '—';
    var d = new Date(iso);
    if (isNaN(d.getTime())) return '—';
    var s = Math.floor((Date.now() - d.getTime()) / 1000);
    if (s < 45) return 'just now';
    var units = [['year', 31536000], ['month', 2592000], ['week', 604800], ['day', 86400], ['hour', 3600], ['minute', 60]];
    for (var i = 0; i < units.length; i++) {
      var name = units[i][0], size = units[i][1];
      if (s >= size) {
        var n = Math.floor(s / size);
        return n + ' ' + name + (n === 1 ? '' : 's') + ' ago';
      }
    }
    return 'just now';
  }

  function debounce(fn, ms) {
    var t = null;
    return function () {
      var args = arguments, self = this;
      if (t) clearTimeout(t);
      t = setTimeout(function () { t = null; fn.apply(self, args); }, ms);
    };
  }

  function qsParam(name) {
    return new URLSearchParams(location.search).get(name);
  }

  function updateQuery(patch, replace) {
    var u = new URL(location.href);
    Object.keys(patch).forEach(function (k) {
      if (patch[k] === null || patch[k] === undefined || patch[k] === '') u.searchParams.delete(k);
      else u.searchParams.set(k, patch[k]);
    });
    history[replace ? 'replaceState' : 'pushState']({}, '', u.pathname + (u.search || '') + (u.hash || ''));
  }

  /* ------------------------------------------------------------------
     Inline SVG icons (static, trusted strings)
  ------------------------------------------------------------------ */
  function svg(paths, size) {
    return '<svg xmlns="http://www.w3.org/2000/svg" width="' + (size || 16) + '" height="' + (size || 16) +
      '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">' + paths + '</svg>';
  }
  var I = {
    menu: svg('<path d="M4 5h16"/><path d="M4 12h16"/><path d="M4 19h16"/>', 22),
    search: svg('<circle cx="11" cy="11" r="8"/><path d="m21 21-4.34-4.34"/>'),
    copy: svg('<rect width="13" height="13" x="9" y="9" rx="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/>'),
    check: svg('<path d="M20 6 9 17l-5-5"/>'),
    checkCircle: svg('<path d="M22 11.08V12a10 10 0 1 1-5.93-9.14"/><path d="m9 11 3 3L22 4"/>'),
    x: svg('<path d="M18 6 6 18"/><path d="m6 6 12 12"/>'),
    xCircle: svg('<circle cx="12" cy="12" r="10"/><path d="m15 9-6 6"/><path d="m9 9 6 6"/>'),
    arrowRight: svg('<path d="M5 12h14"/><path d="m12 5 7 7-7 7"/>', 13),
    arrowUpRight: svg('<path d="M7 7h10v10"/><path d="M7 17 17 7"/>', 13),
    package: svg('<path d="M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z"/><path d="m3.3 7 8.7 5 8.7-5"/><path d="M12 22V12"/>'),
    download: svg('<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="7 10 12 15 17 10"/><line x1="12" x2="12" y1="3" y2="15"/>'),
    user: svg('<path d="M19 21v-2a4 4 0 0 0-4-4H9a4 4 0 0 0-4 4v2"/><circle cx="12" cy="7" r="4"/>'),
    users: svg('<path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2"/><circle cx="9" cy="7" r="4"/><path d="M22 21v-2a4 4 0 0 0-3-3.87"/><path d="M16 3.13a4 4 0 0 1 0 7.75"/>'),
    clock: svg('<circle cx="12" cy="12" r="10"/><polyline points="12 6 12 12 16 14"/>'),
    shield: svg('<path d="M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z"/><path d="m9 12 2 2 4-4"/>'),
    shieldAlert: svg('<path d="M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z"/><path d="M12 8v4"/><path d="M12 16h.01"/>'),
    lock: svg('<rect width="18" height="11" x="3" y="11" rx="2" ry="2"/><path d="M7 11V7a5 5 0 0 1 10 0v4"/>'),
    key: svg('<path d="m15.5 7.5 2.3 2.3a1 1 0 0 0 1.4 0l2.1-2.1a1 1 0 0 0 0-1.4L19 4"/><path d="m21 2-9.6 9.6"/><circle cx="7.5" cy="15.5" r="5.5"/>'),
    alert: svg('<path d="m21.73 18-8-14a2 2 0 0 0-3.48 0l-8 14A2 2 0 0 0 4 21h16a2 2 0 0 0 1.73-3Z"/><path d="M12 9v4"/><path d="M12 17h.01"/>'),
    info: svg('<circle cx="12" cy="12" r="10"/><path d="M12 16v-4"/><path d="M12 8h.01"/>'),
    terminal: svg('<polyline points="4 17 10 11 4 5"/><line x1="12" x2="20" y1="19" y2="19"/>'),
    trash: svg('<path d="M3 6h18"/><path d="M19 6v14c0 1-1 2-2 2H7c-1 0-2-1-2-2V6"/><path d="M8 6V4c0-1 1-2 2-2h4c1 0 2 1 2 2v2"/>'),
    logout: svg('<path d="M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4"/><polyline points="16 17 21 12 16 7"/><line x1="21" x2="9" y1="12" y2="12"/>'),
    book: svg('<path d="M12 5v16"/><path d="M20.001 19A2 2 0 0022 17V5a2 2 0 00-1.999-2L16 3.002A5 5 0 0012 5a5 5 0 00-4-2H4a2 2 0 00-2 2v12a2 2 0 001.999 2H8a5 5 0 014 2 5 5 0 014-2z"/>', 18),
    upload: svg('<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4"/><polyline points="17 8 12 3 7 8"/><line x1="12" x2="12" y1="3" y2="15"/>'),
    chevDown: svg('<path d="m6 9 6 6 6-6"/>'),
    mail: svg('<rect width="20" height="16" x="2" y="4" rx="2"/><path d="m22 7-8.97 5.7a1.94 1.94 0 0 1-2.06 0L2 7"/>'),
    sliders: svg('<line x1="4" x2="4" y1="21" y2="14"/><line x1="4" x2="4" y1="10" y2="3"/><line x1="12" x2="12" y1="21" y2="12"/><line x1="12" x2="12" y1="8" y2="3"/><line x1="20" x2="20" y1="21" y2="16"/><line x1="20" x2="20" y1="12" y2="3"/><line x1="2" x2="6" y1="14" y2="14"/><line x1="10" x2="14" y1="8" y2="8"/><line x1="18" x2="22" y1="16" y2="16"/>', 14),
    tag: svg('<path d="M12.586 2.586A2 2 0 0 0 11.172 2H4a2 2 0 0 0-2 2v7.172a2 2 0 0 0 .586 1.414l8.704 8.704a2.426 2.426 0 0 0 3.42 0l6.58-6.58a2.426 2.426 0 0 0 0-3.42z"/><circle cx="7.5" cy="7.5" r=".5" fill="currentColor"/>', 14),
    spinner: '<svg class="spin" xmlns="http://www.w3.org/2000/svg" width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M21 12a9 9 0 1 1-6.219-8.56"/></svg>',
    searchX: svg('<circle cx="11" cy="11" r="8"/><path d="m21 21-4.34-4.34"/><path d="m11 8 0 6"/><path d="M8 11h6"/>', 34),
    boxX: svg('<path d="M21 8a2 2 0 0 0-1-1.73l-7-4a2 2 0 0 0-2 0l-7 4A2 2 0 0 0 3 8v8a2 2 0 0 0 1 1.73l7 4a2 2 0 0 0 2 0l7-4A2 2 0 0 0 21 16Z"/><path d="m3.3 7 8.7 5 8.7-5"/><path d="M12 22V12"/><path d="m17 13-5 5-5-5"/>', 34),
    wrench: svg('<path d="M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.77-3.77a6 6 0 0 1-7.94 7.94l-6.91 6.91a2.12 2.12 0 0 1-3-3l6.91-6.91a6 6 0 0 1 7.94-7.94l-3.76 3.76z"/>', 34)
  };

  /* ------------------------------------------------------------------
     Toasts
  ------------------------------------------------------------------ */
  var toastWrap = null;
  function toast(message, type, ms) {
    if (!toastWrap) { toastWrap = el('div', { class: 'toast-wrap' }); document.body.append(toastWrap); }
    type = type || 'info';
    var icon = type === 'success' ? I.checkCircle : type === 'error' ? I.xCircle : I.info;
    var t = el('div', {
      class: 'toast toast-' + type,
      role: type === 'error' ? 'alert' : 'status',
      html: icon
    }, el('span', { text: message }));
    t.addEventListener('click', function () { dismiss(); });
    toastWrap.append(t);
    var timer = setTimeout(dismiss, ms || (type === 'error' ? 6000 : 4200));
    function dismiss() {
      if (!t.parentNode) return;
      clearTimeout(timer);
      t.classList.add('leaving');
      setTimeout(function () { t.remove(); }, 220);
    }
    return dismiss;
  }

  /* ------------------------------------------------------------------
     Clipboard
  ------------------------------------------------------------------ */
  function copyText(text) {
    function fallback() {
      var ta = el('textarea', { class: 'visually-hidden', 'aria-hidden': 'true' });
      ta.value = text;
      document.body.append(ta);
      ta.select();
      var ok = false;
      try { ok = document.execCommand('copy'); } catch (e) { ok = false; }
      ta.remove();
      return ok;
    }
    if (navigator.clipboard && navigator.clipboard.writeText) {
      return navigator.clipboard.writeText(text).then(function () { return true; }, function () { return fallback(); });
    }
    return Promise.resolve(fallback());
  }

  /* Copy buttons — event delegation for [data-copy] and [data-copy-target] */
  document.addEventListener('click', function (e) {
    var btn = e.target.closest('[data-copy],[data-copy-target]');
    if (!btn) return;
    var text = '';
    if (btn.hasAttribute('data-copy')) {
      text = btn.getAttribute('data-copy');
    } else {
      var sel = btn.getAttribute('data-copy-target');
      var scope = btn.closest('[data-copy-scope]') || document;
      var target = sel && scope ? scope.querySelector(sel) : null;
      if (!target) return;
      text = (target.tagName === 'INPUT' || target.tagName === 'TEXTAREA') ? target.value : target.textContent;
    }
    if (!text) return;
    copyText(text).then(function (ok) {
      if (!ok) { toast('Copy failed — select the text manually.', 'error'); return; }
      var prev = btn.getAttribute('aria-label');
      btn.classList.add('copied');
      var oldHtml = btn.innerHTML;
      btn.innerHTML = I.check;
      setTimeout(function () { btn.innerHTML = oldHtml; btn.classList.remove('copied'); }, 1400);
      toast(prev ? prev.replace(/^Copy /, 'Copied ') : 'Copied to clipboard.', 'success', 2200);
    });
  });

  /* ------------------------------------------------------------------
     markdown-lite renderer (escape first — never trusts input)
     Supports: headings, bold/italic, inline code, fenced code, links
     (http/https only), ordered/unordered lists, blockquotes, hr,
     paragraphs with preserved line breaks.
  ------------------------------------------------------------------ */
  function mdInline(text) {
    var codes = [];
    text = text.replace(/`([^`\n]+)`/g, function (m, c) {
      codes.push(c);
      return '\u0000' + (codes.length - 1) + '\u0000';
    });
    text = text.replace(/\[([^\]]+)\]\((https?:\/\/[^)\s]+)\)/g, function (m, label, url) {
      return '<a href="' + url + '" target="_blank" rel="noopener noreferrer nofollow">' + label + '</a>';
    });
    text = text.replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>');
    text = text.replace(/__([^_]+)__/g, '<strong>$1</strong>');
    text = text.replace(/(^|[\s(>])\*([^*\s][^*]*?)\*/g, '$1<em>$2</em>');
    text = text.replace(/(^|[\s(>])_([^_\s][^_]*?)_/g, '$1<em>$2</em>');
    text = text.replace(/\u0000(\d+)\u0000/g, function (m, i) { return '<code>' + codes[Number(i)] + '</code>'; });
    return text;
  }

  function md(src) {
    var text = esc(String(src == null ? '' : src)).replace(/\r\n?/g, '\n');
    var lines = text.split('\n');
    var out = [];
    var para = [];
    var list = null;
    var fence = false;
    var fenceLang = '';
    var fenceLines = [];

    function flushPara() {
      if (para.length) { out.push('<p>' + para.map(mdInline).join('<br>') + '</p>'); para = []; }
    }
    function flushList() {
      if (list) {
        out.push('<' + list.tag + '>' + list.items.map(function (i) { return '<li>' + mdInline(i) + '</li>'; }).join('') + '</' + list.tag + '>');
        list = null;
      }
    }
    function closeFence() {
      out.push('<div class="md-code-wrap" data-copy-scope><div class="code-fence-top"><span>' +
        (fenceLang || 'code') + '</span><button type="button" class="copy-button" data-copy-target="code" aria-label="Copy code">' +
        I.copy + '</button></div><pre><code>' + fenceLines.join('\n') + '</code></pre></div>');
      fence = false; fenceLang = ''; fenceLines = [];
    }

    for (var i = 0; i < lines.length; i++) {
      var line = lines[i];
      if (fence) {
        if (/^\s*```/.test(line)) closeFence();
        else fenceLines.push(line);
        continue;
      }
      var fm = line.match(/^\s*```(\S*)\s*$/);
      if (fm) { flushPara(); flushList(); fence = true; fenceLang = fm[1] || ''; continue; }
      var hm = line.match(/^\s{0,3}(#{1,6})\s+(.*?)\s*#*\s*$/);
      if (hm) { flushPara(); flushList(); var lvl = Math.min(hm[1].length + 1, 5); out.push('<h' + lvl + '>' + mdInline(hm[2]) + '</h' + lvl + '>'); continue; }
      if (/^\s*(?:-{3,}|\*{3,})\s*$/.test(line)) { flushPara(); flushList(); out.push('<hr>'); continue; }
      var qm = line.match(/^\s*&gt;\s?(.*)$/);
      if (qm) { flushPara(); flushList(); out.push('<blockquote>' + mdInline(qm[1]) + '</blockquote>'); continue; }
      var ul = line.match(/^\s*[-*+]\s+(.*)$/);
      var ol = line.match(/^\s*\d+[.)]\s+(.*)$/);
      if (ul || ol) {
        flushPara();
        var tag = ul ? 'ul' : 'ol';
        if (!list || list.tag !== tag) { flushList(); list = { tag: tag, items: [] }; }
        list.items.push(ul ? ul[1] : ol[1]);
        continue;
      }
      if (/^\s*$/.test(line)) { flushPara(); flushList(); continue; }
      flushList();
      para.push(line);
    }
    if (fence) closeFence();
    flushPara();
    flushList();
    return out.join('\n');
  }

  /* ------------------------------------------------------------------
     API fetch wrapper
  ------------------------------------------------------------------ */
  function mzpmFetch(path, opts) {
    opts = opts || {};
    var init = {
      method: opts.method || 'GET',
      credentials: 'same-origin',
      headers: Object.assign({}, opts.headers || {})
    };
    if (opts.body !== undefined && opts.body !== null) {
      var b = opts.body;
      var isRaw = b instanceof Blob || b instanceof FormData || b instanceof ArrayBuffer ||
        (typeof Uint8Array !== 'undefined' && b instanceof Uint8Array) ||
        (typeof File !== 'undefined' && b instanceof File);
      var isJson = !isRaw && typeof b === 'object';
      var isString = typeof b === 'string';
      if (isJson) { init.body = JSON.stringify(b); init.headers['Content-Type'] = init.headers['Content-Type'] || 'application/json'; }
      else if (isString && !init.headers['Content-Type']) { init.body = b; init.headers['Content-Type'] = 'application/json'; }
      else { init.body = b; }
    }
    var res;
    try {
      res = fetch(API_BASE + path, init);
    } catch (err) {
      return Promise.reject({ code: 'network_error', message: 'Could not reach the registry. Check your connection and try again.', status: 0 });
    }
    return res.then(function (r) {
      res = r;
      var ctype = r.headers.get('content-type') || '';
      if (ctype.indexOf('application/json') !== -1) return r.json().catch(function () { return null; });
      return r.text().catch(function () { return null; });
    }, function (err) {
      throw { code: 'network_error', message: 'Could not reach the registry. Check your connection and try again.', status: 0 };
    }).then(function (data) {
      if (!res.ok) {
        var code = 'http_error';
        var message = '';
        if (data && typeof data === 'object') { code = data.error || code; message = data.message || ''; }
        else if (typeof data === 'string' && data) { message = data.slice(0, 240); }
        if (!message) message = 'Request failed with status ' + res.status + '.';
        throw { code: code, message: message, status: res.status };
      }
      return data;
    });
  }

  /* ------------------------------------------------------------------
     Auth state (in memory only — never localStorage)
  ------------------------------------------------------------------ */
  var auth = { user: null, loaded: false, ready: null };

  function userName(user) { return user && user.username ? String(user.username) : null; }

  function renderAuthUI(user) {
    var link = $('#mzpm-auth-link');
    var actions = link ? link.parentNode : $('.header-actions');
    var chip = $('.mzpm-user-chip');
    var logoutBtn = $('.mzpm-logout');

    if (user) {
      var uname = userName(user);
      if (link) { link.textContent = 'Dashboard'; link.setAttribute('href', '/mzpm/dashboard'); }
      if (actions) {
        if (!chip) {
          chip = el('a', { class: 'mzpm-user-chip', href: '/mzpm/dashboard', html: I.user }, document.createTextNode('@' + uname));
          logoutBtn = el('button', { class: 'mzpm-logout', type: 'button', title: 'Sign out', 'aria-label': 'Sign out', html: I.logout });
          logoutBtn.addEventListener('click', doLogout);
          if (link) actions.insertBefore(chip, link); else actions.append(chip);
          if (link) actions.insertBefore(logoutBtn, link);
        } else {
          chip.textContent = '';
          chip.append(el('span', { html: I.user }));
          chip.append(document.createTextNode('@' + uname));
        }
      }
    } else {
      if (chip) chip.remove();
      if (logoutBtn) logoutBtn.remove();
      if (link) { link.textContent = 'Sign in'; link.setAttribute('href', '/mzpm/login'); }
    }

    /* mobile drawer auth area */
    var drawerAuth = $('#mzpm-drawer-auth');
    if (drawerAuth) {
      drawerAuth.textContent = '';
      if (user) {
        drawerAuth.append(
          el('a', { href: '/mzpm/dashboard', text: 'Dashboard (' + '@' + userName(user) + ')' }),
          el('a', { href: '/mzpm/settings', text: 'Account settings' }),
          el('a', { href: '#', text: 'Sign out', onclick: function (e) { e.preventDefault(); doLogout(); } })
        );
      } else {
        drawerAuth.append(
          el('a', { href: '/mzpm/login', text: 'Sign in' }),
          el('a', { href: '/mzpm/register', text: 'Create account' })
        );
      }
    }
  }

  function doLogout() {
    var finish = function () {
      auth.user = null;
      auth.loaded = true;
      renderAuthUI(null);
      toast('Signed out.', 'info');
      if (/\/mzpm\/(dashboard|settings)\/?$/.test(location.pathname)) {
        location.replace('/mzpm/');
      }
    };
    var p;
    try { p = mzpmFetch('/v1/logout', { method: 'POST' }); } catch (e) { p = null; }
    Promise.resolve(p).then(finish, finish);
  }

  auth.ready = (function () {
    return mzpmFetch('/v1/account').then(
      function (acc) { auth.user = (acc && acc.username) ? acc : null; },
      function () { auth.user = null; }
    ).then(function () {
      auth.loaded = true;
      renderAuthUI(auth.user);
      document.dispatchEvent(new CustomEvent('mzpm:auth', { detail: auth.user }));
      return auth.user;
    });
  })();

  auth.require = function (nextPath) {
    return auth.ready.then(function (user) {
      if (!user) {
        location.replace('/mzpm/login?next=' + encodeURIComponent(nextPath || location.pathname + location.search));
        return null;
      }
      return user;
    });
  };

  auth.refresh = function () {
    return mzpmFetch('/v1/account').then(function (acc) {
      auth.user = (acc && acc.username) ? acc : null;
      renderAuthUI(auth.user);
      document.dispatchEvent(new CustomEvent('mzpm:auth', { detail: auth.user }));
      return auth.user;
    }, function () {
      auth.user = null;
      renderAuthUI(null);
      return null;
    });
  };

  /* ------------------------------------------------------------------
     Header wiring: active nav + mobile drawer
  ------------------------------------------------------------------ */
  function initHeader() {
    var path = location.pathname.replace(/\/index\.html$/, '');
    if (path.length > 1 && path.charAt(path.length - 1) === '/') path = path.slice(0, -1);
    $$('.desktop-nav a').forEach(function (a) {
      var href = a.getAttribute('href').replace(/\/$/, '');
      if (href && (path === href || path.indexOf(href + '/') === 0)) a.classList.add('active');
    });
    var toggle = $('.mobile-toggle');
    var menu = $('#mzpm-mobile-menu');
    if (toggle && menu) {
      toggle.addEventListener('click', function () {
        var open = menu.classList.toggle('open');
        toggle.setAttribute('aria-expanded', open ? 'true' : 'false');
        toggle.setAttribute('aria-label', open ? 'Close menu' : 'Open menu');
      });
      menu.addEventListener('click', function (e) {
        if (e.target.closest('a') && e.target.getAttribute('href') !== '#') {
          menu.classList.remove('open');
          toggle.setAttribute('aria-expanded', 'false');
        }
      });
      document.addEventListener('keydown', function (e) {
        if (e.key === 'Escape' && menu.classList.contains('open')) {
          menu.classList.remove('open');
          toggle.setAttribute('aria-expanded', 'false');
          toggle.focus();
        }
      });
    }
  }

  /* ------------------------------------------------------------------
     Docs sidebar filter (auto-wired when present)
  ------------------------------------------------------------------ */
  function initDocsFilter() {
    var input = $('#docs-filter');
    var nav = $('.docs-nav');
    if (!input || !nav) return;
    var links = $$('.docs-nav a', nav);
    input.addEventListener('input', function () {
      var q = input.value.trim().toLowerCase();
      links.forEach(function (a) {
        var hay = (a.textContent + ' ' + (a.getAttribute('data-keywords') || '')).toLowerCase();
        a.classList.toggle('hidden-by-filter', q !== '' && hay.indexOf(q) === -1);
      });
      $$('.side-title', nav.parentNode).forEach(function () { });
    });
  }

  /* Scrollspy for docs sidebar */
  function initScrollSpy() {
    var nav = $('.docs-nav');
    var sections = $$('.doc-section[id]');
    if (!nav || !sections.length) return;
    var links = {};
    $$('.docs-nav a', nav).forEach(function (a) {
      var id = (a.getAttribute('href') || '').split('#')[1];
      if (id) links[id] = a;
    });
    if (!('IntersectionObserver' in window)) return;
    var current = null;
    var io = new IntersectionObserver(function (entries) {
      entries.forEach(function (entry) {
        if (entry.isIntersecting) current = entry.target.id;
      });
      Object.keys(links).forEach(function (id) { links[id].classList.toggle('active', id === current); });
    }, { rootMargin: '-110px 0px -60% 0px', threshold: 0 });
    sections.forEach(function (s) { io.observe(s); });
  }

  /* ------------------------------------------------------------------
     Form validation helpers
  ------------------------------------------------------------------ */
  var RE_USERNAME = /^[a-z0-9_-]{2,39}$/;
  var RE_EMAIL = /^[^\s@]+@[^\s@]+\.[^\s@]{2,}$/;
  var RESERVED_NAMES = ['admin', 'api', 'root', 'support', 'security', 'official', 'team', 'mozhi', 'mzpm',
    'registry', 'null', 'system', 'www', 'dashboard', 'settings', 'login', 'register', 'profile',
    'packages', 'publish', 'docs', 'search', 'account', 'me', 'self', 'oauth', 'webmaster'];

  function validateUsername(name) {
    if (!name) return 'Username is required.';
    if (name.length < 2 || name.length > 39) return 'Username must be 2–39 characters.';
    if (!RE_USERNAME.test(name)) return 'Use only lowercase letters, digits, "-" and "_".';
    if (RESERVED_NAMES.indexOf(name) !== -1) return '"' + name + '" is reserved.';
    return null;
  }
  function validateEmail(email) {
    if (!email) return 'Email is required.';
    if (!RE_EMAIL.test(email)) return 'Enter a valid email address.';
    return null;
  }
  function validatePassword(pw) {
    if (!pw) return 'Password is required.';
    if (pw.length < 8) return 'Password must be at least 8 characters.';
    if (!/[a-zA-Z]/.test(pw) || !/[0-9]/.test(pw)) return 'Password must contain at least one letter and one digit.';
    return null;
  }
  function validatePackageName(name) {
    if (!name) return 'Package name is required.';
    if (name.charAt(0) === '@') {
      var m = name.match(/^@([a-z0-9_-]{1,39})\/([a-z0-9_-]{1,64})$/);
      if (!m) return 'Scoped names look like @scope/pkg — lowercase letters, digits, "-" and "_".';
      return null;
    }
    if (!/^[a-z0-9_-]{1,64}$/.test(name)) return 'Unscoped names: lowercase letters, digits, "-" and "_" (max 64).';
    return null;
  }

  function setFieldState(input, err) {
    if (!input) return !!err;
    input.classList.toggle('input-invalid', !!err);
    input.classList.toggle('input-valid', !err && input.value.trim() !== '');
    var msg = input.closest('.field') ? input.closest('.field').querySelector('.field-error') : null;
    if (msg) { msg.textContent = err || ''; msg.style.display = err ? 'block' : 'none'; }
    return !err;
  }

  function showFormError(box, code, message) {
    if (!box) return;
    box.innerHTML = '';
    box.append(el('span', { html: I.alert }));
    var txt = el('span');
    if (code) txt.append(el('strong', { text: code + ' — ' }));
    txt.append(document.createTextNode(message || 'Something went wrong.'));
    box.append(txt);
    box.classList.add('show');
  }
  function hideFormError(box) { if (box) box.classList.remove('show'); }

  /* ------------------------------------------------------------------
     Shared card builders
  ------------------------------------------------------------------ */
  function packageCard(p) {
    var name = p.name || '';
    var href = '/mzpm/packages/' + name.replace(/^@/, '@'); /* scoped names stay as two path segments */
    var meta = el('div', { class: 'pkg-card-meta' },
      el('span', { html: I.tag, text: ' ' + (p.version || '—') }),
      el('span', { html: I.user, text: ' ' + (p.publisher || '—') }),
      el('span', { html: I.download, text: ' ' + fmtNum(p.downloads) })
    );
    return el('a', { class: 'pkg-card mzpm-card-hover', href: href },
      el('div', { class: 'pkg-card-top' },
        el('span', { class: 'pkg-card-name', html: I.package }, document.createTextNode(' ' + name))
      ),
      el('p', { class: 'pkg-card-desc', text: p.description || 'No description provided.' }),
      meta
    );
  }

  function emptyState(icon, title, body, actions) {
    return el('div', { class: 'empty-state' },
      el('span', { html: icon }),
      el('h3', { text: title }),
      el('p', { text: body }),
      actions || null
    );
  }

  function skeletonCards(n, cls) {
    var frag = document.createDocumentFragment();
    for (var i = 0; i < n; i++) frag.append(el('div', { class: 'skeleton ' + (cls || 'skel-card') }));
    return frag;
  }

  function skeletonRows(n, cls) {
    var frag = document.createDocumentFragment();
    for (var i = 0; i < n; i++) frag.append(el('div', { class: 'skeleton ' + (cls || 'skel-row') }));
    return frag;
  }

  /* Scoped package names contain "/" — keep them URL-safe inside :name segments */
  function encodeName(name) { return encodeURIComponent(String(name)); }

  /* Public API */
  window.mzpm = {
    API_BASE: API_BASE,
    fetch: mzpmFetch,
    $: $,
    $$: $$,
    el: el,
    esc: esc,
    icons: I,
    toast: toast,
    copyText: copyText,
    md: md,
    fmt: {
      num: fmtNum, bytes: fmtBytes, date: fmtDate, dateTime: fmtDateTime, ago: fmtAgo
    },
    debounce: debounce,
    qs: qsParam,
    updateQuery: updateQuery,
    auth: auth,
    validate: {
      username: validateUsername, email: validateEmail, password: validatePassword,
      packageName: validatePackageName, reserved: RESERVED_NAMES
    },
    setFieldState: setFieldState,
    formError: showFormError,
    formErrorHide: hideFormError,
    packageCard: packageCard,
    emptyState: emptyState,
    skeletons: { cards: skeletonCards, rows: skeletonRows },
    encodeName: encodeName
  };

  function init() {
    initHeader();
    initDocsFilter();
    initScrollSpy();
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init);
  else init();
})();
