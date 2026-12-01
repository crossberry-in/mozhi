# Mozhi Apps — .mz → .pkg → launcher → full window

> **Version scope:** the app/web/package APIs on this page target the 3.10
> full-language CLI, not the experimental 3.11 native scalar runtime. For 3.11
> use the [native manual](native311/index.md): `mz run h.mz`, `mz build h.mz`,
> then `mz run h.mzx`; direct `./h` needs `mz build h.mz --standalone -o h`.
> See [variables](native311/variables.md) and [functions](native311/functions.md)
> for supported code syntax. NXC runtime publication is not installer publication.

Mozhi apps use the same shape as Android's app architecture, with the
parts swapped for Mozhi's own tools. You write app code in **`.mz`**, build
a **`.pkg`** release, **install** it, and the launcher shows its **logo and
name** — clicking it **opens the app in a full window**.

| Android | Mozhi |
| --- | --- |
| Kotlin (`.kt`) sources | Mozhi (`.mz`) sources |
| `AndroidManifest.xml` | `[app]` section of `mozhi.toml` |
| Gradle (`gradle assembleRelease`) | `mz app build` |
| APK / AAB release artifact | `<name>-<version>.pkg` |
| `adb install app.apk` | `mz app install app.pkg` |
| Launcher icon + label | `[app] icon` + project name (`mz app list/home`) |
| Tap icon → full-screen Activity | `mz app open` / `mz app home` → full window |

```
 .mz sources ──mz app build──▶ .pkg release ──mz app install──▶ launcher
                                                                    │
        full app window ◀────────────────────────── tap icon ───────┘
```

