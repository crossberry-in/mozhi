/* Public publisher profile: /mzpm/profile/<username> */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  var loading = document.getElementById('profile-loading');
  var root = document.getElementById('profile-root');
  var idle = document.getElementById('profile-idle');

  function parseUsername() {
    var path = decodeURIComponent(location.pathname);
    var marker = '/mzpm/profile';
    var idx = path.indexOf(marker);
    if (idx === -1) return '';
    var rest = path.slice(idx + marker.length);
    while (rest.charAt(0) === '/') rest = rest.slice(1);
    if (!rest || rest === 'index.html') return '';
    if (rest.slice(-11) === '/index.html') rest = rest.slice(0, -11);
    return rest.replace(/\/+$/, '').split('/')[0];
  }

  var username = parseUsername();
  if (username) {
    idle.hidden = true;
    load(username);
  } else {
    loading.hidden = true;
    idle.hidden = false;
    document.getElementById('profile-jump-input').focus();
  }

  document.getElementById('profile-jump').addEventListener('submit', function (e) {
    e.preventDefault();
    var v = document.getElementById('profile-jump-input').value.trim().replace(/^@/, '');
    if (!v) return;
    location.href = '/mzpm/profile/' + encodeURIComponent(v);
  });

  function notFound(username) {
    root.textContent = '';
    root.hidden = false;
    root.append(el('div', { class: 'nf-panel' },
      el('span', { class: 'nf-code', text: 'MZPM · E404' }),
      el('span', { html: M.icons.boxX }),
      el('h1', { text: 'No publisher named @' + username }),
      el('p', { text: 'Usernames are lowercase letters, digits, "-" and "_". The publisher may not exist yet, or the name is wrong.' }),
      el('div', { class: 'row' },
        el('a', { class: 'button button-green button-small', href: '/mzpm/search?q=' + encodeURIComponent(username), text: 'Search packages instead' }),
        el('a', { class: 'button button-ghost button-small', href: '/mzpm/profile', text: 'Try another publisher' })
      )
    ));
  }

  function load(username) {
    M.fetch('/v1/users/' + encodeURIComponent(username)).then(function (d) {
      render(d);
    }, function (err) {
      loading.hidden = true;
      if (err && err.status === 404) notFound(username);
      else {
        root.textContent = '';
        root.hidden = false;
        root.append(M.emptyState(M.icons.wrench, 'Profile unavailable',
          (err && err.message) || 'Could not reach the registry. Try again shortly.',
          el('button', { class: 'button button-ghost button-small', type: 'button', text: 'Retry', onclick: function () {
            root.hidden = true; loading.hidden = false; load(username);
          } })));
      }
    });
  }

  function render(d) {
    var uname = d.username || username;
    var head = el('div', { class: 'profile-head' },
      el('div', { class: 'avatar', 'aria-hidden': 'true', text: (uname.charAt(0) || '?').toUpperCase() }),
      el('div', { class: 'who' },
        el('h1', { text: '@' + uname }),
        el('p', {},
          el('span', {}, el('span', { html: M.icons.clock, style: { width: '12px', height: '12px', verticalAlign: '-2px', marginRight: '4px', color: 'var(--muted)' } }), document.createTextNode('joined ' + fmt.date(d.created_at))),
          el('span', { text: (d.packages_count !== undefined ? d.packages_count : (d.packages || []).length) + ' packages' })
        )
      ),
      el('div', { class: 'profile-stats' },
        el('div', {},
          el('div', { class: 'n', text: fmt.num(d.total_downloads) }),
          el('div', { class: 'l', text: 'Downloads' })
        ),
        el('div', {},
          el('div', { class: 'n', text: fmt.num(d.packages_count !== undefined ? d.packages_count : (d.packages || []).length) }),
          el('div', { class: 'l', text: 'Packages' })
        )
      )
    );

    var section = el('section', { class: 'mzpm-section', style: { marginTop: '8px' } },
      el('div', { class: 'mzpm-section-head' },
        el('h2', { text: 'Packages' }),
        el('a', { href: '/mzpm/search?q=' + encodeURIComponent(uname), text: 'Search this publisher' })
      ),
      el('div', { class: 'pkg-grid' })
    );
    var grid = section.querySelector('.pkg-grid');
    var packages = d.packages || [];
    if (!packages.length) {
      grid.style.display = 'none';
      section.append(M.emptyState(M.icons.package, 'No public packages yet',
        '@' + uname + ' has not published anything (or everything is private).'));
    } else {
      packages.forEach(function (p) {
        grid.append(el('a', { class: 'pkg-card mzpm-card-hover', href: p.url || ('/mzpm/packages/' + p.name) },
          el('div', { class: 'pkg-card-top' },
            el('span', { class: 'pkg-card-name', html: M.icons.package }, document.createTextNode(' ' + p.name))),
          el('p', { class: 'pkg-card-desc', text: p.description || 'No description provided.' }),
          el('div', { class: 'pkg-card-meta' },
            el('span', { html: M.icons.tag }, document.createTextNode(' ' + (p.version || '—'))),
            el('span', { html: M.icons.download }, document.createTextNode(' ' + fmt.num(p.downloads)))
          )
        ));
      });
    }

    root.textContent = '';
    root.append(head, section);
    root.hidden = false;
    loading.hidden = true;
  }
})();
