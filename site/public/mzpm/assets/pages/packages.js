/* Packages page: registry browser (no path segments) OR package detail
   (one or two segments after /mzpm/packages — scoped names are @scope/pkg). */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;
  var PAGE_SIZE = 10;

  var browserRoot = document.getElementById('browser-root');
  var pkgRoot = document.getElementById('pkg-root');

  /* ------------------------------------------------------------------ */
  function parseName() {
    var path = decodeURIComponent(location.pathname);
    var marker = '/mzpm/packages';
    var idx = path.indexOf(marker);
    if (idx === -1) return '';
    var rest = path.slice(idx + marker.length);
    while (rest.charAt(0) === '/') rest = rest.slice(1);
    if (!rest || rest === 'index.html') return '';
    if (rest.slice(-11) === '/index.html') rest = rest.slice(0, -11);
    return rest.replace(/\/+$/, '');
  }

  var name = parseName();
  if (name) {
    browserRoot.hidden = true;
    pkgRoot.hidden = false;
    renderDetail(name);
  } else {
    initBrowser();
  }

  /* ==================================================================
     Registry browser
  ================================================================== */
  function initBrowser() {
    var filterInput = document.getElementById('browser-filter');
    var tabs = document.getElementById('sort-tabs');
    var list = document.getElementById('pkg-list');
    var count = document.getElementById('browser-count');
    var pag = document.getElementById('pagination');
    var prevBtn = document.getElementById('page-prev');
    var nextBtn = document.getElementById('page-next');
    var pageInfo = document.getElementById('page-info');

    var state = { q: M.qs('q') || '', sort: M.qs('sort') || 'popular', page: Math.max(1, parseInt(M.qs('page'), 10) || 1) };
    var total = null;

    filterInput.value = state.q;
    syncTabs();

    function syncTabs() {
      Array.prototype.forEach.call(tabs.querySelectorAll('button'), function (b) {
        b.setAttribute('aria-pressed', b.dataset.sort === state.sort ? 'true' : 'false');
      });
    }

    function setState(patch, replace) {
      Object.keys(patch).forEach(function (k) { state[k] = patch[k]; });
      M.updateQuery({ q: state.q || null, sort: state.sort === 'popular' ? null : state.sort, page: state.page > 1 ? String(state.page) : null }, !!replace);
    }

    function load() {
      list.textContent = '';
      for (var i = 0; i < 6; i++) list.append(el('div', { class: 'skeleton skel-card' }));
      pag.hidden = true;
      count.textContent = '';
      count.append(el('span', { class: 'loading-inline', html: M.icons.spinner }, document.createTextNode(' Loading registry…')));

      var req;
      if (state.q && state.q.length >= 1) {
        req = M.fetch('/v1/search?q=' + encodeURIComponent(state.q)).then(function (d) {
          total = (typeof d.total === 'number') ? d.total : null;
          return sliceResults(d.results || []);
        });
      } else {
        var offset = (state.page - 1) * PAGE_SIZE;
        req = M.fetch('/v1/packages?sort=' + encodeURIComponent(state.sort) + '&limit=' + PAGE_SIZE + '&offset=' + offset)
          .then(function (d) {
            var pkgs = d.packages || [];
            total = (typeof d.total === 'number') ? d.total : (pkgs.length < PAGE_SIZE ? offset + pkgs.length : null);
            return pkgs;
          });
      }

      req.then(function (pkgs) {
        render(pkgs);
      }, function (err) {
        list.textContent = '';
        count.textContent = '';
        list.append(M.emptyState(M.icons.wrench, 'Registry unreachable',
          'Could not load packages (' + (err && err.message ? err.message : 'network error') + '). Try again shortly.',
          el('button', { class: 'button button-ghost button-small', type: 'button', text: 'Retry', onclick: function () { load(); } })));
      });
    }

    function sliceResults(results) {
      var start = (state.page - 1) * PAGE_SIZE;
      return results.slice(start, start + PAGE_SIZE);
    }

    function render(pkgs) {
      list.textContent = '';
      count.textContent = '';
      if (!pkgs.length) {
        count.append(el('strong', { text: state.q ? '0 results' : 'No packages yet' }));
        list.append(M.emptyState(state.q ? M.icons.searchX : M.icons.boxX,
          state.q ? 'No matches for "' + state.q + '"' : 'The registry is live — be the first to publish.',
          state.q ? 'Try a shorter query, a different keyword, or a scope like @you/pkg.'
            : 'Scaffold a package with mzpm init and run mzpm publish.',
          el('a', { class: 'button button-green button-small', href: '/mzpm/publish', text: 'Publish a package' })));
        return;
      }
      count.append(el('strong', { text: state.q ? fmt.num(total === null ? pkgs.length : total) + (total === null ? '+' : '') + ' results' : fmt.num(total === null ? pkgs.length : total) + (total === null ? '+' : '') + ' packages' }));
      pkgs.forEach(function (p) { list.append(M.packageCard(p)); });
      renderPagination();
    }

    function renderPagination() {
      pag.hidden = true;
      pageInfo.textContent = '';
      if (total !== null && total > PAGE_SIZE) {
        var pages = Math.ceil(total / PAGE_SIZE);
        pag.hidden = false;
        prevBtn.disabled = state.page <= 1;
        nextBtn.disabled = state.page >= pages;
        pageInfo.textContent = 'Page ' + state.page + ' of ' + pages;
      } else if (total === null) {
        pag.hidden = false;
        prevBtn.disabled = state.page <= 1;
        nextBtn.disabled = false;
        pageInfo.textContent = 'Page ' + state.page;
      }
    }

    prevBtn.addEventListener('click', function () {
      if (state.page > 1) { setState({ page: state.page - 1 }); load(); window.scrollTo({ top: 0 }); }
    });
    nextBtn.addEventListener('click', function () {
      if (total !== null && total <= PAGE_SIZE * state.page) return;
      setState({ page: state.page + 1 }); load(); window.scrollTo({ top: 0 });
    });

    tabs.addEventListener('click', function (e) {
      var b = e.target.closest('button[data-sort]');
      if (!b || b.dataset.sort === state.sort) return;
      setState({ sort: b.dataset.sort, page: 1 });
      syncTabs();
      load();
    });

    var debounced = M.debounce(function () {
      var q = filterInput.value.trim();
      if (q === state.q) return;
      setState({ q: q, page: 1 });
      load();
    }, 350);
    filterInput.addEventListener('input', debounced);

    window.addEventListener('popstate', function () {
      state = { q: M.qs('q') || '', sort: M.qs('sort') || 'popular', page: Math.max(1, parseInt(M.qs('page'), 10) || 1) };
      filterInput.value = state.q;
      syncTabs();
      load();
    });

    load();
  }

  /* ==================================================================
     Package detail
  ================================================================== */
  function renderDetail(name) {
    pkgRoot.textContent = '';
    pkgRoot.append(el('div', {},
      el('div', { class: 'skeleton', style: { height: '24px', width: '260px', marginBottom: '18px' } }),
      el('div', { class: 'skeleton skel-title' }),
      el('div', { class: 'skeleton skel-line w80' }),
      el('div', { class: 'skeleton skel-line w60' }),
      el('div', { class: 'detail-layout' },
        el('div', {},
          el('div', { class: 'skeleton', style: { height: '160px', borderRadius: '12px' } }),
          el('div', { class: 'skeleton', style: { height: '300px', borderRadius: '12px', marginTop: '16px' } })
        ),
        el('div', { class: 'detail-aside' },
          el('div', { class: 'skeleton aside-card', style: { height: '180px' } })
        )
      )
    ));

    M.fetch('/v1/packages/' + M.encodeName(name)).then(function (data) {
      pkgRoot.textContent = '';
      pkgRoot.append(detailView(data));
      loadReadme(data.name || name);
    }, function (err) {
      pkgRoot.textContent = '';
      pkgRoot.append(notFound(name, err));
    });
  }

  function notFound(name, err) {
    var isAuthProblem = err && (err.status === 401 || err.status === 403);
    return el('div', { class: 'nf-panel' },
      el('span', { class: 'nf-code', text: 'MZPM · ' + (isAuthProblem ? 'E' + err.status : 'E404') }),
      el('span', { html: isAuthProblem ? M.icons.lock : M.icons.boxX }),
      el('h1', { text: isAuthProblem ? 'This package is private' : 'Package not found' }),
      el('p', { text: isAuthProblem
        ? 'The package "' + name + '" exists but is private. Sign in with an owner account to view it.'
        : 'No package named "' + name + '" exists in the registry. It may have never been published — check the spelling or search for it.' }),
      el('div', { class: 'row' },
        el('a', { class: 'button button-green button-small', href: '/mzpm/search?q=' + encodeURIComponent(name), text: 'Search for "' + name + '"' }),
        el('a', { class: 'button button-ghost button-small', href: '/mzpm/packages', text: 'Browse all packages' }),
        isAuthProblem ? el('a', { class: 'button button-ghost button-small', href: '/mzpm/login', text: 'Sign in' }) : null
      )
    );
  }

  function detailView(d) {
    var frag = document.createDocumentFragment();
    var pkgName = d.name || '';
    var latest = d.latest || null;
    var versions = d.versions || [];
    var dl = d.downloads || {};

    frag.append(el('nav', { class: 'crumbs', 'aria-label': 'Breadcrumb' },
      el('a', { href: '/mzpm/', text: 'mzpm' }),
      el('span', { class: 'sep', text: '/' }),
      el('a', { href: '/mzpm/packages', text: 'Packages' }),
      el('span', { class: 'sep', text: '/' }),
      el('span', { class: 'here', text: pkgName })
    ));

    var badges = el('div', { class: 'detail-badges' });
    if (latest && latest.version) {
      badges.append(el('span', { class: 'badge badge-tag', text: 'v' + latest.version }));
    }
    if (d.access) {
      badges.append(el('span', { class: 'badge ' + (d.access === 'private' ? 'badge-private' : 'badge-public'), text: d.access }));
    }
    if (d.license) {
      badges.append(el('span', { class: 'badge badge-role', text: d.license }));
    }
    if (d.deprecated) {
      badges.append(el('span', { class: 'badge badge-deprecated', text: 'deprecated' }));
    }
    var yankedCount = versions.filter(function (v) { return v.yanked; }).length;

    var head = el('div', { class: 'detail-head' },
      el('div', { class: 'detail-title-row' },
        el('h1', { text: pkgName }),
        badges
      )
    );
    frag.append(head);

    if (d.description) frag.append(el('p', { class: 'detail-desc', text: d.description }));

    if (d.deprecated) {
      frag.append(el('div', { class: 'banner banner-warn' },
        el('span', { html: M.icons.shieldAlert }),
        el('span', {}, el('strong', { text: 'Deprecated. ' }),
          document.createTextNode('The maintainers no longer recommend this package. Look for an actively maintained alternative before starting new projects.'))
      ));
    }

    /* install + stats */
    var installCmd = 'mzpm install ' + pkgName;
    var installBox = el('div', { class: 'cmd-box cmd-lg', 'data-copy-scope': true, style: { marginTop: '18px', maxWidth: '560px' } },
      el('span', { class: 'prompt', text: '$' }),
      el('code', { text: installCmd }),
      el('button', { type: 'button', class: 'copy-button', 'data-copy-target': 'code', 'aria-label': 'Copy install command', html: M.icons.copy })
    );
    frag.append(installBox);

    var stats = el('div', { class: 'detail-stats' },
      el('div', { class: 'stat' },
        el('div', { class: 'stat-num', text: fmt.num(dl.total) }),
        el('div', { class: 'stat-label', html: M.icons.download }, document.createTextNode('Total downloads'))
      ),
      el('div', { class: 'stat' },
        el('div', { class: 'stat-num', text: fmt.num(dl.last_30_days) }),
        el('div', { class: 'stat-label', html: M.icons.clock }, document.createTextNode('Last 30 days'))
      ),
      el('div', { class: 'stat' },
        el('div', { class: 'stat-num', text: String(versions.length) }),
        el('div', { class: 'stat-label', html: M.icons.tag }, document.createTextNode('Versions' + (yankedCount ? ' (' + yankedCount + ' yanked)' : '')))
      )
    );
    frag.append(stats);

    /* layout */
    var main = el('div', { class: 'detail-main' });
    var aside = el('div', { class: 'detail-aside' });
    frag.append(el('div', { class: 'detail-layout' }, main, aside));

    /* --- README --- */
    main.append(el('section', { class: 'mzpm-section', style: { marginTop: '8px' }, 'aria-label': 'README' },
      el('div', { class: 'mzpm-section-head' },
        el('h2', {}, el('span', { html: M.icons.book }), document.createTextNode(' README')),
        el('span', { class: 'result-count', text: 'Rendered from the package README' })
      ),
      el('div', { id: 'readme', class: 'readme' },
        el('div', { class: 'skeleton skel-line w80' }),
        el('div', { class: 'skeleton skel-line' }),
        el('div', { class: 'skeleton skel-line w60' }),
        el('div', { class: 'skeleton skel-line w40' })
      )
    ));

    /* --- Dependencies --- */
    var deps = (latest && Array.isArray(latest.dependencies)) ? latest.dependencies : [];
    var depList = el('div', { class: 'dep-list' });
    if (deps.length) {
      deps.forEach(function (dep) {
        var depName = typeof dep === 'string' ? dep : (dep.name || dep.package || '');
        var req = typeof dep === 'object' && dep ? (dep.req || dep.version || dep.range || '') : '';
        depList.append(el('div', { class: 'dep-row' },
          el('a', { href: '/mzpm/packages/' + depName, text: depName }),
          req ? el('span', { class: 'req', text: req }) : null
        ));
      });
    } else {
      depList.append(el('div', { class: 'dep-row' }, el('span', { class: 'muted', text: 'No dependencies — a leaf package.' })));
    }
    main.append(el('section', { class: 'mzpm-section', 'aria-label': 'Dependencies' },
      el('div', { class: 'mzpm-section-head' }, el('h2', { text: 'Dependencies' }),
        el('span', { class: 'result-count', text: 'of ' + (latest && latest.version ? 'v' + latest.version : 'latest') })),
      depList
    ));

    /* --- Version history --- */
    var table = el('table', { class: 'mz-table' });
    table.append(el('thead', {}, el('tr', {},
      el('th', { text: 'Version' }), el('th', { text: 'Tag' }), el('th', { text: 'Size' }),
      el('th', { class: 'num', text: 'Downloads' }), el('th', { text: 'Published' }), el('th', { text: 'Status' })
    )));
    var tbody = el('tbody');
    if (versions.length) {
      versions.forEach(function (v) {
        var tag = v.tag || '';
        var status = el('td');
        if (v.yanked) {
          status.append(el('span', { class: 'badge badge-yanked', text: 'yanked' }));
        } else if (tag === 'latest') {
          status.append(el('span', { class: 'badge badge-active', text: 'latest' }));
        } else {
          status.append(el('span', { class: 'muted', text: 'ok' }));
        }
        tbody.append(el('tr', {},
          el('td', {}, el('span', { class: 'mono', style: { fontWeight: '600' }, text: 'v' + v.version })),
          el('td', {}, tag ? el('span', { class: 'mono-tag' + (tag === 'latest' ? ' tag-latest' : tag === 'beta' || tag === 'alpha' ? ' tag-beta' : tag === 'nightly' ? ' tag-nightly' : ''), text: tag }) : el('span', { class: 'muted', text: '—' })),
          el('td', { class: 'mono', text: fmt.bytes(v.size) }),
          el('td', { class: 'num mono', text: fmt.num(v.downloads) }),
          el('td', { text: fmt.date(v.published_at) }),
          status
        ));
      });
    } else {
      tbody.append(el('tr', {}, el('td', { colspan: '6', class: 'muted', text: 'No version information available.' })));
    }
    table.append(tbody);
    main.append(el('section', { class: 'mzpm-section', 'aria-label': 'Version history' },
      el('div', { class: 'mzpm-section-head' }, el('h2', { text: 'Version history' }),
        el('span', { class: 'result-count', text: versions.length + ' published' })),
      el('div', { class: 'mz-table-wrap' }, table),
      el('p', { class: 'hint', style: { fontSize: '11.5px', color: 'var(--muted)', margin: '10px 0 0' },
        text: 'Versions are immutable: every artifact is checksummed and signed at publish time and cannot be replaced.' })
    ));

    /* --- Integrity & signing --- */
    var sha = latest && latest.sha256 ? latest.sha256 : '';
    var integrity = el('section', { class: 'mzpm-section', 'aria-label': 'Integrity and signing', style: { borderBottom: '0' } },
      el('div', { class: 'mzpm-section-head' }, el('h2', { text: 'Integrity & signing' })),
      el('div', { class: 'integrity-card' },
        el('h3', {}, el('span', { html: M.icons.shield }), document.createTextNode(' Every artifact is verified end to end')),
        el('p', { text: 'Each .mzpkg is hashed with SHA-256 at publish time and signed by the registry with an Ed25519 key. The mzpm CLI recomputes the checksum and verifies the registry signature on every install — a mismatch aborts with EINTEGRITY before any file is extracted.' }),
        sha ? el('div', { class: 'sha-row', 'data-copy-scope': true },
          el('span', { class: 'label', text: 'sha256' }),
          el('code', { text: sha }),
          el('button', { type: 'button', class: 'copy-button', 'data-copy-target': 'code', 'aria-label': 'Copy checksum', html: M.icons.copy })
        ) : el('div', { class: 'sha-row' }, el('code', { text: 'Checksum available after the next publication.' })),
        el('div', { class: 'integrity-facts' },
          el('span', { class: 'mono-tag', text: 'SHA-256 verified on install' }),
          el('span', { class: 'mono-tag', text: 'Ed25519 registry signature' }),
          el('span', { class: 'mono-tag', text: 'No scripts run on install' }),
          el('span', { class: 'mono-tag', text: 'Secret scanning at publish' })
        )
      )
    );
    main.append(integrity);

    /* --- Aside --- */
    var about = el('div', { class: 'aside-card' },
      el('h3', { text: 'About' }),
      el('div', { class: 'aside-list' },
        el('div', { class: 'row' }, el('span', { class: 'k', text: 'Publisher' }),
          el('span', { class: 'v' }, el('a', { href: '/mzpm/profile/' + (d.publisher || ''), text: '@' + (d.publisher || 'unknown') }))),
        el('div', { class: 'row' }, el('span', { class: 'k', text: 'Published' }), el('span', { class: 'v', text: fmt.date(d.created_at) })),
        el('div', { class: 'row' }, el('span', { class: 'k', text: 'Updated' }), el('span', { class: 'v', text: fmt.date(d.updated_at) })),
        d.license ? el('div', { class: 'row' }, el('span', { class: 'k', text: 'License' }), el('span', { class: 'v', text: d.license })) : null,
        (latest && latest.size) ? el('div', { class: 'row' }, el('span', { class: 'k', text: 'Artifact size' }), el('span', { class: 'v', text: fmt.bytes(latest.size) })) : null,
        d.repository ? el('div', { class: 'row' }, el('span', { class: 'k', text: 'Repository' }),
          el('span', { class: 'v' }, el('a', { href: /^https?:\/\//.test(d.repository) ? d.repository : 'https://' + d.repository, target: '_blank', rel: 'noopener noreferrer nofollow', html: M.icons.arrowUpRight }, document.createTextNode(' source')))) : null
      )
    );
    aside.append(about);

    var owners = d.owners || [];
    var ownerCard = el('div', { class: 'aside-card' },
      el('h3', { text: 'Owners' }),
      el('div', { class: 'owner-list' })
    );
    var ownerList = ownerCard.querySelector('.owner-list');
    if (owners.length) {
      owners.forEach(function (o) {
        ownerList.append(el('div', { class: 'owner-row' },
          el('a', { href: '/mzpm/profile/' + (o.username || ''), html: M.icons.user }, document.createTextNode(' @' + (o.username || '—'))),
          o.role ? el('span', { class: 'badge badge-role', text: o.role }) : null
        ));
      });
    } else {
      ownerList.append(el('span', { class: 'muted', style: { fontSize: '12px' }, text: 'Owner list unavailable.' }));
    }
    aside.append(ownerCard);

    aside.append(el('div', { class: 'aside-card' },
      el('h3', { text: 'Also install' }),
      el('p', { style: { fontSize: '12px', color: '#5c665a', lineHeight: '1.65', margin: '0 0 10px' }, text: 'Pin a version or follow a channel:' }),
      el('div', { style: { display: 'flex', flexDirection: 'column', gap: '8px' } },
        cmdRow('mzpm install ' + pkgName + '@' + (latest && latest.version ? latest.version : '1.0.0')),
        cmdRow('mzpm install ' + pkgName + '@stable')
      )
    ));

    return frag;
  }

  function cmdRow(cmd) {
    return el('div', { class: 'cmd-box', 'data-copy-scope': true, style: { minHeight: '36px' } },
      el('span', { class: 'prompt', text: '$' }),
      el('code', { style: { fontSize: '10.5px' }, text: cmd }),
      el('button', { type: 'button', class: 'copy-button', 'data-copy-target': 'code', 'aria-label': 'Copy command', html: M.icons.copy })
    );
  }

  function loadReadme(name) {
    var box = document.getElementById('readme');
    if (!box) return;
    M.fetch('/v1/packages/' + M.encodeName(name) + '/readme').then(function (text) {
      box.textContent = '';
      if (!text || !String(text).trim()) {
        box.append(el('p', { class: 'muted', style: { margin: '0' }, text: 'No README provided. The publisher can add one via the readme key in mz.toml.' }));
        return;
      }
      box.innerHTML = M.md(String(text));
    }, function () {
      box.textContent = '';
      box.append(el('p', { class: 'muted', style: { margin: '0' }, text: 'README could not be loaded right now.' }));
    });
  }
})();
