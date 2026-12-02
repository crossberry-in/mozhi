// Keyless deployment checks only. No valid release writes or secret output.
import assert from "node:assert/strict";
process.on("uncaughtException", (error) => {
  const message = String(error.message)
    .slice(0, 1000)
    .replaceAll("%", "%25")
    .replaceAll("\r", "%0D")
    .replaceAll("\n", "%0A");
  console.error(`::error title=Live readiness failure::${message}`);
  process.exitCode = 1;
});
const origin = new URL(process.argv[2] ?? "https://cbmz.netlify.app");
if (
  origin.protocol !== "https:" ||
  !/^((deploy-preview-\d+--)?)cbmz\.netlify\.app$/.test(origin.hostname)
)
  throw Error("Expected official site or its Netlify preview");
let ready = false;
let last = { status: 0, error: "no_response", missing: [] };
for (let attempt = 0; attempt < 4; attempt++) {
  try {
    const response = await fetch(
      new URL(`/api/health?validation=${Date.now()}-${attempt}`, origin),
      {
        redirect: "error",
        signal: AbortSignal.timeout(55000),
      },
    );
    const text = await response.text();
    let health;
    try {
      health = JSON.parse(text);
    } catch {
      health = { error: "non_json_response" };
    }
    last = {
      status: response.status,
      request_id: response.headers.get("x-request-id") ?? "absent",
      implementation:
        response.headers.get("x-mozhi-backend-revision") ?? "unknown",
      missing: Array.isArray(health.missing_configuration)
        ? health.missing_configuration.filter((role) =>
            ["database_identity", "database_authentication"].includes(role),
          )
        : [],
      error:
        typeof health.error === "string" && /^[a-z_]{1,80}$/.test(health.error)
          ? health.error.replace(/^nxdb_/, "database_")
          : "none",
    };
    const trace = response.headers.get("x-mozhi-preview-probe-trace");
    if (!response.ok && trace && trace.length <= 8192) {
      try {
        const decoded = JSON.parse(
          Buffer.from(trace, "base64url").toString("utf8"),
        );
        console.log(
          `::warning title=Preview capability diagnostics::${JSON.stringify(decoded).replaceAll("nxdb_", "database_").replaceAll("%", "%25").replaceAll("\r", "%0D").replaceAll("\n", "%0A")}`,
        );
      } catch {}
    }
    if (!response.ok)
      console.log(
        `::warning title=Backend readiness attempt::HTTP ${last.status}; ${last.error}; request ${last.request_id}; implementation ${last.implementation}`,
      );
    console.log(
      JSON.stringify({
        check: "health",
        attempt: attempt + 1,
        status: response.status,
        error: last.error === "none" ? null : last.error,
        database: health.nxdb ?? null,
        sdk: health.sdk?.version ?? null,
        cas_proof: response.headers.get("x-mozhi-cas-proof"),
      }),
    );
    if (
      response.ok &&
      health.status === "ok" &&
      health.nxdb === "connected" &&
      health.binary_storage === "private_startup_round_trip_verified" &&
      health.atomic_catalog_cas === "startup_concurrent_probe_passed" &&
      health.sdk?.package === "nxmirror-db" &&
      health.sdk?.version === "1.1.1" &&
      response.headers.get("x-mozhi-cas-proof") === "returning-owner-v2"
    ) {
      ready = true;
      break;
    }
  } catch {
    console.log(
      JSON.stringify({
        check: "health",
        attempt: attempt + 1,
        error: "network_or_timeout",
      }),
    );
  }
  if (attempt < 3)
    await new Promise((resolve) => setTimeout(resolve, 1000 * 2 ** attempt));
}
if (!ready)
  console.log(
    `::error title=Live database readiness blocked::HTTP ${last.status}; ${last.error}; request ${last.request_id}; implementation ${last.implementation}; missing roles: ${last.missing.join(",") || "none"}. No release was published.`,
  );
assert.ok(
  ready,
  "Live database health/authentication/schema check did not pass. Do not claim production integration.",
);
// An invalid operation must reach validation without authorization, creating
// no upload session, binary, draft or publication.
const invalidOperation = await fetch(new URL("/api/releases/upload", origin), {
  method: "POST",
  redirect: "error",
  headers: { "Content-Type": "application/json" },
  body: "{}",
});
assert.equal(
  invalidOperation.status,
  400,
  "Keyless invalid upload must return validation HTTP 400",
);
assert.equal((await invalidOperation.json()).error, "invalid_upload_operation");
const releases = await fetch(new URL("/api/releases", origin), {
  redirect: "error",
});
assert.equal(releases.status, 200, "Public catalog must return HTTP 200");
const catalog = await releases.json();
assert.ok(Array.isArray(catalog.releases));
const installer = await fetch(new URL("/install.sh", origin), {
  redirect: "error",
});
assert.equal(installer.status, 200, "Public installer must return HTTP 200");
assert.ok(
  (await installer.text()).startsWith("#!/bin/sh"),
  "Installer must be shell, not HTML",
);
console.log(
  "Live SDK authentication/schema/private storage/concurrent CAS, public catalog, keyless upload validation and single installer delivery passed. Actual binary upload/publish/rollback is a separate manual gate.",
);
