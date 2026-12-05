/* Account settings page */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el;

  var loading = document.getElementById('settings-loading');
  var content = document.getElementById('settings-content');
  var account = null;

  M.auth.require('/mzpm/settings').then(function (acc) {
    if (!acc) return;
    account = acc;
    loading.hidden = true;
    content.hidden = false;
    fill(acc);
  });

  function fill(acc) {
    document.getElementById('settings-user-link').textContent = '@' + acc.username;
    document.getElementById('settings-current-email').textContent = acc.email || '';
    document.getElementById('delete-username').textContent = acc.username;

    var badge = document.getElementById('settings-verified-badge');
    badge.textContent = '';
    badge.append(acc.email_verified
      ? el('span', { class: 'badge badge-verified', text: 'verified' })
      : el('span', { class: 'badge badge-unverified', text: 'unverified' }));

    var verifyText = document.getElementById('settings-verify-text');
    var controls = document.getElementById('settings-verify-controls');
    if (acc.email_verified) {
      verifyText.textContent = 'Your email address is verified. Verification is required for publishing and token creation.';
      controls.style.display = 'none';
    } else {
      verifyText.textContent = 'Paste the verification token from your inbox, or request a new verification email.';
      controls.style.display = '';
    }

    var prefs = acc.settings || {};
    var toggle = document.getElementById('pref-notifications');
    toggle.checked = prefs.email_notifications !== false;
    prefStatus('Loaded from your account settings.');
  }

  function prefStatus(msg) {
    document.getElementById('pref-status').textContent = msg;
  }

  /* ---------------- email change ---------------- */
  var emailForm = document.getElementById('email-form');
  var emailErr = document.getElementById('email-error');
  var emailOk = document.getElementById('email-success');
  emailForm.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(emailErr);
    emailOk.classList.remove('show');
    var newEmail = document.getElementById('set-email-new').value.trim();
    var pw = document.getElementById('set-email-password').value;
    var bad = M.validate.email(newEmail);
    M.setFieldState(document.getElementById('set-email-new'), bad);
    if (bad) { M.formError(emailErr, null, bad); return; }
    if (!pw) { M.formError(emailErr, null, 'Enter your current password to confirm the change.'); return; }
    var btn = document.getElementById('email-submit');
    btn.disabled = true;
    btn.textContent = 'Updating…';
    M.fetch('/v1/account', { method: 'PATCH', body: { email: newEmail, current_password: pw } }).then(function (resp) {
      btn.disabled = false;
      btn.textContent = 'Update email';
      emailOk.textContent = '';
      emailOk.append(el('span', { html: M.icons.checkCircle }));
      emailOk.append(el('span', { text: (resp && resp.updated ? 'Email updated. ' : '') +
        (resp && resp.email_verification ? 'Verification required for the new address — check your inbox.' : 'Email updated.') }));
      emailOk.classList.add('show');
      M.toast('Email updated.', 'success');
      M.auth.refresh().then(function (a) { if (a) { account = a; fill(a); } });
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Update email';
      M.formError(emailErr, err && err.code, err && err.message);
    });
  });

  /* ---------------- password change ---------------- */
  var pwForm = document.getElementById('password-form');
  var pwErr = document.getElementById('password-error');
  var pwOk = document.getElementById('password-success');
  pwForm.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(pwErr);
    pwOk.classList.remove('show');
    var current = document.getElementById('set-password-current').value;
    var next = document.getElementById('set-password-new').value;
    var confirm = document.getElementById('set-password-confirm').value;
    var curIn = document.getElementById('set-password-current');
    var newIn = document.getElementById('set-password-new');
    var confIn = document.getElementById('set-password-confirm');
    var problems = false;
    if (!current) { M.setFieldState(curIn, 'Required.'); problems = true; } else M.setFieldState(curIn, null);
    var bad = M.validate.password(next);
    M.setFieldState(newIn, bad);
    if (bad) problems = true;
    if (confirm !== next || !confirm) { M.setFieldState(confIn, 'Passwords do not match.'); problems = true; }
    else M.setFieldState(confIn, null);
    if (problems) { M.formError(pwErr, null, 'Fix the highlighted fields and try again.'); return; }
    var btn = document.getElementById('password-submit');
    btn.disabled = true;
    btn.textContent = 'Updating…';
    M.fetch('/v1/account', { method: 'PATCH', body: { current_password: current, new_password: next } }).then(function () {
      btn.disabled = false;
      btn.textContent = 'Update password';
      pwOk.textContent = '';
      pwOk.append(el('span', { html: M.icons.checkCircle }));
      pwOk.append(el('span', { text: 'Password updated. Other sessions stay signed in; CLI tokens are unaffected.' }));
      pwOk.classList.add('show');
      pwForm.reset();
      M.toast('Password updated.', 'success');
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Update password';
      M.formError(pwErr, err && err.code, err && err.message);
    });
  });

  /* ---------------- preferences ---------------- */
  document.getElementById('pref-notifications').addEventListener('change', function (e) {
    var on = e.target.checked;
    prefStatus('Saving…');
    M.fetch('/v1/account', { method: 'PATCH', body: { settings: { email_notifications: on } } }).then(function () {
      prefStatus(on ? 'Email notifications are on.' : 'Email notifications are off.');
      M.toast('Preferences saved.', 'success', 2200);
    }, function (err) {
      e.target.checked = !on;
      prefStatus('Could not save — the server rejected the change.');
      M.toast((err && err.message) || 'Could not save preferences.', 'error');
    });
  });

  /* ---------------- verification ---------------- */
  document.getElementById('settings-verify-btn').addEventListener('click', function () {
    var input = document.getElementById('settings-verify-token');
    var token = input.value.trim();
    if (!token) { M.toast('Paste the verification token first.', 'error'); input.focus(); return; }
    M.fetch('/v1/account/verify-email', { method: 'POST', body: { token: token } }).then(function () {
      M.toast('Email verified.', 'success');
      M.auth.refresh().then(function (a) { if (a) { account = a; fill(a); } });
    }, function (err) {
      M.formError(document.getElementById('verify-error'), err && err.code, err && err.message);
    });
  });

  document.getElementById('settings-verify-send').addEventListener('click', function () {
    var btn = document.getElementById('settings-verify-send');
    btn.disabled = true;
    btn.textContent = 'Sending…';
    M.fetch('/v1/account/verify-email/send', { method: 'POST' }).then(function (resp) {
      btn.disabled = false;
      btn.textContent = 'Send verification email';
      if (resp && resp.sent) {
        M.toast('Verification email sent — check your inbox.', 'success');
      } else if (resp && resp.verify_token) {
        document.getElementById('settings-verify-token').value = resp.verify_token;
        M.toast('Delivery unavailable — use the token placed in the field.', 'info', 8000);
      } else {
        M.toast('Verification email queued.', 'info');
      }
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Send verification email';
      M.toast((err && err.message) || 'Could not send the email.', 'error');
    });
  });

  /* ---------------- danger zone ---------------- */
  var deleteForm = document.getElementById('delete-form');
  var deleteErr = document.getElementById('delete-error');
  deleteForm.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(deleteErr);
    var typed = document.getElementById('delete-confirm-name').value.trim();
    var pw = document.getElementById('delete-password').value;
    var typedIn = document.getElementById('delete-confirm-name');
    var pwIn = document.getElementById('delete-password');
    var problems = false;
    if (typed !== account.username) { M.setFieldState(typedIn, 'Type your username exactly.'); problems = true; }
    else M.setFieldState(typedIn, null);
    if (!pw) { M.setFieldState(pwIn, 'Required.'); problems = true; }
    else M.setFieldState(pwIn, null);
    if (problems) return;
    if (!window.confirm('FINAL WARNING: deleting @' + account.username + ' is permanent.\n\nYour packages become unowned, tokens are revoked and the username can never be registered again.')) return;
    var btn = document.getElementById('delete-btn');
    btn.disabled = true;
    btn.textContent = 'Deleting…';
    M.fetch('/v1/account', { method: 'DELETE', body: { password: pw } }).then(function () {
      M.toast('Account deleted. Goodbye.', 'info', 5000);
      setTimeout(function () { location.href = '/mzpm/'; }, 1200);
    }, function (err) {
      btn.disabled = false;
      btn.textContent = 'Delete account permanently';
      M.formError(deleteErr, err && err.code, err && err.message);
    });
  });
})();
