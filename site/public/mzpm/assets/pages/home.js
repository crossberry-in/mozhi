/* Home page: live stats + popular + recently updated */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  function fillStats(row, stats) {
    var defs = [
      ['Packages', 'packages'],
      ['Versions', 'versions'],
      ['Downloads', 'downloads'],
      ['Publishers', 'publishers']
    ];
    row.textContent = '';
    defs.forEach(function (d) {
      row.append(el('div', { class: 'stat' },
        el('div', { class: 'stat-num', text: fmt.num(stats ? stats[d[1]] : '—') }),
        el('div', { class: 'stat-label', text: d[0] })
      ));
    });
  }

  function statError(row) {
    row.textContent = '';
    row.append(el('div', { class: 'stat', style: { gridColumn: '1 / -1' } },
      el('div', { class: 'stat-num', text: '—' }),
      el('div', { class: 'stat-label', text: 'Registry stats unavailable' })
    ));
  }

  function emptyPackages(sectionList, title, body) {
    sectionList.textContent = '';
    sectionList.append(M.emptyState(M.icons.package, title, body,
      el('a', { class: 'button button-green button-small', href: '/mzpm/publish', text: 'Publish the first package' })));
  }

  function renderPopular(grid, packages) {
    grid.textContent = '';
    if (!packages || !packages.length) {
      grid.style.display = 'none';
      emptyPackages(grid.parentNode, 'The registry is live — be the first to publish.',
        'No packages yet. Scaffold with mzpm init and ship the first Mozhi package.');
      return;
    }
    grid.style.display = '';
    packages.forEach(function (p) { grid.append(M.packageCard(p)); });
  }

  function renderRecent(list, packages) {
    list.textContent = '';
    if (!packages || !packages.length) {
      list.style.display = 'none';
      return;
    }
    list.style.display = '';
    packages.forEach(function (p) {
      list.append(el('a', { class: 'pkg-row plain', href: '/mzpm/packages/' + p.name },
        el('div', {},
          el('span', { class: 'pkg-card-name', html: M.icons.package }, document.createTextNode(' ' + p.name)),
          el('div', { class: 'muted', style: { fontSize: '10.5px', marginTop: '4px', fontFamily: 'var(--mono)' }, text: 'v' + (p.version || '—') })
        ),
        el('p', { text: p.description || 'No description provided.' }),
        el('div', { class: 'pkg-row-meta' },
          el('span', { text: '@' + (p.publisher || '—') }),
          el('span', { html: M.icons.download }, document.createTextNode(' ' + fmt.num(p.downloads))),
          el('span', { text: 'updated ' + fmt.ago(p.updated_at) })
        )
      ));
    });
  }

  document.addEventListener('DOMContentLoaded', function () {
    var statRow = document.getElementById('stat-row');
    var popularGrid = document.getElementById('popular-grid');
    var recentList = document.getElementById('recent-list');

    M.fetch('/v1/stats').then(function (stats) { fillStats(statRow, stats); }, function () { statError(statRow); });

    M.fetch('/v1/packages?sort=popular&limit=8').then(function (d) { renderPopular(popularGrid, d.packages); })
      .catch(function () {
        popularGrid.textContent = '';
        popularGrid.style.display = 'none';
        emptyPackages(popularGrid.parentNode, 'Registry unreachable',
          'Could not load packages right now. The registry may be starting up — try again shortly.');
      });

    M.fetch('/v1/packages?sort=recent&limit=8').then(function (d) { renderRecent(recentList, d.packages); })
      .catch(function () { recentList.textContent = ''; });
  });
})();
