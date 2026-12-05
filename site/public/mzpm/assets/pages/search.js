/* Focused search page: debounced live results */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  var input = document.getElementById('search-input');
  var form = document.getElementById('search-form');
  var countEl = document.getElementById('search-count');
  var results = document.getElementById('search-results');
  var idle = document.getElementById('search-idle');

  var runSearch = M.debounce(function (q, push) {
    q = q.trim();
    if (!q) {
      results.textContent = '';
      countEl.hidden = true;
      idle.hidden = false;
      return;
    }
    idle.hidden = true;
    results.textContent = '';
    for (var i = 0; i < 3; i++) results.append(el('div', { class: 'skeleton skel-row' }));
    countEl.hidden = false;
    countEl.textContent = '';
    countEl.append(el('span', { class: 'loading-inline', html: M.icons.spinner }, document.createTextNode(' Searching registry…')));

    M.fetch('/v1/search?q=' + encodeURIComponent(q)).then(function (d) {
      var items = d.results || [];
      countEl.textContent = '';
      if (push !== 'replace-only') M.updateQuery({ q: q }, push === false);
      if (!items.length) {
        countEl.append(el('strong', { text: '0 results' }), document.createTextNode(' for "' + q + '"'));
        results.append(M.emptyState(M.icons.searchX, 'No packages match "' + q + '"',
          'Try a shorter query or a different keyword. If you published something new, it appears here instantly.',
          el('a', { class: 'button button-ghost button-small', href: '/mzpm/packages', text: 'Browse all packages' })));
        return;
      }
      countEl.append(el('strong', { text: fmt.num(d.total !== undefined ? d.total : items.length) }),
        document.createTextNode(' result' + ((d.total || items.length) === 1 ? '' : 's') + ' for "' + q + '"'));
      items.forEach(function (p) {
        results.append(el('a', { class: 'pkg-row plain', href: '/mzpm/packages/' + p.name },
          el('div', {},
            el('span', { class: 'pkg-card-name', html: M.icons.package }, document.createTextNode(' ' + p.name)),
            el('div', { style: { marginTop: '6px', display: 'flex', gap: '6px', flexWrap: 'wrap' } },
              p.version ? el('span', { class: 'mono-tag', text: 'v' + p.version }) : null,
              p.access ? el('span', { class: 'badge ' + (p.access === 'private' ? 'badge-private' : 'badge-public'), text: p.access }) : null
            )
          ),
          el('p', { text: p.description || 'No description provided.' }),
          el('div', { class: 'pkg-row-meta' },
            el('span', { text: '@' + (p.publisher || '—') }),
            el('span', { html: M.icons.download }, document.createTextNode(' ' + fmt.num(p.downloads))),
            el('span', { text: 'published ' + fmt.ago(p.published_at) })
          )
        ));
      });
    }, function (err) {
      countEl.textContent = '';
      results.textContent = '';
      results.append(M.emptyState(M.icons.wrench, 'Search failed',
        err && err.message ? err.message : 'The registry could not be reached. Try again in a moment.',
        el('button', { class: 'button button-ghost button-small', type: 'button', text: 'Retry', onclick: function () { runSearch(input.value, false); } })));
    });
  }, 300);

  form.addEventListener('submit', function (e) {
    e.preventDefault();
    runSearch(input.value, false);
    input.focus();
  });
  input.addEventListener('input', function () { runSearch(input.value, false); });

  var initial = M.qs('q');
  if (initial) {
    input.value = initial;
    runSearch(initial, false);
  }
  input.focus();
})();