This guide describes the app workflow available through the npm 3.10.0 CLI.
Install or upgrade with `npm install -g @crossberryweb/mozhi@latest`.
`mozhi` and `mz` are equivalent names for the same tool. Web apps use
interpreter mode: the numeric native compiler does not support their imports
or dynamic features. An app `.pkg` is not a native machine-code executable.
See [build-mode limits](BUILD.md#current-native-language-subset).

---

## 1. The app project

Create one with the scaffold (it is also shipped as
[`examples/counter-app`](../examples/counter-app)):

```sh
mz app new counter --id in.crossberry.counter --label Counter
```

```
counter/
├── mozhi.toml         project config + [app] identity
├── main.mz            entry: routes + UI data (Mozhi web platform)
├── src/logic.mz       pure logic, imported as a relative package module
├── views/index.html   the full-window UI template
├── public/            style.css, app.js, icon.png (served statically)
├── tests/app.test.mz  unit tests (mozhi test)
└── dist/              build output (counter-0.1.0.pkg)
```

`mozhi.toml` — the standard Mozhi project config, extended with the
launcher identity:

```toml
[project]
name = "counter"
version = "0.1.0"
entry = "main.mz"

[app]
id = "in.crossberry.counter"      # reverse-DNS, unique on the device
icon = "public/icon.png"          # launcher logo (PNG)
window = "full"                   # the app opens in its own full window
kind = "web"                      # web = served UI

[server]
host = "127.0.0.1"
port = 8431
```

Rules enforced by every `mz app` command:

- `id` must be lowercase reverse-DNS (`in.crossberry.counter`) — it is the
  install directory name, like an Android `applicationId`.
- `icon` must exist and be a real PNG (magic bytes checked).
- `entry` must exist; `version` must be `x.y.z`.
- `window` is `full` (default) or `windowed`; `kind` is `web` or `terminal`.

## 2. Build — `mz app build`

```sh
mz app build counter
# built counter/dist/counter-0.1.0.pkg
#   app:     counter (in.crossberry.counter) v0.1.0
#   files:   8  size: 13269 bytes
#   sha256:  de9e1c37…
```

What happens:

1. the project is **verified** with the interpreter's own `mozhi build`
   (parses the entry, resolves every import — a broken app fails here);
2. the release `.pkg` is assembled as a zip:

```
counter-0.1.0.pkg
├── mozhi.toml          manifest (identity travels with the app)
├── main.mz             entry, exactly as in the project
├── src/…               app modules (relative package imports stay intact)
├── views/… public/…    UI + static assets, incl. public/icon.png
└── MANIFEST.txt        SHA-256 of every member (verified on install)
```

The `.pkg` is **Mozhi's app package** — it plays the APK's role in the
lifecycle, but it is a plain zip (no Android bits inside) and it does not
install on Android. `mz app install` refuses corrupted packages by
re-checking every SHA-256 in `MANIFEST.txt`.

## 3. Install — `mz app install`

```sh
mz app install counter/dist/counter-0.1.0.pkg   # from a release
mz app install counter                          # dev shortcut: from a directory
# installed counter v0.1.0 (in.crossberry.counter)
#   location: ~/.mozhi/apps/in.crossberry.counter
#   launcher: ready — open with `mz app open in.crossberry.counter`
```

Layout mirrors a package manager: `~/.mozhi/apps/<id>/` (or
`./.mozhi/apps/<id>/` with `--local`), plus a `.mozhi-app.json` origin
record (source, version, install time). Re-installing the same id
**upgrades** it in place.

## 4. Launcher — `mz app list` / `mz app home`

```sh
mz app list
# ID                       NAME              VERSION   WINDOW      PATH
# in.crossberry.counter    counter           0.1.0     full/web    ~/.mozhi/apps/…

mz app home
#   Mozhi Home                       apps: 1
#   ─────────────────────────────────────────────
#      [C]
#      counter-app
#      v0.1.0 · web
#   ─────────────────────────────────────────────
#   1) counter-app           in.crossberry.counter         ~/.mozhi/apps/…
#
#   type a number to open the app in its full window · r refresh · q quit
```

`mz app home` is the launcher home screen: one colored tile per app
(monogram from the icon, name, version), plus the numbered registry.
Typing a number **opens that app** — the click action. On a plain pipe
(CI, scripts) it just prints the screen (`--no-prompt` forces that).

## 5. Open — `mz app open` (the full window)

```sh
mz app open in.crossberry.counter
# starting counter (in.crossberry.counter) ...
# opened full app window: http://127.0.0.1:8431/
```

For `kind = "web"` apps this starts the entry with the interpreter, waits
until the app really listens on its `[server] port` (up to 15 s), then
opens it as a **full app window** in the default browser — a
single-page, full-viewport UI (`100dvh`, no page scroll, safe-area-aware
title bar showing the app icon and name — see the counter app). State
lives in the app's backend (`src/logic.mz`); the window renders what the
`.mz` code returns, so taps hit `POST /api/tap` and the count updates.

`mz app open <id> --no-open` serves without launching a browser and keeps
the app in the foreground — the headless/CI mode (used by the test
suite, which exercises the window over HTTP). `kind = "terminal"` apps
run directly in the terminal instead.

`mz app uninstall <id>` removes the launcher entry.

## 6. Where the window comes from — honest scope

- Today the full window is a **browser window** showing the app's own UI.
  This is the same model as Android apps that render in a WebView — the
  app logic, state and identity are all in the `.mz`/`.pkg`, and the
  launcher + window lifecycle are Mozhi's.
- The same `.pkg` format is what the **NoxOS v0.4** device launcher is
  planned to install and open natively (see the
  [NoxOS](https://github.com/crossberry-in/NoxOS) milestone docs). Until
  that kernel ships an EL0 app runtime, there is no on-device window —
  do not assume one.
- There is deliberately **no APK**: Mozhi apps do not run on Android, and
  nothing in this repo turns a `.pkg` into an APK.

## 7. Command reference

| Command | Effect |
| --- | --- |
| `mz app new <name> [dir]` | Scaffold an app (`--id`, `--label`, `--port` optional) |
| `mz app check [dir]` | Validate manifest, entry, icon, window config |
| `mz app build [dir]` | Verify + assemble `dist/<name>-<version>.pkg` |
| `mz app install <pkg\|dir>` | Install into the launcher (`--local` for project-local) |
| `mz app list` | Installed apps table |
| `mz app open <id\|dir>` | Start the app + open its full window (`--no-open`) |
| `mz app home` | Launcher home screen (numbered tiles → open) |
| `mz app uninstall <id>` | Remove an installed app |

For automated checks, run the project's app test suite.
