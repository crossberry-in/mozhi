import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { readFile } from "node:fs/promises";
import test from "node:test";

const agent = new URL("../agent/releases.mjs", import.meta.url);

test("release client rejects missing/short/header-invalid keys before network access without printing them", () => {
  for (const key of ["", "mztest", "private-key-sentinel-".repeat(2) + "\n"]) {
    const result = spawnSync(
      process.execPath,
      [agent.pathname, "inspect", "--version", "3.12.0"],
      {
        env: { ...process.env, NXMIRROR_API_KEY: key },
        encoding: "utf8",
        timeout: 5000,
      },
    );
    assert.equal(result.error, undefined);
    assert.equal(result.status, 1);
    assert.match(result.stderr, /at least 32 characters/);
    if (key) assert.ok(!result.stderr.includes(key.trim()));
    assert.equal(result.stdout, "");
  }
});

test("3.12 release command pins the version, not credentials or automatic publication", async () => {
  const pkg = JSON.parse(
    await readFile(new URL("../package.json", import.meta.url), "utf8"),
  );
  assert.equal(
    pkg.scripts["release:3.12"],
    "node agent/releases.mjs --version 3.12.0",
  );
});
