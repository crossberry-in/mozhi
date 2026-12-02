// Real deployed endpoints only. No SDK fixtures or release mutations.
// Health runs isolated temporary DB/storage capability probes server-side.
import assert from "node:assert/strict";
import { createHash, randomUUID } from "node:crypto";
import { readFile } from "node:fs/promises";
const origin = new URL(process.argv[2]);
assert.equal(origin.protocol, "https:");
assert.match(origin.hostname, /^(?:deploy-preview-\d+--)?cbmz\.netlify\.app$/);
assert.equal(origin.href, origin.origin + "/");
const results = [];
function safeCode(value) {
  return typeof value === "string" && /^[a-z_]{1,80}$/.test(value)
    ? value.replace(/^nxdb_/, "database_")
    : "unavailable";
}
async function check(path, validate) {
  try {
    const url = new URL(path, origin);
    url.searchParams.set("validation", randomUUID());
    const response = await fetch(url, {
      redirect: "error",
      cache: "no-store",
      signal: AbortSignal.timeout(55000),
    });
    const bytes = Buffer.from(await response.arrayBuffer());
    let body;
    try {
      body = JSON.parse(bytes.toString("utf8"));
    } catch {}
    const passed = validate(response, body, bytes);
    const result = {
      path,
      http: response.status,
      passed,
      request_id: response.headers.get("x-request-id"),
      ...(!passed && body?.error ? { error: safeCode(body.error) } : {}),
    };
    if (path === "/api/database/health") {
      result.connection = passed ? "connected_and_verified" : "not_certified";
      const trace = response.headers.get("x-mozhi-preview-probe-trace");
      if (trace && trace.length <= 8192) {
        try {
          const entries = JSON.parse(
            Buffer.from(trace, "base64url").toString("utf8"),
          );
          const cas = entries.find(
            (e) => e.event === "database_concurrent_cas_result",
          );
          if (cas)
            result.atomic_update = Object.fromEntries(
              [
                "workers",
                "returning_winners",
                "persisted_rows",
                "persisted_revision",
                "owner_matches",
              ]
                .filter(
                  (k) =>
                    typeof cas[k] === "number" || typeof cas[k] === "boolean",
                )
                .map((k) => [k, cas[k]]),
            );
        } catch {}
      }
    }
    results.push(result);
  } catch {
    results.push({ path, passed: false, error: "network_or_response_failure" });
  }
}
// Inspect every endpoint independently, even if the critical health probe fails.
await check(
  "/api/database/health",
  (r, b) =>
    r.status === 200 &&
    b?.status === "ok" &&
    b.database === "connected" &&
    b.binary_storage === "private_startup_round_trip_verified" &&
    b.atomic_catalog_cas === "startup_concurrent_probe_passed" &&
    r.headers.get("x-mozhi-cas-proof") === "returning-owner-v2",
);
await check(
  "/api/releases",
  (r, b) => r.status === 200 && Array.isArray(b?.releases),
);
await check(
  "/api/releases/latest",
  (r, b) =>
    r.status === 200 &&
    b?.status === "published" &&
    /^\d+\.\d+\.\d+$/.test(b.version),
);
const expectedInstaller = await readFile(
  new URL("../public/install.sh", import.meta.url),
);
await check(
  "/install.sh",
  (r, _b, bytes) =>
    r.status === 200 &&
    createHash("sha256").update(bytes).digest("hex") ===
      createHash("sha256").update(expectedInstaller).digest("hex"),
);
await check(
  "/api/apt/status",
  (r, b) => r.status === 200 && b?.available === true,
);
await check(
  "/apt/key.gpg",
  (r, _b, bytes) =>
    r.status === 200 &&
    bytes.toString("utf8").startsWith("-----BEGIN PGP PUBLIC KEY BLOCK-----"),
);
await check(
  "/apt/dists/stable/InRelease",
  (r, _b, bytes) =>
    r.status === 200 &&
    bytes.toString("utf8").startsWith("-----BEGIN PGP SIGNED MESSAGE-----"),
);
const report = {
  origin: origin.origin,
  mode: "live_deployed_endpoints_only",
  release_writes: false,
  health_probe: "temporary_database_and_private_storage_capability_checks",
  ready: results.every((r) => r.passed),
  results,
  note: "Endpoint availability alone does not certify APT signatures, native installation or a production release.",
};
console.log(JSON.stringify(report, null, 2));
for (const r of results)
  console.log(
    `::${r.passed ? "notice" : "error"} title=Live database endpoint::${r.path}: HTTP ${r.http ?? "unavailable"}; ${r.passed ? "PASS" : (r.error ?? "not_ready")}`,
  );
const health = results.find((r) => r.path === "/api/database/health");
if (health?.atomic_update)
  console.log(
    `::notice title=Live database atomic update::${JSON.stringify(health.atomic_update)}`,
  );
if (!report.ready) process.exitCode = 1;
