// Public deployment checks only. No API key, release writes or secret output.
import assert from "node:assert/strict";
const origin = new URL(process.argv[2] ?? "https://cbmz.netlify.app");
if (
  origin.protocol !== "https:" ||
  !/^((deploy-preview-\d+--)?)cbmz\.netlify\.app$/.test(origin.hostname)
)
  throw Error("Expected official site or its Netlify preview");
let ready = false;
let last = { status: 0, error: "no_response", missing: [] };
for (let attempt = 0; attempt < 10; attempt++) {
  try {
    const response = await fetch(new URL("/api/health", origin), {
      redirect: "error",
      signal: AbortSignal.timeout(15000),
    });
    const text = await response.text();
    let health;
    try {
      health = JSON.parse(text);
    } catch {
      health = { error: "non_json_response" };
    }
    last = {
      status: response.status,
      missing: Array.isArray(health.missing_configuration)
        ? health.missing_configuration.filter((role) =>
            [
              "database_identity",
              "database_authentication",
              "upload_authentication",
            ].includes(role),
          )
        : [],
      error:
        typeof health.error === "string" && /^[a-z_]{1,80}$/.test(health.error)
          ? health.error
          : "none",
    };
    console.log(
      JSON.stringify({
        check: "health",
        attempt: attempt + 1,
        status: response.status,
        error: health.error ?? null,
        nxdb: health.nxdb ?? null,
        sdk: health.sdk?.version ?? null,
      }),
    );
    if (
      response.ok &&
      health.status === "ok" &&
      health.nxdb === "connected" &&
      health.binary_storage === "private_startup_round_trip_verified" &&
      health.atomic_catalog_cas === "startup_concurrent_probe_passed" &&
      health.sdk?.package === "nxmirror-db" &&
      health.sdk?.version === "1.1.1"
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
  if (attempt < 9) await new Promise((resolve) => setTimeout(resolve, 6000));
}
if (!ready)
  console.log(
    `::error title=Live NxDB readiness blocked::HTTP ${last.status}; ${last.error}; missing roles: ${last.missing.join(",") || "none"}. No release was published.`,
  );
assert.ok(
  ready,
  "Live NxDB health/authentication/schema check did not pass. Do not claim production integration.",
);
const unauthorized = await fetch(new URL("/api/releases/upload", origin), {
  method: "POST",
  redirect: "error",
  headers: { "Content-Type": "application/json" },
  body: "{}",
});
assert.equal(unauthorized.status, 401);
const invalidKey = await fetch(new URL("/api/releases/upload", origin), {
  method: "POST",
  redirect: "error",
  headers: {
    "Content-Type": "application/json",
    Authorization: "Bearer invalid-test-key-not-a-credential",
  },
  body: "{}",
});
assert.equal(invalidKey.status, 401);
const releases = await fetch(new URL("/api/releases", origin), {
  redirect: "error",
});
assert.equal(releases.status, 200);
const catalog = await releases.json();
assert.ok(Array.isArray(catalog.releases));
const installer = await fetch(new URL("/install.sh", origin), {
  redirect: "error",
});
assert.equal(installer.status, 200);
assert.ok((await installer.text()).startsWith("#!/bin/sh"));
console.log(
  "Live SDK authentication/schema/private storage/concurrent CAS, public catalog, unauthorized-write rejection and single installer delivery passed. Authorized binary upload/publish/rollback is a separate manual gate.",
);
