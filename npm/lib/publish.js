'use strict';
/*
 * Mozhi package manager — `mz pkg publish`.
 *
 * What publish does (all steps real, verifiable):
 *   1. validate the package directory (mz pkg check rules)
 *   2. verify the git working tree is committed and the remote matches
 *   3. build <name>.mz.pkg.zip in memory (same bytes `mz pkg zip` writes)
 *   4. create a GitHub release for tag v<version> on the origin repo
 *      (requires GITHUB_TOKEN with contents:write)
 *   5. upload the zip + a checksums-sha256.txt asset
 *   6. re-download the asset and verify the checksum round-trip
 *   7. print the registry.json entry to add in a mozhi-doc PR
 *      (the registry is version-controlled; entries change through PRs
 *      so every listing stays auditable — publish does NOT touch it)
 *
 * What publish deliberately does NOT do:
 *   - it never pushes git tags (you tag, it releases)
 *   - it never edits the registry file (you open the PR)
 */

const { execFileSync } = require('child_process');
const crypto = require('crypto');
const path = require('path');
const pkgman = require('./pkgman');
const gh = require('./gh');
const { writeZip } = require('./zip');

function sh(cmd, args, opts = {}) {
  return execFileSync(cmd, args, { encoding: 'utf8', ...opts }).trim();
}

function git(args, opts = {}) {
  try {
    return sh('git', args, opts);
  } catch (e) {
    return null;
  }
}

function parseOriginRemote(dir) {
  const url = git(['-C', dir, 'remote', 'get-url', 'origin']);
  if (!url) return null;
  const m = /github\.com[:/]([A-Za-z0-9_.-]+)\/([A-Za-z0-9_.-]+?)(?:\.git)?$/.exec(url);
  if (!m) return null;
  return m[1] + '/' + m[2];
}

/* Publish a package directory. Returns a result summary. */
async function publishDir(dir, opts = {}) {
  const abs = path.resolve(dir || '.');
  const dryRun = !!opts.dryRun;

  const info = pkgman.checkDir(abs); // throws on invalid structure
  const { manifest } = info;
  if (!manifest.version) throw new Error('manifest has no version — set one before publishing');

  const repo = parseOriginRemote(abs);
  if (!repo) {
    throw new Error('cannot determine the GitHub repo — add a git remote: git remote add origin git@github.com:<you>/' +
      manifest.name + '.git');
  }
  const head = git(['-C', abs, 'rev-parse', 'HEAD']);
  const dirty = git(['-C', abs, 'status', '--porcelain']);
  if (!head || (dirty && dirty.length && !opts.allowDirty)) {
    throw new Error('working tree has uncommitted changes — commit first (or pass --allow-dirty)');
  }

  // Build the zip in memory (same bytes pkg zip would write).
  const files = new Map();
  for (const [rel, data] of info.fileMap) files.set(manifest.name + '/' + rel, data);
  const zipBuf = writeZip(files);
  const zipName = manifest.name + '.mz.pkg.zip';
  const sha256 = crypto.createHash('sha256').update(zipBuf).digest('hex');
  const checksumBody = sha256 + '  ' + zipName + '\n';

  const tag = 'v' + manifest.version;
  if (dryRun) {
    return { dryRun: true, repo, tag, zipName, sha256, size: zipBuf.length, files: info.files, manifest };
  }

  const release = await gh.createRelease(repo, tag,
    manifest.name + ' ' + tag,
    'Mozhi package release. Install with: mz install @' + repo);
  await gh.uploadAsset(release, zipName, zipBuf);
  await gh.uploadAsset(release, 'checksums-sha256.txt', Buffer.from(checksumBody, 'utf8'), 'text/plain');

  // Round-trip verification: download what we just published.
  const check = await gh.releaseByTag(repo, tag);
  const asset = gh.pickAsset(check, manifest.name);
  if (!asset) throw new Error('published release has no ' + zipName + ' asset — upload failed');
  const back = await gh.downloadAsset(asset);
  const backSha = crypto.createHash('sha256').update(back).digest('hex');
  if (backSha !== sha256) {
    throw new Error('checksum mismatch after publish (' + backSha + ' != ' + sha256 + ')');
  }

  const registryEntry = {
    name: manifest.name,
    version: manifest.version,
    description: manifest.description || '',
    license: manifest.license || 'MIT',
    category: manifest.category || 'general',
    repo,
    official: false,
    versions: { [manifest.version]: { tag, dist: { asset: zipName, sha256 } } },
  };

  return {
    repo, tag, zipName, sha256, releaseUrl: check.html_url || null,
    registryEntry, files: info.files, size: zipBuf.length, manifest,
  };
}

module.exports = { publishDir, parseOriginRemote };
