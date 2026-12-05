/* Publish page: name checker + browser upload */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  /* ------------------- name checker ------------------- */
  var checkForm = document.getElementById('name-check-form');
  var checkInput = document.getElementById('name-check-input');
  var checkBtn = document.getElementById('name-check-btn');
  var checkResult = document.getElementById('name-check-result');

  checkForm.addEventListener('submit', function (e) {
    e.preventDefault();
    var name = checkInput.value.trim();
    checkResult.classList.remove('show', 'ok', 'bad');
    checkResult.textContent = '';
    var localErr = M.validate.packageName(name);
    if (localErr) {
      checkResult.classList.add('show', 'bad');
      checkResult.append(el('span', { html: M.icons.xCircle }));
      checkResult.append(el('span', { text: localErr }));
      return;
    }
    checkBtn.disabled = true;
    checkBtn.textContent = 'Checking…';
    M.fetch('/v1/name-available?name=' + encodeURIComponent(name)).then(function (resp) {
      checkBtn.disabled = false;
      checkBtn.textContent = 'Check';
      var available = !!(resp && resp.available);
      checkResult.classList.add('show', available ? 'ok' : 'bad');
      checkResult.append(el('span', { html: available ? M.icons.checkCircle : M.icons.xCircle }));
      var txt = el('span');
      txt.append(el('strong', { class: 'mono', text: name + ' is ' + (available ? 'available' : 'not available') + '. ' }));
      txt.append(document.createTextNode(resp && resp.reason ? resp.reason : (available
        ? 'You can publish it — first publication claims it for your account.'
        : 'It is already registered or reserved. Pick another name or publish under your scope.')));
      checkResult.append(txt);
    }, function (err) {
      checkBtn.disabled = false;
      checkBtn.textContent = 'Check';
      checkResult.classList.add('show', 'bad');
      checkResult.append(el('span', { html: M.icons.xCircle }));
      checkResult.append(el('span', { text: (err && err.message) || 'The registry could not be reached.' }));
    });
  });

  /* ------------------- upload panel ------------------- */
  var authNotice = document.getElementById('upload-auth-notice');
  var uploadForm = document.getElementById('upload-form');
  var fileInput = document.getElementById('upload-file');
  var fileDrop = document.getElementById('file-drop');
  var fileName = document.getElementById('file-name');
  var nameInput = document.getElementById('upload-name');
  var tagSelect = document.getElementById('upload-tag');
  var accessSelect = document.getElementById('upload-access');
  var errBox = document.getElementById('upload-error');
  var uploadBtn = document.getElementById('upload-btn');
  var resultBox = document.getElementById('publish-result');
  var factsBox = document.getElementById('publish-facts');
  var resultLink = document.getElementById('publish-result-link');
  var selectedFile = null;

  M.auth.ready.then(function (user) {
    if (user) {
      authNotice.hidden = true;
      uploadForm.hidden = false;
      nameInput.value = '';
    }
  });

  function setFile(file) {
    if (file && !/\.mzpkg$/i.test(file.name)) {
      M.toast('Only .mzpkg artifacts are accepted by the registry.', 'error');
      return;
    }
    selectedFile = file || null;
    fileName.textContent = file ? file.name + ' (' + fmt.bytes(file.size) + ')' : 'No file selected';
    M.setFieldState(fileInput, file ? null : 'required');
  }

  fileDrop.addEventListener('click', function () { fileInput.click(); });
  fileDrop.addEventListener('keydown', function (e) {
    if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); fileInput.click(); }
  });
  fileInput.addEventListener('change', function () { setFile(fileInput.files && fileInput.files[0]); });
  ['dragover', 'dragenter'].forEach(function (evt) {
    fileDrop.addEventListener(evt, function (e) { e.preventDefault(); fileDrop.classList.add('dragover'); });
  });
  ['dragleave', 'drop'].forEach(function (evt) {
    fileDrop.addEventListener(evt, function (e) { e.preventDefault(); fileDrop.classList.remove('dragover'); });
  });
  fileDrop.addEventListener('drop', function (e) {
    if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]) {
      try { fileInput.files = e.dataTransfer.files; } catch (err) { /* not settable in some browsers */ }
      setFile(e.dataTransfer.files[0]);
    }
  });

  uploadForm.addEventListener('submit', function (e) {
    e.preventDefault();
    M.formErrorHide(errBox);
    resultBox.classList.remove('show');
    var name = nameInput.value.trim();
    var nameErr = M.validate.packageName(name);
    if (nameErr) { M.setFieldState(nameInput, nameErr); M.toast(nameErr, 'error'); nameInput.focus(); return; }
    M.setFieldState(nameInput, null);
    if (!selectedFile) { M.formError(errBox, null, 'Choose a .mzpkg artifact to upload.'); return; }

    uploadBtn.disabled = true;
    uploadBtn.textContent = 'Uploading…';
    var query = '?access=' + encodeURIComponent(accessSelect.value) + '&tag=' + encodeURIComponent(tagSelect.value);
    M.fetch('/v1/packages/' + M.encodeName(name) + '/publish' + query, {
      method: 'POST',
      body: selectedFile,
      headers: { 'Content-Type': 'application/gzip' }
    }).then(function (resp) {
      uploadBtn.disabled = false;
      uploadBtn.textContent = 'Upload package';
      factsBox.textContent = '';
      function fact(k, v) {
        factsBox.append(el('div', { class: 'row' }, el('span', { class: 'k', text: k }), el('span', { class: 'v', text: v })));
      }
      fact('name', resp.name || name);
      if (resp.version) fact('version', resp.version);
      if (resp.tag) fact('tag', resp.tag);
      if (resp.access) fact('access', resp.access);
      if (resp.size) fact('size', fmt.bytes(resp.size));
      if (resp.sha256) {
        var shaRow = el('div', { class: 'sha-row', 'data-copy-scope': true, style: { marginTop: '10px' } },
          el('span', { class: 'label', text: 'sha256' }),
          el('code', { text: resp.sha256 }),
          el('button', { type: 'button', class: 'copy-button', 'data-copy-target': 'code', 'aria-label': 'Copy checksum', html: M.icons.copy })
        );
        factsBox.append(shaRow);
      }
      resultLink.setAttribute('href', '/mzpm/packages/' + (resp.name || name));
      resultBox.classList.add('show');
      M.toast(resp && resp.version ? 'Published ' + name + '@' + resp.version + '.' : 'Package published.', 'success', 6000);
      uploadForm.reset();
      fileName.textContent = 'No file selected';
      selectedFile = null;
    }, function (err) {
      uploadBtn.disabled = false;
      uploadBtn.textContent = 'Upload package';
      M.formError(errBox, err && err.code, err && err.message ? err.message : 'Upload failed — check the artifact and try again.');
    });
  });
})();
