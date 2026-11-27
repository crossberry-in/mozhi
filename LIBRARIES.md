# Mozhi Libraries

Mozhi libraries are reusable packages that can be installed and imported by
`.mz` programs. Use the current package manager commands below.

## Install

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

## Documentation

See the [Mozhi Packages guide](docs/PACKAGES.md) for registry selection,
NxMirror installs, version pinning, import resolution, package integrity,
dependencies, and publishing.

For language syntax and built-in modules, see the
[public Mozhi documentation](https://crossberry-in.github.io/mozhi-doc/).
