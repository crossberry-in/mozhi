/* Register page: live validation + verification flow */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el;

  var form = document.getElementById('register-form');
  var errBox = document.getElementById('register-error');
  var username = document.getElementById('reg-username');
  var email = document.getElementById('reg-email');
  var password = document.getElementById('reg-password');
  var submitBtn = document.getElementById('register-submit');
  var hint = username.closest('.field').querySelector('.field-error');

  var verifyPanel = document.getElementById('verify-panel');
  var verifyUsername = document.getElementById('verify-username');
  var verifyTokenRow = document.getElementById('verify-token-row');
  var verifyTokenValue = document.getElementById('verify-token-value');
  var verifyTokenInput = document.getElementById('verify-token-input');
  var verifyNowBtn = document.getElementById('verify-now-btn');
  var verifySkip = document.getElementById('verify-skip');
  var verifySkipWrap = document.getElementById('verify-skip-wrap');

  var pendingToken = null;

  function pwChecklist(v) {
    document.getElementById('pw-len').classList.toggle('ok', v.length >= 8);
    document.getElementById('pw-letter').classList.toggle('ok', /[a-zA-Z]/.test(v));
    document.getElementById('pw-digit').classList.toggle('ok', /[0-9]/.test(v));
  }

  function liveValidate() {
    var uErr = M.validate.username(username.value.trim());
    hint.textContent = uErr || '';
    hint.style.display = uErr ? 'block' : 'none';
    username.classList.toggle('input-invalid', !!uErr && username.value.trim() !== '');
    username.classList.toggle('input-valid', !uErr && username.value.trim() !== '');
    var eErr = M.validate.email(email.value.trim());
    email.classList.toggle('input-invalid', !!eErr && email.value.trim() !== '');
    email.classList.toggle('input-valid', !eErr && email.value.trim() !== '');
    var pErr = M.validate.password(password.value);
    password.classList.toggle('input-invalid', !!pErr && password.value !== '');
    password.classList.toggle('input-valid', !pErr && password.value !== '');
    pwChecklist(password.value);
  }
  username.addEventListener('input', liveValidate);
  email.addEventListener('input', liveValidate);
  password.addEventListener('input', liveValidate);

  function goToDashboard() {
    location.replace('/mzpm/dashboard');
  }

  form.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(errBox);
    var u = username.value.trim();
    var m = email.value.trim();
    var p = password.value;
    var bad = M.validate.username(u) || M.validate.email(m) || M.validate.password(p);
    if (bad) { M.formError(errBox, null, bad); liveValidate(); return; }

    submitBtn.disabled = true;
    submitBtn.textContent = 'Creating account…';
    M.fetch('/v1/register', { method: 'POST', body: { username: u, email: m, password: p } }).then(function (resp) {
      M.toast('Account created — welcome to mzpm Cloud.', 'success');
      /* the server may or may not open a session on register — sync the header either way */
      M.auth.refresh();
      showVerifyPanel(u, resp);
    }, function (err) {
      submitBtn.disabled = false;
      submitBtn.textContent = 'Create account';
      var msg = err && err.message ? err.message : 'Registration failed. Please try again.';
      if (err && err.code === 'username_taken') {
        msg += ' Try a different username or add a suffix like -dev.';
        username.classList.add('input-invalid');
        username.focus();
      } else if (err && err.code === 'email_taken') {
        email.classList.add('input-invalid');
        email.focus();
      }
      M.formError(errBox, err && err.code, msg);
    });
  });

  function showVerifyPanel(u, resp) {
    form.style.display = 'none';
    document.querySelector('.auth-foot').style.display = 'none';
    verifyPanel.style.display = 'block';
    verifyUsername.textContent = '@' + u;
    var ev = (resp && resp.email_verification) || {};
    pendingToken = ev.verify_token || null;
    if (pendingToken) {
      verifyTokenRow.style.display = 'block';
      verifyTokenValue.textContent = pendingToken;
    }
    verifySkipWrap.style.display = 'block';
  }

  verifyNowBtn.addEventListener('click', function () {
    var token = (verifyTokenInput.value.trim() || pendingToken || '');
    if (!token) {
      M.toast('Paste the verification token first.', 'error');
      verifyTokenInput.focus();
      return;
    }
    verifyNowBtn.disabled = true;
    verifyNowBtn.textContent = 'Verifying…';
    M.fetch('/v1/account/verify-email', { method: 'POST', body: { token: token } }).then(function () {
      M.toast('Email verified. All publisher features unlocked.', 'success', 3600);
      setTimeout(goToDashboard, 900);
    }, function (err) {
      verifyNowBtn.disabled = false;
      verifyNowBtn.textContent = 'Verify now';
      M.toast((err && err.message) || 'Verification failed — check the token and try again.', 'error');
    });
  });

  verifySkip.addEventListener('click', function (e) {
    e.preventDefault();
    goToDashboard();
  });

  M.auth.ready.then(function (user) {
    if (user && form.style.display !== 'none') {
      /* already signed in — heading to dashboard is more useful */
      location.replace('/mzpm/dashboard');
    }
  });
})();
