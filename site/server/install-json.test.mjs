import test from "node:test";
import assert from "node:assert/strict";
import { readFile, mkdtemp, writeFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { spawnSync } from "node:child_process";

const shell = await readFile(
  new URL("../public/install.sh", import.meta.url),
  "utf8",
);
const decoder = shell.slice(
  shell.indexOf("# Strict bounded JSON decoder."),
  shell.indexOf('case "${HOME:-}"'),
);
const validGen = shell
  .split("\n")
  .find((line) => line.startsWith("valid_gen()"));
const harness = `set -eu\numask 077\nLC_ALL=C; export LC_ALL\nfail() { printf '%s\\n' "$*" >&2; exit 1; }\n${decoder}\n${validGen}\nARCH=$3\njson_parse "$1" "$2" "$4"\n`;
const digest = "a".repeat(64);
function metadata(arch = "linux-x86_64") {
  return {
    version: "3.12.0",
    status: "published",
    channel: "experimental",
    release_date: "2026-11-27",
    release_notes: "Native experimental release",
    publication_timestamp: "2026-11-27T12:00:00.123Z",
    architectures: [arch],
    filenames: [arch + ".bin"],
    license_notices: "License\nTamil தமிழ் — Unicode 😀\n",
    files: {
      [arch]: {
        filename: arch + ".bin",
        url: `/3.12.0/${arch}.bin`,
        sha256: digest,
        size: 890464,
      },
    },
    runtime: { smoke_mode: "run", glibc_min: "2.34" },
  };
}
async function parser(t) {
  const dir = await mkdtemp(join(tmpdir(), "mozhi-json-"));
  t.after(() => rm(dir, { recursive: true, force: true }));
  return async (input, kind = "metadata", arch = "linux-x86_64") => {
    const file = join(dir, "input.json");
    const legal = join(dir, "LICENSE");
    await writeFile(file, Buffer.isBuffer(input) ? input : input);
    const result = spawnSync(
      "sh",
      ["-c", harness, "json-test", kind, file, arch, legal],
      { encoding: "utf8", timeout: 10000 },
    );
    return { ...result, legal };
  };
}

test("strict shell decoder accepts both CPUs, arbitrary key order, whitespace and escaped Unicode without changing notices", async (t) => {
  const parse = await parser(t);
  for (const arch of ["linux-x86_64", "linux-aarch64"]) {
    const value = metadata(arch);
    const sorted = Object.fromEntries(Object.entries(value).reverse());
    for (const input of [
      JSON.stringify(value),
      JSON.stringify(sorted, null, 2),
      JSON.stringify(value)
        .replaceAll("தமிழ்", "\\u0ba4\\u0bae\\u0bbf\\u0bb4\\u0bcd")
        .replaceAll("😀", "\\ud83d\\ude00")
        .replace('"version"', '"\\u0076ersion"'),
    ]) {
      const result = await parse(" \r\n\t" + input + "\r\n", "metadata", arch);
      assert.equal(result.error, undefined);
      assert.equal(result.status, 0, result.stderr);
      assert.equal(result.stdout, `3.12.0 ${digest} 890464 run 2.34\n`);
      assert.equal(
        await readFile(result.legal, "utf8"),
        value.license_notices + "\n",
      );
    }
  }
});

test("strict shell decoder preserves full-size notices, every JSON escape and UTF-8 boundary", async (t) => {
  const parse = await parser(t);
  const value = metadata();
  value.license_notices =
    '"\\/\b\f\n\r\t' +
    String.fromCodePoint(
      0x7f,
      0x80,
      0x7ff,
      0x800,
      0xd7ff,
      0xe000,
      0xffff,
      0x10000,
      0x10ffff,
    ) +
    "\n";
  const raw = await parse(JSON.stringify(value));
  assert.equal(raw.status, 0, raw.stderr);
  assert.equal(await readFile(raw.legal, "utf8"), value.license_notices + "\n");
  const escaped = await parse(
    JSON.stringify(value)
      .replaceAll(String.fromCodePoint(0x10000), "\\ud800\\udc00")
      .replaceAll(String.fromCodePoint(0x10ffff), "\\udbff\\udfff"),
  );
  assert.equal(escaped.status, 0, escaped.stderr);
  assert.equal(
    await readFile(escaped.legal, "utf8"),
    value.license_notices + "\n",
  );
  value.license_notices = "L".repeat(32768);
  const full = await parse(JSON.stringify(value));
  assert.equal(full.status, 0, full.stderr);
  assert.equal(
    await readFile(full.legal, "utf8"),
    value.license_notices + "\n",
  );
});

test("strict shell decoder rejects malformed JSON, duplicate decoded keys, invalid UTF-8 and schema attacks", async (t) => {
  const parse = await parser(t);
  const good = JSON.stringify(metadata());
  const cases = [
    "",
    "null",
    "[]",
    "true",
    "{}",
    good + "{}",
    good.slice(0, -1),
    good + "x",
    good.replace('"version":', '"version":"3.12.0","version":'),
    good.replace('"version":', '"\\u0076ersion":"3.12.0","version":'),
    good.replace('"size":890464', '"size":890464,"\\u0073ize":890464'),
    good.replace(
      '"smoke_mode":"run"',
      '"smoke_mode":"run","smoke_mode":"file"',
    ),
    good.replace('"version":', '"version" '),
    good.replace(/}$/, ",}"),
    good.replace('"size":890464', '"size":0890464'),
    good.replace('"size":890464', '"size":+890464'),
    good.replace('"size":890464', '"size":890464.'),
    good.replace('"size":890464', '"size":890464e'),
    good.replace('"license_notices":', '"unknown":[],"license_notices":'),
    good.replace("License", "Bad\nLicense"),
    good.replace("License", "Bad\tLicense"),
    good.replace("License", "\\x41"),
    good.replace("License", "\\u0000"),
    good.replace("License", "\\ud800"),
    good.replace("License", "\\udfff"),
    good.replace("License", "\\ud800\\u0041"),
    good.replace("License", "\\uZZZZ"),
    Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), Buffer.from(good)]),
    Buffer.from(good.replace("License", "Bad\0License")),
    ...[
      [0xc0, 0x80],
      [0xe0, 0x80, 0x80],
      [0xed, 0xa0, 0x80],
      [0xf4, 0x90, 0x80, 0x80],
      [0xff],
      [0x80],
      [0xf0, 0x90],
    ].map((bad) =>
      Buffer.concat([
        Buffer.from(good.split("License")[0]),
        Buffer.from(bad),
        Buffer.from(good.split("License").slice(1).join("License")),
      ]),
    ),
    " ".repeat(98305) + good,
  ];
  for (const [index, input] of cases.entries()) {
    const result = await parse(input);
    assert.equal(result.error, undefined, `case ${index}`);
    assert.notEqual(result.status, 0, `malformed case ${index} accepted`);
    assert.equal(result.stdout, "", `case ${index} leaked trusted fields`);
  }
});

