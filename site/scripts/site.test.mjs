import test from "node:test";
import assert from "node:assert/strict";
import {
  readFileSync,
  existsSync,
  mkdtempSync,
  writeFileSync,
  rmSync,
  mkdirSync,
} from "node:fs";
import { spawnSync } from "node:child_process";
import { join, resolve } from "node:path";
import { tmpdir } from "node:os";

const root = resolve(new URL("../", import.meta.url).pathname);
const repo = resolve(root, "..");
const out = join(root, "out");
const routes = ["/", "/docs/", "/playground/", "/roadmap/", "/releases/"];

test("all pages are statically exported with titles and one main landmark", () => {
  for (const route of routes) {
    const html = readFileSync(join(out, route, "index.html"), "utf8");
    assert.match(html, /<title>[^<]+<\/title>/);
    assert.equal((html.match(/<main\b/g) || []).length, 1);
    assert.equal((html.match(/<h1\b/g) || []).length, 1);
    assert.match(html, /Skip to content/);
    assert.doesNotMatch(html, /https?:\/\/fonts\.(?:googleapis|gstatic)\.com/);
  }
  assert.ok(existsSync(join(out, "404.html")));
});

test("all same-origin page, image, script and stylesheet links resolve in the static export", () => {
  for (const route of routes) {
    const html = readFileSync(join(out, route, "index.html"), "utf8");
    for (const match of html.matchAll(
      /(?:href|src)="(\/[^"?#]*)(?:[?#][^"]*)?"/g,
    )) {
      const path = decodeURIComponent(match[1]);
      if (path === "") continue;
      const destination = path.endsWith("/")
        ? join(out, path, "index.html")
        : join(out, path);
      assert.ok(
        existsSync(destination),
        `Missing ${match[1]} linked from ${route}`,
      );
    }
  }
});

test("brand assets preserve the supplied originals", () => {
  for (const name of ["mozhi-logo.png", "mozhi-banner.png"]) {
    assert.deepEqual(
      readFileSync(join(root, "public/brand", name)),
      readFileSync(join(repo, "docs/assets", name)),
    );
  }
});

test("site stays private, isolated and excluded from source release archives", () => {
  const pkg = JSON.parse(readFileSync(join(root, "package.json"), "utf8"));
  assert.equal(pkg.private, true);
  const config = readFileSync(join(repo, "netlify.toml"), "utf8");
  assert.match(config, /base = "site"/);
  assert.match(config, /publish = "out"/);
  const attrs = spawnSync(
    "git",
    ["check-attr", "export-ignore", "--", "site"],
    { cwd: repo, encoding: "utf8" },
  );
  assert.equal(attrs.status, 0);
  assert.match(attrs.stdout, /site: export-ignore: set/);
  const release = readFileSync(
    join(repo, "scripts/build-and-release.sh"),
    "utf8",
  );
  assert.match(release, /--exclude='\.\/site'/);
  assert.match(release, /--exclude='\.\/netlify\.toml'/);
  for (const path of ["npm/package.json", "npm/native-package.json"]) {
    const runtime = JSON.parse(readFileSync(join(repo, path), "utf8"));
    assert.ok(!runtime.files.some((entry) => entry.includes("site")));
  }
});

test("Netlify ignore hook builds initially, builds site changes, skips runtime-only changes and fails open on git errors", () => {
  const temp = mkdtempSync(join(tmpdir(), "mozhi-site-ignore-"));
  try {
    const git = join(temp, "git");
    const log = join(temp, "args.json");
    writeFileSync(
      git,
      '#!/usr/bin/env node\nrequire("fs").writeFileSync(process.env.GIT_ARGS_LOG,JSON.stringify(process.argv.slice(2)));process.exit(Number(process.env.FAKE_GIT_EXIT));\n',
      { mode: 0o755 },
    );
    function run(previous, current, status) {
      return spawnSync(process.execPath, ["scripts/netlify-ignore.mjs"], {
        cwd: root,
        env: {
          ...process.env,
          PATH: temp + ":" + process.env.PATH,
          CACHED_COMMIT_REF: previous,
          COMMIT_REF: current,
          FAKE_GIT_EXIT: String(status),
          GIT_ARGS_LOG: log,
        },
      }).status;
    }
    assert.equal(run("", "current", 0), 1);
    assert.equal(run("same", "same", 0), 1);
    assert.equal(run("before", "after", 0), 0);
    assert.equal(run("before", "after", 1), 1);
    assert.equal(run("before", "after", 128), 1);
    assert.deepEqual(JSON.parse(readFileSync(log, "utf8")), [
      "diff",
      "--quiet",
      "before",
      "after",
      "--",
      "site/",
      "netlify.toml",
    ]);
  } finally {
    rmSync(temp, { recursive: true, force: true });
  }
});

test("source tar exclusions omit the website and preserve compiler code", () => {
  const temp = mkdtempSync(join(tmpdir(), "mozhi-site-archive-"));
  try {
    mkdirSync(join(temp, "src/site/out"), { recursive: true });
    mkdirSync(join(temp, "src/compiler"), { recursive: true });
    writeFileSync(join(temp, "src/site/out/index.html"), "website");
    writeFileSync(join(temp, "src/compiler/source.rs"), "compiler");
    writeFileSync(join(temp, "src/netlify.toml"), "config");
    const exclusions = [
      ...readFileSync(
        join(repo, "scripts/build-and-release.sh"),
        "utf8",
      ).matchAll(/--exclude='([^']+)'/g),
    ].map((match) => "--exclude=" + match[1]);
    const tar = join(temp, "release.tar");
    assert.equal(
      spawnSync("tar", [
        ...exclusions,
        "-cf",
        tar,
        "-C",
        join(temp, "src"),
        ".",
      ]).status,
      0,
    );
    const listing = spawnSync("tar", ["tf", tar], { encoding: "utf8" }).stdout;
    assert.match(listing, /compiler\/source.rs/);
    assert.doesNotMatch(listing, /site|netlify/);
  } finally {
    rmSync(temp, { recursive: true, force: true });
  }
});
