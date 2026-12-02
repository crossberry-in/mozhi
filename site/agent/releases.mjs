#!/usr/bin/env node
// Agent client: upload and publish are deliberately separate commands.
import { createReadStream } from "node:fs";
import { readFile, stat } from "node:fs/promises";
import { createHash } from "node:crypto";
import { inspectArchive } from "../server/release-archive.mjs";
import { parseArgs } from "node:util";
const { values, positionals } = parseArgs({
  args: process.argv.slice(2),
  allowPositionals: true,
  options: {
    origin: { type: "string", default: "https://cbmz.netlify.app" },
    version: { type: "string" },
    arch: { type: "string" },
    file: { type: "string" },
    notes: { type: "string" },
    notices: { type: "string" },
    channel: { type: "string", default: "experimental" },
    "smoke-mode": { type: "string", default: "run" },
  },
});
const origin = new URL(values.origin);
if (
  origin.protocol !== "https:" ||
  origin.username ||
  origin.password ||
  origin.pathname !== "/" ||
  origin.search ||
  origin.hash
)
  throw Error("A trusted HTTPS origin is required");
async function api(path, method = "GET", body) {
  const r = await fetch(new URL(path, origin), {
    method,
    redirect: "error",
    signal: AbortSignal.timeout(55000),
    headers: {
      ...(Buffer.isBuffer(body)
        ? {
            "Content-Type": "application/octet-stream",
            "X-Content-SHA256": createHash("sha256").update(body).digest("hex"),
          }
        : { "Content-Type": "application/json" }),
    },
    body:
      body === undefined
        ? undefined
        : Buffer.isBuffer(body)
          ? body
          : JSON.stringify(body),
  });
  const result = await r.json();
  if (!r.ok)
    throw Error(
      `${r.status}: ${result.error ?? "request_failed"} (${result.request_id ?? ""})`,
    );
  return result;
}
const version = values.version;
if (!/^\d+\.\d+\.\d+$/.test(version ?? ""))
  throw Error("--version is required");
let result;
if (positionals[0] === "upload") {
  if (
    !["linux-aarch64", "linux-x86_64"].includes(values.arch) ||
    !values.file ||
    !values.notes ||
    !values.notices
  )
    throw Error(
      "upload requires --version --arch --file --notes FILE --notices FILE",
    );
  const info = await stat(values.file);
  if (!info.isFile() || info.size < 64 || info.size > 16777216)
    throw Error("Archive must be a regular file of 64 bytes–16 MiB");
  if (!values.file.endsWith(".tar.gz"))
    throw Error("Release upload requires a .tar.gz archive, not a raw .bin");
  const inspected = inspectArchive(
    await readFile(values.file),
    values.arch,
    version,
  );
  if (inspected.notices !== (await readFile(values.notices, "utf8")))
    throw Error("License notices must match the complete archive notices");
  const hash = createHash("sha256");
  for await (const part of createReadStream(values.file)) hash.update(part);
  const u = await api("/api/releases/upload", "POST", {
    operation: "begin_archive",
    version,
    architecture: values.arch,
    size: info.size,
    sha256: hash.digest("hex"),
    release_notes: await readFile(values.notes, "utf8"),
    license_notices: await readFile(values.notices, "utf8"),
    channel: values.channel,
    smoke_mode: values["smoke-mode"],
  });
  let index = 0;
  for await (const part of createReadStream(values.file, {
    highWaterMark: u.part_size,
  }))
    await api(
      `/api/releases/upload?upload_id=${u.upload_id}&part=${index++}`,
      "POST",
      part,
    );
  result = await api("/api/releases/upload", "POST", {
    operation: "complete",
    upload_id: u.upload_id,
  });
  console.error(
    "Archive uploaded and verified. New releases remain drafts until an explicit publish; a legacy published release only receives an identical-binary archive attachment.",
  );
} else if (positionals[0] === "inspect")
  result = await api(`/api/releases/${version}?draft=1`);
else if (["publish", "rollback"].includes(positionals[0]))
  result = await api(`/api/releases/${version}/${positionals[0]}`, "POST", {});
else if (positionals[0] === "delete-draft")
  result = await api(`/api/releases/${version}`, "DELETE");
else throw Error("Commands: upload, inspect, publish, rollback, delete-draft");
console.log(JSON.stringify(result, null, 2));
