'use strict';
/*
 * Mozhi package manager — `mz pkg new` scaffolding.
 *
 * Creates a ready-to-publish package: manifest, entry module, example,
 * test, README, MIT license, .gitattributes (keeps CI out of the release
 * zip) and a GitHub Actions workflow that automatically attaches
 * <name>.mz.pkg.zip to the release whenever a v* tag is pushed.
 */

const fs = require('fs');
const path = require('path');

function renderReleaseWorkflow(pkgName) {
  return `name: Release

# Automatic package release: pushing a tag like v1.0.0 builds
# ${pkgName}.mz.pkg.zip and attaches it to a GitHub release.
# 'mz install @<owner>/<repo>' downloads exactly this asset.

on:
  push:
    tags: ['v*']

permissions:
  contents: write

jobs:
  release:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v4

      - name: Read package metadata
        id: meta
        run: |
          NAME=$(sed -n 's/^name[[:space:]]*=[[:space:]]*"\\([^"]*\\)".*/\\1/p' mozhi.toml | head -1)
          VERSION=$(sed -n 's/^version[[:space:]]*=[[:space:]]*"\\([^"]*\\)".*/\\1/p' mozhi.toml | head -1)
          if [ -z "$NAME" ] || [ -z "$VERSION" ]; then
            echo "mozhi.toml must define name and version" >&2
            exit 1
          fi
          if [ "\${GITHUB_REF_NAME#v}" != "$VERSION" ]; then
            echo "tag \${GITHUB_REF_NAME} does not match mozhi.toml version $VERSION" >&2
            exit 1
          fi
          echo "name=$NAME" >> "$GITHUB_OUTPUT"
          echo "version=$VERSION" >> "$GITHUB_OUTPUT"

      - name: Verify package structure
        run: |
          test -f mozhi.toml
          test -f src/mod.mz
          echo "package structure OK: \${{ steps.meta.outputs.name }} v\${{ steps.meta.outputs.version }}"

      - name: Build ${pkgName}.mz.pkg.zip
        run: |
          # git archive respects .gitattributes export-ignore, so .github/
          # never lands in the package zip. The zip contains a single
          # top-level directory named after the package.
          git archive --format=zip --prefix="\${{ steps.meta.outputs.name }}/" \\
            -o "\${{ steps.meta.outputs.name }}.mz.pkg.zip" HEAD
          unzip -l "\${{ steps.meta.outputs.name }}.mz.pkg.zip"

      - name: Create release
        env:
          GH_TOKEN: \${{ github.token }}
        run: |
          gh release create "\${{ github.ref_name }}" \\
            "\${{ steps.meta.outputs.name }}.mz.pkg.zip" \\
            --repo "\${{ github.repository }}" \\
            --title "\${{ steps.meta.outputs.name }} \${{ github.ref_name }}" \\
            --generate-notes
`;
}

function scaffold(name, dir) {
  if (!/^[a-z][a-z0-9_-]*$/i.test(name)) {
    throw new Error('invalid package name "' + name + '" — use letters, digits, - and _ (starting with a letter)');
  }
  const root = path.resolve(dir || name);
  if (fs.existsSync(root) && fs.readdirSync(root).length) {
    throw new Error('directory not empty: ' + root);
  }
  const year = new Date().getFullYear();
  const files = new Map([
    ['mozhi.toml', `# ${name} — Mozhi package manifest
[package]
name = "${name}"
version = "0.1.0"
description = "TODO: one-line description of ${name}"
license = "MIT"
category = "general"

[module]
# The file the interpreter loads for 'import ${name}'.
entry = "src/mod.mz"

# Declare dependencies on registry packages here; 'mz install'
# resolves them recursively (semver ranges: "1.2.3", ">=1.0.0 <2.0.0",
# "^1.2.3", "~1.2.3", "*").
[dependencies]

[test]
# directory 'mz pkg test' scans for *.test.mz files
tests = "tests"
`],
    ['src/mod.mz', `# ${name} v0.1.0 — entry module
#
# Everything defined here is exposed on the module object:
#   import ${name}
#   ${name}.hello("world")

fn hello(who) {
    return "hello, " + who + "!"
}

fn version() {
    return "0.1.0"
}
`],
    ['examples/demo.mz', `# Run with:  mozhi run examples/demo.mz
import ${name}

echo(${name}.hello("Mozhi"))
echo("version: " + ${name}.version())
`],
    ['tests/' + name + '.test.mz', `# Run with:  mz pkg test
import ${name} from "../src/mod.mz"

assert_eq(${name}.hello("x"), "hello, x!")
assert_eq(${name}.version(), "0.1.0")
echo("tests/${name}: all assertions passed")
`],
    ['README.md', `# ${name}

TODO: description.

## Install

\`\`\`bash
mz install @<your-github-username>/${name}
\`\`\`

## Usage

\`\`\`mozhi
import ${name}

echo(${name}.hello("Mozhi"))
\`\`\`

## Develop

\`\`\`bash
mozhi test              # run tests/
mozhi run examples/demo.mz
mz pkg check            # verify package structure
mz pkg test             # run tests/
mz pkg build            # build ${name}.mz.pkg.zip locally
\`\`\`

## Release

\`\`\`bash
# 1. set the version in mozhi.toml
# 2. commit and tag — GitHub Actions builds the release zip automatically
git commit -am "release 0.1.0"
git tag v0.1.0
git push origin main v0.1.0
\`\`\`
`],
    ['LICENSE', `MIT License

Copyright (c) ${year} ${name} authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
`],
    ['.gitignore', '*.mz.pkg.zip\n.mozhi/\n'],
    ['.gitattributes', '# keep CI configuration out of release zips\n.github export-ignore\n'],
    ['.github/workflows/release.yml', renderReleaseWorkflow(name)],
  ]);

  for (const [rel, content] of files) {
    const target = path.join(root, rel);
    fs.mkdirSync(path.dirname(target), { recursive: true });
    fs.writeFileSync(target, content);
  }
  return { root, files: files.size };
}

module.exports = { scaffold, renderReleaseWorkflow };
