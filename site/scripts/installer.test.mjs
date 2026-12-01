import test from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import {
  mkdtempSync,
  mkdirSync,
  writeFileSync,
  readFileSync,
  existsSync,
  rmSync,
  symlinkSync,
  readlinkSync,
  chmodSync,
  linkSync,
  readdirSync,
} from "node:fs";
import { spawnSync } from "node:child_process";
import { tmpdir, arch, platform } from "node:os";
import { join, resolve } from "node:path";

const root = resolve(new URL("../", import.meta.url).pathname);
const script = join(root, "public/install.sh");
const policy = JSON.parse(readFileSync(join(root, "lib/install-release.json")));
const fixture = process.env.MOZHI_INSTALLER_TEST_ARCHIVE;
const nativeFixture = fixture && platform() === "linux" && arch() === "x64";
const hash = (bytes) => createHash("sha256").update(bytes).digest("hex");

function sandbox(run) {
  const dir = mkdtempSync(join(tmpdir(), "mozhi-installer-test-"));
  const home = join(dir, "home with spaces");
  const bin = join(dir, "tools");
  mkdirSync(home);
  mkdirSync(bin);
  const env = {
    ...process.env,
    HOME: home,
    SHELL: "/bin/bash",
    PATH: `${bin}:${process.env.PATH}`,
    ANDROID_ROOT: "",
    ANDROID_DATA: "",
  };
  const shim = (name, text) =>
    writeFileSync(join(bin, name), `#!/bin/sh\nset -eu\n${text}\n`, {
      mode: 0o755,
    });
  const invoke = (...args) =>
    spawnSync("sh", [script, ...args], {
      env,
      encoding: "utf8",
      timeout: 30000,
    });
  const good = (...args) => {
    const result = invoke(...args);
    assert.equal(result.status, 0, result.stderr + result.stdout);
    return result;
  };
  const bad = (pattern, ...args) => {
    const result = invoke(...args);
    assert.notEqual(result.status, 0, result.stdout);
    assert.match(result.stderr, pattern);
    return result;
  };
  const store = join(home, ".local/share/mozhi-website");
  const link = join(home, ".local/bin/mz");
  shim("curl", "echo unexpected-network >&2; exit 90");
  try {
    run({ dir, home, bin, env, shim, invoke, good, bad, store, link });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

function officialDownload(ctx) {
  assert.equal(
    hash(readFileSync(fixture)),
    policy.archive.sha256,
    "Test fixture must be the real approved artifact",
  );
  ctx.env.TEST_ARCHIVE = resolve(fixture);
  ctx.shim(
    "curl",
    `out=
while [ "$#" -gt 0 ]; do
  if [ "$1" = --output ]; then shift; out=$1; fi
  shift
done
cp "$TEST_ARCHIVE" "$out"`,
  );
}

test("installer syntax, approved release pins and exported checksum stay synchronized", () => {
  assert.equal(spawnSync("sh", ["-n", script]).status, 0);
  const source = readFileSync(script, "utf8");
  for (const value of [
    policy.version,
    policy.archive.url,
    policy.archive.sha256,
    policy.terms.sha256,
    ...Object.values(policy.targets).map((t) => t.sha256),
  ])
    assert.ok(source.includes(value));
  assert.equal(
    readFileSync(join(root, "public/install.sha256"), "utf8"),
    `${hash(source)}  install.sh\n`,
  );
  assert.deepEqual(
    readFileSync(join(root, "out/install.sh")),
    readFileSync(script),
  );
  assert.deepEqual(
    readFileSync(join(root, "out/install.sha256")),
    readFileSync(join(root, "public/install.sha256")),
  );
  const html = readFileSync(join(root, "out/install/index.html"), "utf8");
  assert.ok(html.includes(hash(source)), "Page must pin the shipped bootstrap");
  assert.match(html, /sha256sum -c -/);
  const headers = readFileSync(join(root, "public/_headers"), "utf8");
  assert.match(headers, /Referrer-Policy: strict-origin-when-cross-origin/);
  assert.match(
    headers,
    /Permissions-Policy: camera=\(\), microphone=\(\), geolocation=\(\)/,
  );
  assert.match(headers, /Cache-Control: public, max-age=31536000, immutable/);
  assert.match(headers, /Cache-Control: no-cache, no-transform/);
  assert.doesNotMatch(source, /curl[^\n]*\|\s*(?:ba)?sh/);
});

test("help and unsupported platforms fail before touching HOME or downloading", () =>
  sandbox((ctx) => {
    ctx.good("help");
    ctx.shim("uname", "echo Darwin");
    ctx.bad(/Unsupported operating system/, "install");
    assert.deepEqual(readdirSync(ctx.home), []);
    ctx.shim("uname", '[ "$1" = -s ] && echo Linux || echo riscv64');
    ctx.bad(/Unsupported CPU/, "install");
    ctx.shim("uname", '[ "$1" = -s ] && echo Linux || echo x86_64');
    ctx.env.ANDROID_ROOT = "/system";
    ctx.bad(/Native Android/, "install");
    assert.deepEqual(readdirSync(ctx.home), []);
  }));

test("unmanaged status/uninstall are local and preserve unrelated executables", () =>
  sandbox((ctx) => {
    assert.notEqual(ctx.invoke("status").status, 0);
    ctx.good("uninstall");
    mkdirSync(join(ctx.home, ".local/bin"), { recursive: true });
    writeFileSync(ctx.link, "unrelated");
    ctx.bad(/not owned/, "uninstall");
    ctx.bad(/unrelated mz/, "install");
    assert.equal(readFileSync(ctx.link, "utf8"), "unrelated");
  }));

test("symlinked directories and unsafe shell profiles are rejected without download", () => {
  sandbox((ctx) => {
    const elsewhere = join(ctx.dir, "elsewhere");
    mkdirSync(elsewhere);
    symlinkSync(elsewhere, join(ctx.home, ".local"));
    ctx.bad(/symlinked path/, "install");
    assert.deepEqual(readdirSync(elsewhere), []);
  });
  for (const kind of ["symlink", "hardlink", "writable", "edited-block"])
    sandbox((ctx) => {
      const target = join(ctx.dir, "profile");
      writeFileSync(target, "keep me\n");
      const profile = join(ctx.home, ".bash_profile");
      if (kind === "symlink") symlinkSync(target, profile);
      if (kind === "hardlink") linkSync(target, profile);
      if (kind === "writable") {
        writeFileSync(profile, "keep me\n");
        chmodSync(profile, 0o666);
      }
      if (kind === "edited-block")
        writeFileSync(
          profile,
          "# >>> Mozhi website installer PATH >>>\nchanged\n",
        );
      ctx.bad(/symlinked|hardlinked|writable|PATH block/, "install");
      assert.equal(readFileSync(target, "utf8"), "keep me\n");
    });
});

test("unowned stores, existing locks and interrupted markers are preserved", () => {
  for (const marker of ["foreign", ".lock", ".next", ".restore"])
    sandbox((ctx) => {
      mkdirSync(ctx.store, { recursive: true });
      if (marker !== "foreign")
        writeFileSync(
          join(ctx.store, ".owner"),
          "mozhi-website-installer-v1\n",
        );
      if (marker === ".lock") mkdirSync(join(ctx.store, marker));
      else writeFileSync(join(ctx.store, marker), "preserve");
      ctx.bad(/unowned|locked|marker/, "install");
      assert.ok(existsSync(join(ctx.store, marker)));
    });
});

test("download errors, truncation and same-size corruption never reach extraction", () => {
  for (const mode of ["failure", "truncated", "corrupt"])
    sandbox((ctx) => {
      ctx.shim("tar", `touch '${ctx.dir}/extracted'; exit 91`);
      ctx.env.CORRUPT_SIZE = String(policy.archive.size);
      ctx.shim(
        "curl",
        mode === "failure"
          ? "exit 22"
          : `out=
while [ "$#" -gt 0 ]; do
  if [ "$1" = --output ]; then shift; out=$1; fi
  shift
done
${mode === "truncated" ? 'printf bad > "$out"' : 'truncate -s "$CORRUPT_SIZE" "$out"'}`,
      );
      ctx.bad(/download failed|size mismatch|SHA256 mismatch/, "install");
      assert.equal(existsSync(join(ctx.dir, "extracted")), false);
      assert.equal(existsSync(ctx.link), false);
      assert.deepEqual(readdirSync(join(ctx.store, "releases")), []);
    });
});

test(
  "official x86_64 fixture installs, executes, updates, checks status and uninstalls offline",
  { skip: !nativeFixture },
  () =>
    sandbox((ctx) => {
      officialDownload(ctx);
      const profile = join(ctx.home, ".bash_profile");
      writeFileSync(profile, "# custom login\n");
      const original = readFileSync(profile, "utf8");
      ctx.good("install");
      const binary = spawnSync(ctx.link, ["--version"], { encoding: "utf8" });
      assert.equal(binary.stdout.trim(), "Mozhi 3.10.0");
      const current = readlinkSync(join(ctx.store, "current"));
      assert.equal(hash(readFileSync(ctx.link)), policy.targets.x86_64.sha256);
      assert.match(
        readFileSync(profile, "utf8"),
        /Mozhi website installer PATH/,
      );
      ctx.good("update");
      assert.notEqual(readlinkSync(join(ctx.store, "current")), current);
      assert.equal(
        (readFileSync(profile, "utf8").match(/>>> Mozhi/g) || []).length,
        1,
      );
      ctx.shim("curl", "exit 99");
      ctx.good("status");
      ctx.good("uninstall");
      assert.equal(existsSync(ctx.link), false);
      assert.equal(readFileSync(profile, "utf8").trimEnd(), original.trimEnd());
      assert.deepEqual(readdirSync(join(ctx.store, "releases")), []);
      ctx.good("uninstall");
    }),
);

test(
  "PATH opt-out supports redirected dotfiles; edited managed binaries cannot be removed",
  { skip: !nativeFixture },
  () =>
    sandbox((ctx) => {
      officialDownload(ctx);
      const target = join(ctx.dir, "dotfile");
      writeFileSync(target, "untouched\n");
      symlinkSync(target, join(ctx.home, ".profile"));
      ctx.good("install", "--no-modify-path");
      assert.equal(readFileSync(target, "utf8"), "untouched\n");
      ctx.good("status");
      // Remove only our test symlink so uninstall can validate its managed data.
      rmSync(join(ctx.home, ".profile"));
      writeFileSync(ctx.link, "modified");
      ctx.bad(/modified/, "uninstall");
      assert.equal(readFileSync(ctx.link, "utf8"), "modified");
    }),
);

test(
  "a failed update preserves the previous installation and rollback handles post-activation failure",
  { skip: !nativeFixture },
  () =>
    sandbox((ctx) => {
      officialDownload(ctx);
      ctx.good("install");
      const current = readlinkSync(join(ctx.store, "current"));
      ctx.shim("curl", "exit 22");
      ctx.bad(/download failed/, "update");
      assert.equal(readlinkSync(join(ctx.store, "current")), current);
      officialDownload(ctx);
      ctx.env.TEST_STORE = ctx.store;
      ctx.shim(
        "mv",
        `/usr/bin/mv "$@"
case "$*" in *"/.next"*) chmod 600 "$TEST_STORE/current/mz" ;; esac`,
      );
      ctx.bad(/rolling back/, "update");
      assert.equal(readlinkSync(join(ctx.store, "current")), current);
      ctx.good("status");
      assert.deepEqual(readdirSync(join(ctx.store, "releases")), [
        current.slice("releases/".length),
      ]);
    }),
);

test(
  "verified archive extraction still rejects changed binary contents before execution",
  { skip: !nativeFixture },
  () =>
    sandbox((ctx) => {
      officialDownload(ctx);
      ctx.shim("tar", 'printf "#!/bin/sh\\ntouch should-never-execute\\n"');
      ctx.bad(/Executable SHA256/, "install");
      assert.equal(existsSync(ctx.link), false);
    }),
);

test(
  "ARM64 selects only the official ARM64 member and rejects nonmatching execution hosts",
  { skip: !nativeFixture },
  () =>
    sandbox((ctx) => {
      officialDownload(ctx);
      ctx.shim("uname", '[ "$1" = -s ] && echo Linux || echo aarch64');
      ctx.env.TAR_LOG = join(ctx.dir, "tar-log");
      ctx.shim(
        "tar",
        'printf "%s\\n" "$*" >> "$TAR_LOG"\nexec /usr/bin/tar "$@"',
      );
      // x86_64 cannot execute the verified AArch64 ELF in this environment.
      ctx.bad(/cannot run here/, "install");
      assert.match(
        readFileSync(ctx.env.TAR_LOG, "utf8"),
        /package\/bin\/mozhi-linux-arm64/,
      );
      assert.equal(existsSync(ctx.link), false);
    }),
);