test("strict shell metadata schema rejects missing fields, unexpected types and invalid values", async (t) => {
  const parse = await parser(t);
  const changes = [
    (m) => (m.version = "03.12.0"),
    (m) => (m.version = "3.12.0-preview"),
    (m) => (m.version = 312),
    (m) => (m.status = "draft"),
    (m) => (m.status = true),
    (m) => (m.license_notices = ""),
    (m) => (m.license_notices = {}),
    (m) => (m.files = []),
    (m) => (m.files["linux-x86_64"].filename = "../mz"),
    (m) => (m.files["linux-x86_64"].url = "https://evil.example/mz"),
    (m) => (m.files["linux-x86_64"].url = "/3.11.0/linux-x86_64.bin"),
    (m) => (m.files["linux-x86_64"].url = "/3.12.0/linux-aarch64.bin"),
    (m) => (m.files["linux-x86_64"].sha256 = digest + "\nBAD"),
    (m) => (m.files["linux-x86_64"].sha256 = "A".repeat(64)),
    (m) => (m.files["linux-x86_64"].sha256 = []),
    ...[0, 63, 16777217, -64, 890464.5, "890464", true, null, {}].map(
      (size) => (m) => (m.files["linux-x86_64"].size = size),
    ),
    (m) => (m.runtime.smoke_mode = "shell"),
    (m) => (m.runtime.smoke_mode = []),
    (m) => (m.runtime.glibc_min = "2.17"),
    (m) => (m.runtime.glibc_min = 2.34),
    (m) => (m.architectures = ["linux-x86_64", "linux-x86_64"]),
    (m) => (m.architectures = ["linux-aarch64"]),
    (m) => (m.architectures = []),
    (m) => (m.filenames = ["linux-aarch64.bin"]),
    (m) => (m.architectures = ["windows-x64"]),
    (m) => (m.filenames = ["mz"]),
    (m) => (m.channel = "preview"),
    (m) => (m.release_notes = []),
    (m) => (m.files["linux-other"] = m.files["linux-x86_64"]),
    ...["version", "status", "license_notices", "files", "runtime"].map(
      (key) => (m) => delete m[key],
    ),
    ...["filename", "url", "sha256", "size"].map(
      (key) => (m) => delete m.files["linux-x86_64"][key],
    ),
    (m) => delete m.runtime.smoke_mode,
    (m) => delete m.runtime.glibc_min,
  ];
  for (const [index, change] of changes.entries()) {
    const m = metadata();
    change(m);
    const result = await parse(JSON.stringify(m));
    assert.notEqual(result.status, 0, `schema mutation ${index} accepted`);
    assert.equal(result.stdout, "");
  }
});

