'use strict';
/*
 * Mozhi package manager — minimal semantic-version handling for
 * [dependencies] constraints in mozhi.toml manifests.
 *
 * Supported range syntax (a whitespace-separated list = AND):
 *   1.2.3            exact version
 *   >=1.2.0          greater or equal
 *   >1.2.0  <2.0.0   bounded range
 *   ^1.2.3           same major (>=1.2.3 <2.0.0)
 *   ~1.2.3           same minor (>=1.2.3 <1.3.0)
 *   *                any version
 *
 * Deliberately NOT supported: prerelease tags, build metadata,
 * node-style "1.x" ranges. Unknown syntax fails loudly (install aborts)
 * instead of silently resolving to something the author did not ask for.
 */

function parseVersion(v) {
  const m = /^(\d+)\.(\d+)\.(\d+)$/.exec(String(v || '').trim());
  if (!m) return null;
  return { major: +m[1], minor: +m[2], patch: +m[3] };
}

function cmpVersions(a, b) {
  const A = parseVersion(a), B = parseVersion(b);
  if (!A || !B) return NaN;
  if (A.major !== B.major) return A.major - B.major;
  if (A.minor !== B.minor) return A.minor - B.minor;
  return A.patch - B.patch;
}

function cmpOp(op, a, b) {
  const c = cmpVersions(a, b);
  switch (op) {
    case '>=': return c >= 0;
    case '>': return c > 0;
    case '<=': return c <= 0;
    case '<': return c < 0;
    case '=': return c === 0;
    default: return false;
  }
}

/* Parse one constraint clause into {op, version} or {any:true}. */
function parseClause(clause) {
  const c = String(clause).trim();
  if (c === '' || c === '*') return { any: true };
  let m = /^\^(\d+)\.(\d+)\.(\d+)$/.exec(c);
  if (m) {
    return { range: [{ op: '>=', version: `${m[1]}.${m[2]}.${m[3]}` }, { op: '<', version: `${+m[1] + 1}.0.0` }] };
  }
  m = /^~(\d+)\.(\d+)\.(\d+)$/.exec(c);
  if (m) {
    return { range: [{ op: '>=', version: `${m[1]}.${m[2]}.${m[3]}` }, { op: '<', version: `${m[1]}.${+m[2] + 1}.0` }] };
  }
  m = /^(>=|<=|>|<|=)?\s*(\d+\.\d+\.\d+)$/.exec(c);
  if (m) {
    const op = m[1] || '=';
    if (op === '=') return { exact: m[2] };
    return { range: [{ op, version: m[2] }] };
  }
  throw new Error(`unsupported version constraint "${clause}" (supported: 1.2.3, >=1.2.3, <2.0.0, ^1.2.3, ~1.2.3, *)`);
}

/* Parse a whole constraint string ("1.2.3", ">=1.0.0 <2.0.0", "^1.2.3"). */
function parseRange(range) {
  const clauses = String(range || '*').trim().split(/\s+/).filter(Boolean);
  if (!clauses.length) clauses.push('*');
  const parsed = clauses.map(parseClause);
  // collapse {range:[...]} entries into a flat comparator list
  const comps = [];
  let exact = null;
  for (const p of parsed) {
    if (p.any) continue;
    if (p.exact) { exact = p.exact; continue; }
    comps.push(...p.range);
  }
  return { comps, exact, raw: range };
}

function satisfies(version, range) {
  const v = parseVersion(version);
  if (!v) return false;
  const r = typeof range === 'string' ? parseRange(range) : range;
  if (r.exact) return cmpVersions(version, r.exact) === 0;
  for (const c of r.comps) {
    if (!cmpOp(c.op, version, c.version)) return false;
  }
  return true;
}

/* Pick the highest version in `available` that satisfies `range`.
 * Returns the version string or null. */
function bestMatch(available, range) {
  const r = typeof range === 'string' ? parseRange(range) : range;
  const sorted = available.slice().sort(cmpVersions);
  for (let i = sorted.length - 1; i >= 0; i--) {
    if (satisfies(sorted[i], r)) return sorted[i];
  }
  return null;
}

module.exports = { parseVersion, parseRange, satisfies, bestMatch, cmpVersions };
