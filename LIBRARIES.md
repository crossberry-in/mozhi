# Mozhi Libraries

Mozhi libraries are reusable packages that can be installed and imported by
`.mz` programs. Use the current package manager commands below.

## Install the CLI

```sh
npm install -g @crossberryweb/mozhi@latest
mz --version                       # Mozhi 3.10.0
```

`mozhi` and `mz` are equivalent names for the same CLI. The npm package
bundles Linux x64/ARM64 runtimes. Source-library imports run in interpreter
mode and do not require a C compiler, Rust or a separate Mozhi tool.

## Install a library

```sh
mz install strings
mz install nx:mytool
mz install @owner/repository
mz list
mz search web
mz uninstall strings
```

## Import

```mozhi
import strings
echo(strings.reverse("hello"))

import tool from "mytool"
echo(tool.hello())
```

Packages are installed globally by default. Use `--local` to install into
the current project:

```sh
mz install nx:mytool --local
```

## Create a package

```sh
mz pkg new mytool
cd mytool
mz pkg check
mz pkg build
```

A package includes a manifest, an importable Mozhi entry module, and optional
examples and tests. You can publish a versioned package release and let users
install it by its package name or repository release.

## Optional native tools

Packages may distribute a platform-specific executable alongside importable
source. Authors use `mz build` or `mz pkg build . --native` with a host C
compiler; the Mozhi compiler is already integrated in npm 3.10.0.
Executables are not importable modules, and native mode does not yet support
package imports. See [native builds](docs/BUILD.md) for supported features.

## Documentation

See the [Mozhi Packages guide](docs/PACKAGES.md) for registry selection,
NxMirror installs, version pinning, import resolution, package integrity,
dependencies, and publishing.

For language syntax and built-in modules, see the
[public Mozhi documentation](https://crossberry-in.github.io/mozhi-doc/).
