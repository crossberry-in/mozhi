# Mozhi Web — Full-Stack Example

A complete web application demonstrating every native server-side capability
of the Mozhi programming language: HTTP server, routing, middleware, HTML
templates, JSON APIs, sandboxed filesystem access, and SQLite storage.

All server-side logic runs inside the Mozhi interpreter — no PHP, Python,
Node.js, or external language bridges.

## Run it

```bash
# from the repository root, build the interpreter once:
make -C interpreter

# start the app (auto-reload on file changes):
cd examples/mozhi-web
../../interpreter/build/mozhi dev

# or without auto-reload:
../../interpreter/build/mozhi serve
```

Then open <http://127.0.0.1:8080>.

Host and port come from `mozhi.toml` (`[server]` section) and can be
overridden with environment variables:

```bash
MOZHI_HOST=0.0.0.0 MOZHI_PORT=3000 mozhi serve
# or
mozhi serve --host 0.0.0.0 --port 3000
```

## What it demonstrates

| Route | Feature |
|-------|---------|
| `GET /` | HTML template rendering with layout inheritance (`{% extends %}`), loops, conditions, auto-escaping |
| `GET /api/health` | JSON response |
| `POST /api/calculate` | JSON body parsing + validation + native `math` module |
| `GET /api/notes` | SQLite `SELECT` via parameterized query |
| `POST /api/notes` | SQLite `INSERT` + request validation, returns 201 |
| `DELETE /api/notes/:id` | Route parameters + SQLite `DELETE` |
| `GET /api/files` | Sandboxed filesystem listing of `data/` |
| `GET /style.css`, `/app.js` | Static file serving from `public/` |
| everything else | Custom JSON/HTML 404 handlers + security-header middleware |

## Tests

```bash
# unit tests (math, JSON, map, fs sandbox):
mozhi test

# HTTP integration test (starts the app, exercises every endpoint):
bash ../../tests/integration_test.sh
```

## Project layout

```
mozhi-web/
├── mozhi.toml        # project + server + paths configuration
├── main.mz           # application: routes, middleware, db, error handlers
├── views/
│   ├── base.html     # layout with {% block %} placeholders
│   ├── index.html    # home page (extends base)
│   └── 404.html      # not-found page (extends base)
├── public/
│   ├── style.css
│   └── app.js        # browser-side helper (fetch calls the Mozhi JSON API)
├── data/             # SQLite database lives here (created on first run)
└── tests/
    └── app.test.mz   # unit tests, run with `mozhi test`
```
