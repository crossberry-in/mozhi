// Local Node app connected to the real configured database, never a fixture.
// Credentials must be environment variables; no credential/row data is logged.
import { createServer } from "node:http";
import NxDB from "nxmirror-db";
import { createService, configuration } from "../server/distribution.mjs";
const credentials = configuration();
const report = {
  mode: "local_app_real_database",
  database: { connected: false, sql_verified: false },
  endpoints: [],
  release_writes: false,
  note: "App health may initialize application tables and run temporary capability probes. No user table is queried. No release upload/publish is performed.",
};
const deadline = setTimeout(() => {
  console.log(
    JSON.stringify(
      { ...report, ready: false, error: "test_deadline" },
      null,
      2,
    ),
  );
  process.exit(1);
}, 60000);
const knownErrors = new Set([
  "network_error",
  "request_failed",
  "rate_limited",
  "invalid_json",
  "authentication_failed",
  "unauthorized",
]);
try {
  const db = await NxDB.connect({
    databaseId: credentials.databaseId,
    ...(credentials.password
      ? { password: credentials.password }
      : { token: credentials.token }),
    timeoutMs: 6000,
    retries: 0,
  });
  // connect() returns a client even on failure; require a real authenticated reply.
  const info = await db.connectInfo();
  if (info.connected !== true) throw new Error("connection_unverified");
  report.database.connected = true;
  const result = await db.query("SELECT 1 AS connected");
  report.database.sql_verified =
    result.rows?.length === 1 && result.rows[0].connected === 1;
} catch (error) {
  report.database.error = knownErrors.has(error.code)
    ? error.code
    : "connection_or_sql_unverified";
  if (Number.isInteger(error.status))
    report.database.http_status = error.status;
}
// Do not print raw SDK/provider logs: they may contain connection information.
const service = createService({ logger() {} });
const server = createServer(async (req, res) => {
  try {
    const response = await service.handle(
      new Request(`http://localhost${req.url}`, { method: "GET" }),
    );
    res.writeHead(response.status, Object.fromEntries(response.headers));
    res.end(Buffer.from(await response.arrayBuffer()));
  } catch {
    res.writeHead(503, { "Content-Type": "application/json" });
    res.end('{"error":"local_database_request_failed"}');
  }
});
try {
  await new Promise((resolve, reject) => {
    server.once("error", reject);
    server.listen(0, "0.0.0.0", resolve);
  });
  const paths = [
    "/api/database/health",
    "/api/releases",
    "/api/releases/latest",
    "/api/apt/status",
  ];
  for (const path of paths) {
    try {
      const response = await fetch(
        `http://127.0.0.1:${server.address().port}${path}`,
        { signal: AbortSignal.timeout(15000) },
      );
      const body = await response.json();
      const entry = { path, http: response.status, passed: response.ok };
      if (path === "/api/database/health")
        entry.passed =
          response.ok &&
          body.database === "connected" &&
          body.atomic_catalog_cas === "startup_concurrent_probe_passed" &&
          response.headers.get("x-mozhi-cas-proof") === "returning-owner-v2";
      if (path === "/api/apt/status")
        entry.passed = response.ok && body.available === true;
      if (
        !entry.passed &&
        typeof body.error === "string" &&
        /^[a-z_]{1,80}$/.test(body.error)
      )
        entry.error = body.error.replace(/^nxdb_/, "database_");
      report.endpoints.push(entry);
    } catch {
      report.endpoints.push({
        path,
        passed: false,
        error: "local_request_timeout_or_failure",
      });
    }
  }
} finally {
  server.closeAllConnections();
  await new Promise((resolve) => server.close(resolve));
  clearTimeout(deadline);
}
// An empty/unactivated distribution must not be confused with a failed DB
// connection. Report those capabilities separately.
report.distribution_ready = report.endpoints.every((entry) => entry.passed);
report.ready =
  report.database.connected &&
  report.database.sql_verified &&
  report.endpoints
    .filter((entry) =>
      ["/api/database/health", "/api/releases"].includes(entry.path),
    )
    .every((entry) => entry.passed);
console.log(JSON.stringify(report, null, 2));
if (!report.ready) process.exitCode = 1;
