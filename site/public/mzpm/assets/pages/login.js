/* Login page */
(function () {
  'use strict';
  var M = window.mzpm;

  var form = document.getElementById('login-form');
  var errBox = document.getElementById('login-error');
  var idInput = document.getElementById('login-identifier');
  var pwInput = document.getElementById('login-password');
  var submitBtn = document.getElementById('login-submit');

  function nextTarget() {
    var next = M.qs('next');
    if (next && next.charAt(0) === '/' && next.indexOf('//') !== 0) return next;
    return '/mzpm/dashboard';
  }

  M.auth.ready.then(function (user) {
    if (user) location.replace(nextTarget());
  });

  form.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(errBox);
    var identifier = idInput.value.trim();
    var password = pwInput.value;
    if (!identifier || !password) {
      M.formError(errBox, null, 'Enter your username (or email) and password.');
      return;
    }
    submitBtn.disabled = true;
    submitBtn.textContent = 'Signing in…';
    var body = { username: identifier, password: password };
    if (identifier.indexOf('@') !== -1) body.email = identifier;
    M.fetch('/v1/login', { method: 'POST', body: body }).then(function () {
      M.toast('Signed in.', 'success');
      location.replace(nextTarget());
    }, function (err) {
      submitBtn.disabled = false;
      submitBtn.textContent = 'Sign in';
      M.formError(errBox, err && err.code, err && err.message ? err.message : 'Sign-in failed. Check your credentials and try again.');
      pwInput.focus();
      pwInput.select();
    });
  });
})();
