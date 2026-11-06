# Counter

A [Mozhi](https://github.com/crossberry-in/mozhi) app — written in `.mz`,
released as a `.pkg`, installed into the launcher, opened in a full window.

## Files

| File | Purpose |
| --- | --- |
| `mozhi.toml` | Project config + `[app]` identity (id, icon, window kind) |
| `main.mz` | App entry: routes + UI data (Mozhi web platform) |
| `src/logic.mz` | Pure logic, imported as a relative package module |
| `views/index.html` | The full-window UI template |
| `public/` | Styles + client script served statically |
| `public/icon.png` | Launcher logo (served at /icon.png) |
| `tests/app.test.mz` | Unit tests (`mozhi test`) |

## Lifecycle

```sh
mozhi dev                 # 1. develop (live reload)
mozhi test                # 2. test
mz app build              # 3. release: dist/counter-app-0.1.0.pkg
mz app install dist/counter-app-0.1.0.pkg
mz app list               # 4. launcher entry visible
mz app open in.crossberry.counter        # 5. opens the full app window
mz app home               #    or pick it from the home screen
```

The `.pkg` is Mozhi's app package (a zip with the manifest, bundled entry,
views, assets and a SHA-256 manifest) — the same role an APK plays for
Android, not an APK itself. See docs/APPS.md in the Mozhi repository.
