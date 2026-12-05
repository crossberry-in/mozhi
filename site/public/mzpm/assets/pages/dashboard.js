/* Publisher dashboard: packages, yank, tokens, verification, audit */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  var loading = document.getElementById('dash-loading');
  var content = document.getElementById('dash-content');
  var pkgsBody = document.getElementById('dash-pkgs-body');
  var pkgsEmpty = document.getElementById('dash-pkgs-empty');
  var yankDrawer = document.getElementById('yank-drawer');
  var yankPkg = document.getElementById('yank-pkg');
  var yankSelect = document.getElementById('yank-version');
  var yankConfirm = document.getElementById('yank-confirm');
  var yankCancel = document.getElementById('yank-cancel');
  var tokenForm = document.getElementById('token-form');
  var tokenName = document.getElementById('token-name');
  var tokenReveal = document.getElementById('token-reveal');
  var tokenRevealValue = document.getElementById('token-reveal-value');
  var tokensBody = document.getElementById('dash-tokens-body');
  var auditList = document.getElementById('dash-audit-list');

  var currentAccount = null;
  var yankTarget = null;

  M.auth.require('/mzpm/dashboard').then(function (account) {
    if (!account) return; /* redirecting to login */
    currentAccount = account;
    renderAccount(account);
    renderPackages(account.packages || []);
    renderTokens((account.tokens || []).filter(function (t) { return !t.revoked; }).concat((account.tokens || []).filter(function (t) { return t.revoked; })));
    loadAudit();
    loading.hidden = true;
    content.hidden = false;
    document.getElementById('dash-user-link').setAttribute('href', '/mzpm/profile/' + account.username);
  }, function () {
    loading.hidden = true;
  });

  function verifiedBadge(ok) {
    return ok
      ? el('span', { class: 'badge badge-verified', text: 'email verified' })
      : el('span', { class: 'badge badge-unverified', text: 'email unverified' });
  }

  function renderAccount(account) {
    document.getElementById('dash-user-link').textContent = '@' + account.username;
    document.getElementById('dash-email').textContent = account.email || '';
    var vb = document.getElementById('dash-verified-badge');
    vb.textContent = '';
    vb.append(verifiedBadge(!!account.email_verified));
    document.getElementById('dash-account-email').textContent = account.email || '—';
    document.getElementById('dash-account-joined').textContent = fmt.date(account.created_at);
    document.getElementById('dash-account-role').textContent = account.role || 'publisher';

    var verifyPanel = document.getElementById('dash-verify-panel');
    var verifyText = document.getElementById('dash-verify-text');
    var verifyRow = document.getElementById('dash-verify-row');
    var sendBtn = document.getElementById('dash-verify-send');
    if (account.email_verified) {
      verifyText.textContent = 'Your email address is verified. Publishing and token creation are fully unlocked.';
      verifyRow.style.display = 'none';
      sendBtn.style.display = 'none';
    } else {
      verifyText.textContent = 'Verify your email to publish packages and create API tokens. Paste the token from the email, or resend it.';
      sendBtn.style.display = '';
    }
  }

  /* ------------------------- packages ------------------------- */
  function renderPackages(packages) {
    pkgsBody.textContent = '';
    pkgsEmpty.textContent = '';
    document.getElementById('dash-pkg-count').textContent = packages.length
      ? packages.length + (packages.length === 1 ? ' package' : ' packages')
      : '';
    document.getElementById('dash-pkgs-wrap').style.display = packages.length ? '' : 'none';
    if (!packages.length) {
      pkgsEmpty.append(M.emptyState(M.icons.package, 'No packages yet',
        'Publish your first package with mzpm publish, or upload a hand-built .mzpkg from the publish page.',
        el('a', { class: 'button button-green button-small', href: '/mzpm/publish', text: 'Publish a package' })));
      return;
    }
    packages.forEach(function (p) {
      var actions = el('td', { class: 'actions' });
      if (!p.deprecated) {
        actions.append(el('button', { class: 'button button-ghost button-small', type: 'button', text: 'Deprecate',
          onclick: function () { deprecate(p); } }));
      } else {
        actions.append(el('span', { class: 'badge badge-deprecated', text: 'deprecated' }));
      }
      actions.append(el('button', { class: 'button button-ghost button-small', type: 'button', text: 'Yank…',
        onclick: function () { openYank(p); } }));
      var access = el('span', { class: 'badge ' + (p.access === 'private' ? 'badge-private' : 'badge-public'), text: p.access || 'public' });
      pkgsBody.append(el('tr', {},
        el('td', {}, el('a', { href: '/mzpm/packages/' + p.name, class: 'mono', text: p.name })),
        el('td', {}, el('span', { class: 'mono', text: p.latest ? 'v' + p.latest : '—' })),
        el('td', {}, access),
        el('td', { class: 'num mono', text: fmt.num(p.downloads) }),
        el('td', { text: fmt.ago(p.updated_at) }),
        actions
      ));
    });
  }

  function deprecate(p) {
    var msg = window.prompt('Deprecate ' + p.name + '?\n\nEnter a short deprecation message shown on the package page:', 'This package is no longer maintained.');
    if (msg === null) return;
    M.fetch('/v1/packages/' + M.encodeName(p.name) + '/deprecate', { method: 'POST', body: { message: msg || 'This package is deprecated.' } })
      .then(function () {
        M.toast(p.name + ' is now marked deprecated.', 'success');
        p.deprecated = true;
        renderPackages(currentAccount.packages || []);
      }, function (err) {
        M.toast((err && err.message) || 'Could not deprecate the package.', 'error');
      });
  }

  function openYank(p) {
    yankTarget = p;
    yankPkg.textContent = p.name;
    yankSelect.textContent = '';
    yankSelect.append(el('option', { value: '', text: 'Loading versions…' }));
    yankDrawer.classList.add('show');
    yankConfirm.disabled = true;
    M.fetch('/v1/packages/' + M.encodeName(p.name)).then(function (d) {
      var versions = (d.versions || []).filter(function (v) { return !v.yanked; });
      yankSelect.textContent = '';
      if (!versions.length) {
        yankSelect.append(el('option', { value: '', text: 'No active versions' }));
        return;
      }
      versions.forEach(function (v) {
        yankSelect.append(el('option', { value: v.version, text: 'v' + v.version + (v.tag ? '  ·  ' + v.tag : '') }));
      });
      yankConfirm.disabled = false;
    }, function (err) {
      yankSelect.textContent = '';
      yankSelect.append(el('option', { value: '', text: (err && err.message) || 'Could not load versions' }));
    });
  }

  yankCancel.addEventListener('click', function () {
    yankDrawer.classList.remove('show');
    yankTarget = null;
  });

  yankConfirm.addEventListener('click', function () {
    if (!yankTarget) return;
    var version = yankSelect.value;
    if (!version) return;
    var ok = window.confirm('Yank ' + yankTarget.name + '@' + version + '?\n\nNew installs and fresh resolves will no longer get this version. This cannot be undone from the web UI.');
    if (!ok) return;
    yankConfirm.disabled = true;
    M.fetch('/v1/packages/' + M.encodeName(yankTarget.name) + '/versions/' + encodeURIComponent(version), { method: 'DELETE' })
      .then(function (res) {
        M.toast(yankTarget.name + '@' + version + ' yanked. ' + ((res && res.note) || ''), 'success', 5200);
        yankDrawer.classList.remove('show');
        yankTarget = null;
        loadAudit();
      }, function (err) {
        yankConfirm.disabled = false;
        M.toast((err && err.message) || 'Yank failed.', 'error');
      });
  });

  /* ------------------------- tokens ------------------------- */
  function renderTokens(tokens) {
    tokensBody.textContent = '';
    document.getElementById('dash-tokens-wrap').style.display = tokens.length ? '' : 'none';
    tokens.forEach(function (t) {
      var status = t.revoked
        ? el('span', { class: 'badge badge-revoked', text: 'revoked' })
        : el('span', { class: 'badge badge-active', text: 'active' });
      var actions = el('td', { class: 'actions' });
      if (!t.revoked) {
        actions.append(el('button', { class: 'button button-danger button-small', type: 'button', text: 'Revoke',
          onclick: function () { revokeToken(t); } }));
      } else {
        actions.append(el('span', { class: 'muted', style: { fontSize: '10.5px' }, text: '—' }));
      }
      tokensBody.append(el('tr', {},
        el('td', {}, el('div', { class: 'mono', style: { fontWeight: '600' }, text: (t.prefix || 'mzp_') + '…' }),
          el('div', { class: 'muted', style: { fontSize: '10.5px' }, text: t.name || 'unnamed token' })),
        el('td', { text: t.kind || 'api' }),
        el('td', {}, el('div', { style: { display: 'flex', gap: '4px', flexWrap: 'wrap' } },
          (Array.isArray(t.scopes) && t.scopes.length ? t.scopes : ['publish', 'read']).map(function (s) {
            return el('span', { class: 'mono-tag', style: { fontSize: '9.5px' }, text: s });
          }))),
        el('td', { text: fmt.date(t.created_at) }),
        el('td', { text: t.last_used ? fmt.ago(t.last_used) : 'never' }),
        el('td', {}, status),
        actions
      ));
    });
  }

  function revokeToken(t) {
    if (!window.confirm('Revoke token "' + (t.name || t.prefix) + '"?\n\nAnything using it (CLI, CI pipelines) stops working immediately.')) return;
    M.fetch('/v1/account/tokens/' + encodeURIComponent(t.id), { method: 'DELETE' }).then(function () {
      M.toast('Token revoked.', 'success');
      t.revoked = true;
      loadAudit();
      M.auth.refresh().then(function (acc) {
        if (acc) { renderTokens((acc.tokens || []).filter(function (x) { return !x.revoked; }).concat((acc.tokens || []).filter(function (x) { return x.revoked; }))); }
        else { renderTokens([t]); }
      });
    }, function (err) {
      M.toast((err && err.message) || 'Could not revoke the token.', 'error');
    });
  }

  tokenForm.addEventListener('submit', function (e) {
    e.preventDefault();
    var name = tokenName.value.trim();
    if (!name) { M.toast('Give the token a name first.', 'error'); tokenName.focus(); return; }
    var btn = document.getElementById('token-create-btn');
    btn.disabled = true;
    btn.textContent = 'Creating…';
    M.fetch('/v1/account/tokens', { method: 'POST', body: { name: name } }).then(function (resp) {
      tokenName.value = '';
      btn.disabled = false;
      btn.textContent = 'Create token';
      tokenReveal.classList.add('show');
      tokenRevealValue.textContent = (resp && resp.token) || '';
      M.toast('Token created — copy it now, it will not be shown again.', 'success', 6000);
      loadAudit();
      M.auth.refresh().then(function (acc) {
        if (acc && acc.tokens) {
          renderTokens((acc.tokens || []).filter(function (x) { return !x.revoked; }).concat((acc.tokens || []).filter(function (x) { return x.revoked; })));
        }
      });
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Create token';
      M.toast((err && err.message) || 'Token creation failed.', 'error');
    });
  });

  /* ------------------------- verification ------------------------- */
  document.getElementById('dash-verify-btn').addEventListener('click', function () {
    var input = document.getElementById('dash-verify-token');
    var token = input.value.trim();
    if (!token) { M.toast('Paste the verification token from the email.', 'error'); input.focus(); return; }
    M.fetch('/v1/account/verify-email', { method: 'POST', body: { token: token } }).then(function () {
      M.toast('Email verified.', 'success');
      M.auth.refresh().then(function (acc) { if (acc) { currentAccount = acc; renderAccount(acc); } });
    }, function (err) {
      M.toast((err && err.message) || 'Verification failed — check the token.', 'error');
    });
  });

  document.getElementById('dash-verify-send').addEventListener('click', function () {
    var btn = document.getElementById('dash-verify-send');
    btn.disabled = true;
    btn.textContent = 'Sending…';
    M.fetch('/v1/account/verify-email/send', { method: 'POST' }).then(function (resp) {
      btn.disabled = false;
      btn.textContent = 'Send verification email';
      if (resp && resp.sent) {
        M.toast('Verification email sent — check your inbox.', 'success');
      } else if (resp && resp.verify_token) {
        M.toast('Email delivery unavailable — use this token directly:', 'info', 9000);
        document.getElementById('dash-verify-token').value = resp.verify_token;
      } else {
        M.toast('Verification email queued.', 'info');
      }
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Send verification email';
      M.toast((err && err.message) || 'Could not send the verification email.', 'error');
    });
  });

  /* ------------------------- audit ------------------------- */
  function loadAudit() {
    M.fetch('/v1/account/audit').then(function (d) {
      var events = (d && d.events) || [];
      auditList.textContent = '';
      if (!events.length) {
        auditList.append(el('p', { class: 'muted', style: { fontSize: '12px', margin: '0' },
          text: 'No security activity yet. Logins, publishes, yanks, token and ownership changes will appear here.' }));
        return;
      }
      events.slice(0, 12).forEach(function (ev) {
        auditList.append(el('div', { class: 'audit-row' },
          el('span', { class: 'act', text: ev.action || 'event' }),
          el('span', { class: 'tgt' },
            document.createTextNode(ev.target || ''),
            ev.detail ? el('span', { text: ' — ' + ev.detail }) : null),
          el('time', { text: fmt.dateTime(ev.created_at), dateTime: ev.created_at || '' })
        ));
      });
    }, function () {
      auditList.textContent = '';
      auditList.append(el('p', { class: 'muted', style: { fontSize: '12px', margin: '0' }, text: 'Audit log unavailable right now.' }));
    });
  }
})();
