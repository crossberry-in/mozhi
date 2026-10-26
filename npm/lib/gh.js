'use strict';
/*
 * Mozhi package manager — GitHub releases client.
 *
 * Packages are distributed as tagged releases carrying a single
 * `<pkg_name>.mz.pkg.zip` asset (see docs/packages). Downloads only ever
 * come from release tags — never from arbitrary branches — so what gets
 * installed is exactly what the author released.
 */

const DEFAULT_API = 'https://api.github.com';

function apiBase() {
  return (process.env.MOZHI_GH_API || DEFAULT_API).replace(/\/+$/, '');
}

const UA = 'mozhi-pkg/3.3 (+https://github.com/crossberry-in/mozhi)';

function validRepo(repo) {
  return /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repo);
}

async function ghFetch(path, opts = {}) {
  const url = apiBase() + path;
  let res;
  try {
    res = await fetch(url, {
      signal: AbortSignal.timeout(opts.timeoutMs || 15000),
      headers: {
        'user-agent': UA,
        accept: 'application/vnd.github+json',
        ...(process.env.GITHUB_TOKEN && !process.env.MOZHI_GH_API
          ? { authorization: 'Bearer ' + process.env.GITHUB_TOKEN }
          : {}),
      },
    });
  } catch (e) {
    throw new Error('GitHub API unreachable (' + url + '): ' + e.message);
  }
  if (res.status === 404) {
    const err = new Error('not found: ' + url);
    err.status = 404;
    throw err;
  }
  if (res.status === 403 || res.status === 429) {
    const remaining = res.headers.get('x-ratelimit-remaining');
    throw new Error(
      'GitHub API rate limit' + (remaining === '0' ? ' exceeded' : ' (HTTP ' + res.status + ')') +
      ' — try again later or set GITHUB_TOKEN'
    );
  }
  if (!res.ok) {
    const err = new Error('GitHub API HTTP ' + res.status + ' for ' + url);
    err.status = res.status;
    throw err;
  }
  return res.json();
}

/* Latest published release of a repo (null if the repo has no releases). */
async function latestRelease(repo) {
  if (!validRepo(repo)) throw new Error('invalid repository: ' + repo + ' (expected owner/name)');
  try {
    return await ghFetch('/repos/' + repo + '/releases/latest');
  } catch (e) {
    if (e.status === 404) return null;
    throw e;
  }
}

/* Release for an exact tag (null when the tag has no release). */
async function releaseByTag(repo, tag) {
  if (!validRepo(repo)) throw new Error('invalid repository: ' + repo + ' (expected owner/name)');
  try {
    return await ghFetch('/repos/' + repo + '/releases/tags/' + encodeURIComponent(tag));
  } catch (e) {
    if (e.status === 404) return null;
    throw e;
  }
}

/* Pick the package asset from a release: exact <name>.mz.pkg.zip first,
 * otherwise a single *.mz.pkg.zip asset. Returns null when none match. */
function pickAsset(release, pkgName) {
  const assets = (release && release.assets) || [];
  if (pkgName) {
    const exact = assets.find((a) => a.name === pkgName + '.mz.pkg.zip');
    if (exact) return exact;
  }
  const zips = assets.filter((a) => /\.mz\.pkg\.zip$/.test(a.name));
  if (zips.length === 1) return zips[0];
  return null;
}

/* Download a release asset (follows redirects; 128MB cap). */
async function downloadAsset(asset) {
  const res = await fetch(asset.browser_download_url, {
    signal: AbortSignal.timeout(60000),
    headers: { 'user-agent': UA },
  });
  if (!res.ok) throw new Error('asset download failed (HTTP ' + res.status + '): ' + asset.browser_download_url);
  const len = Number(res.headers.get('content-length') || 0);
  if (len > 128 * 1024 * 1024) throw new Error('asset too large: ' + asset.name);
  const buf = Buffer.from(await res.arrayBuffer());
  if (buf.length > 128 * 1024 * 1024) throw new Error('asset too large: ' + asset.name);
  return buf;
}

/* ---------------- publish-side helpers (author actions) ---------------- */

function publishToken() {
  return process.env.GITHUB_TOKEN || process.env.MOZHI_GH_TOKEN || null;
}

/* Create a release. Returns the release JSON (includes upload_url). */
async function createRelease(repo, tag, title, body) {
  if (!validRepo(repo)) throw new Error('invalid repository: ' + repo);
  const token = publishToken();
  if (!token) {
    throw new Error('publishing requires a GitHub token — set GITHUB_TOKEN (repo scope: contents:write)');
  }
  const res = await fetch(apiBase() + '/repos/' + repo + '/releases', {
    method: 'POST',
    signal: AbortSignal.timeout(20000),
    headers: {
      'user-agent': UA,
      accept: 'application/vnd.github+json',
      authorization: 'Bearer ' + token,
      'content-type': 'application/json',
    },
    body: JSON.stringify({ tag_name: tag, name: title || tag, body: body || '', draft: false, prerelease: false }),
  });
  if (!res.ok) {
    const detail = await res.text().catch(() => '');
    throw new Error('release creation failed (HTTP ' + res.status + '): ' + detail.slice(0, 300));
  }
  return res.json();
}

/* Upload one asset to a release upload_url. Returns the asset JSON. */
async function uploadAsset(release, filename, buf, contentType = 'application/zip') {
  const token = publishToken();
  if (!token) throw new Error('publishing requires GITHUB_TOKEN');
  const base = (release && release.upload_url || '').replace(/\{\?name,label\}$/, '');
  if (!base) throw new Error('release has no upload_url');
  const res = await fetch(base + '?name=' + encodeURIComponent(filename), {
    method: 'POST',
    signal: AbortSignal.timeout(60000),
    headers: {
      'user-agent': UA,
      authorization: 'Bearer ' + token,
      'content-type': contentType,
      'content-length': String(buf.length),
    },
    body: buf,
  });
  if (!res.ok) {
    const detail = await res.text().catch(() => '');
    throw new Error('asset upload failed (HTTP ' + res.status + '): ' + detail.slice(0, 300));
  }
  return res.json();
}

module.exports = { apiBase, latestRelease, releaseByTag, pickAsset, downloadAsset, validRepo, createRelease, uploadAsset, publishToken };
