/* API page: live registry status cards */
(function () {
  'use strict';
  var M = window.mzpm, el = M.el, fmt = M.fmt;

  var cards = document.getElementById('api-status-cards');
  if (!cards) return;

  function render(stats, health) {
    cards.textContent = '';
    function card(value, label, icon) {
      cards.append(el('div', { class: 'stat' },
        el('div', { class: 'stat-num', text: value }),
        el('div', { class: 'stat-label', html: icon }, document.createTextNode(label))
      ));
    }
    var version = (health && (health.version || health.service)) ? String(health.version || health.service) : '—';
    var signing = (health && health.signing) ? String(health.signing) : 'Ed25519';
    card(version, 'Service version', M.icons.shield);
    card(signing, 'Signing', M.icons.key);
    card(fmt.num(stats ? stats.packages : null), 'Packages', M.icons.package);
    card(fmt.num(stats ? stats.downloads : null), 'Downloads', M.icons.download);
  }

  Promise.all([
    M.fetch('/v1/stats').catch(function () { return null; }),
    M.fetch('/v1/health').catch(function () { return null; })
  ]).then(function (res) {
    if (!res[0] && !res[1]) {
      cards.textContent = '';
      cards.append(el('div', { class: 'stat', style: { gridColumn: '1 / -1' } },
        el('div', { class: 'stat-num', text: '—' }),
        el('div', { class: 'stat-label', text: 'Registry status unavailable' })));
      return;
    }
    render(res[0], res[1]);
  });
})();