test("receipt and journal JSON are fully parsed and reject duplicate keys and injection", async (t) => {
  const parse = await parser(t);
  const receipt = {
    version: "3.12.0",
    architecture: "linux-x86_64",
    sha256: digest,
    size: 890464,
    metadata_sha256: digest,
    license_sha256: digest,
  };
  assert.equal((await parse(JSON.stringify(receipt), "receipt")).status, 0);
  assert.notEqual(
    (await parse(JSON.stringify(receipt), "receipt", "linux-aarch64")).status,
    0,
  );
  const journal = { old: "", new: "releases/3.12.0.AbCd1234", had_bin: 0 };
  assert.equal(
    (await parse(JSON.stringify(journal), "journal")).stdout,
    "- releases/3.12.0.AbCd1234 0\n",
  );
  for (const [kind, input] of [
    [
      "receipt",
      JSON.stringify(receipt).replace(
        '"sha256":',
        '"sha256":"' + digest + '","sha256":',
      ),
    ],
    ["receipt", JSON.stringify({ ...receipt, size: "890464" })],
    ["receipt", JSON.stringify({ ...receipt, metadata_sha256: null })],
    ["journal", JSON.stringify(journal).replace('"old":', '"old":"","old":')],
    ["journal", JSON.stringify({ ...journal, new: "releases/../../mz" })],
    ["journal", JSON.stringify({ ...journal, had_bin: "0" })],
    ["journal", JSON.stringify({ ...journal, had_bin: 2 })],
    [
      "journal",
      JSON.stringify({ ...journal, new: "$(touch /tmp/mozhi-no-execute)" }),
    ],
  ])
    assert.notEqual((await parse(input, kind)).status, 0, kind + input);
});

test("tar.gz metadata binds canonical archive URL, executable path, independent hashes and sizes", async (t) => {
  const parse = await parser(t);
  for (const arch of ["linux-x86_64", "linux-aarch64"]) {
    const valid = metadata(arch);
    valid.filenames = [arch + ".tar.gz"];
    Object.assign(valid.files[arch], {
      filename: arch + ".tar.gz",
      url: `/3.12.0/${arch}.tar.gz`,
      format: "tar.gz",
      executable: {
        path: `mozhi/${arch}/bin/mz`,
        sha256: "b".repeat(64),
        size: 900000,
      },
    });
    const good = await parse(JSON.stringify(valid), "metadata", arch);
    assert.equal(good.status, 0, good.stderr);
    assert.equal(
      good.stdout,
      `3.12.0 ${digest} 890464 run 2.34 ${"b".repeat(64)} 900000 tar.gz\n`,
    );
    for (const mutate of [
      (m) => {
        delete m.files[arch].executable;
      },
      (m) => {
        delete m.files[arch].executable.path;
      },
      (m) => {
        m.files[arch].executable.path = "../mz";
      },
      (m) => {
        m.files[arch].executable.sha256 = "X".repeat(64);
      },
      (m) => {
        m.files[arch].executable.size = 16777217;
      },
      (m) => {
        m.files[arch].url = `/3.12.0/${arch}.bin`;
      },
      (m) => {
        m.files[arch].url = "https://evil.example/file.tar.gz";
      },
      (m) => {
        m.files[arch].format = "zip";
      },
    ]) {
      const bad = structuredClone(valid);
      mutate(bad);
      assert.notEqual(
        (await parse(JSON.stringify(bad), "metadata", arch)).status,
        0,
      );
    }
  }
});
