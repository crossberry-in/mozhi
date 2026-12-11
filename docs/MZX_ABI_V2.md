# MZX ABI v2 — Dynamic Mozhi Callbacks (Design)

Status: implemented on this branch; ABI v1 behavior unchanged (see
`docs/MZX_MODULES.md` for the v1 workflow).

## 1. Audit (what exists today)

### 1.1 ABI v1 surface (`interpreter/include/mzx_abi.h`)

- Value model: `mz_value` tagged union — null/int/float/string/bool/
  array/map/error (`mz_type`, enum values 0..7). Plain C struct, no
  runtime pointers; modules allocate with their own allocator and free
  via their own exported `mz_value_free`.
- Module contract: required `mz_module_init(void)` returning a static
  `mz_module_desc{name, version, abi, export_count, exports}` and
  `mz_value_free(mz_value*)`; optional `mz_module_shutdown(void)`.
  Each export is `mz_value* (*fn)(const mz_value* args, size_t argc)`.
- Ownership: arguments are runtime-owned and must not be retained;
  return values are module-owned, deep-copied by the runtime, then
  released through the module's `mz_value_free`.
- Error convention: `MZ_VALUE_ERROR` return value = recoverable error
  surfaced to the Mozhi caller.

### 1.2 Container + loader (`mzx_module.h`, `mzx_module.cpp`)

- MZXL/1 container: 160-byte header (format version at offset 4, module
  ABI stamp at offset 6), metadata JSON, payload = platform shared
  library, payload + container SHA-256, 64 MiB cap.
- `mzx_container_encode` stamps the header ABI field with
  `MZX_ABI_VERSION` unconditionally (informational; the loader never
  compares header vs descriptor — binding is decided by
  `desc->abi` only).
- `mzx_module_load`: platform triple check (PKG013) → payload ELF/Mach-O
  machine check (PKG012) → private module cache materialization (0700 /
  0600, O_EXCL) → `dlopen(RTLD_NOW|RTLD_LOCAL)` → `dlsym
  mz_module_init` → hard equality check `desc->abi == MZX_ABI_VERSION`
  → identity check vs container metadata → slot allocation (256 static
  thunks) → `OBJ_MODULE` wrapper whose members are `OBJ_BUILTIN`s
  pointing at per-slot thunks.
- Export invocation (`mzx_slot_dispatch`): converts Object arguments to
  a host-allocated `mz_value` tree (`obj_to_mzx`), calls the module
  function, deep-copies the returned tree into Objects
  (`mzx_to_obj`), releases it via the module's `mz_value_free`.
  Function values are rejected for arguments today ("argument type
  'function' is not supported across the MZX ABI") — there is no
  module→host call direction at all in v1.

### 1.3 Existing host-side primitives the design can reuse

- `mz_runtime_lock()` / `mz_runtime_unlock()` (`mz_native.cpp`): global
  mutex serializing Mozhi evaluation. The built-in `web` module runs
  thread-per-connection workers and holds the lock around handler
  dispatch ("the interpreter is single-threaded").
- `interpreter_current()` — the interpreter running Mozhi code.
- `interpreter_call_function(interp, fn_obj, args, argc)` — public
  entry point to call a Mozhi function Object from native code (used by
  the web module). Returns `OBJ_ERROR` objects for runtime errors; the
  interpreter core contains zero `throw`/`catch` — errors are values.
- `object_clone` works for `OBJ_FUNCTION` (the web module clones
  handlers).

### 1.4 Mz-http v1.0.2 architecture

- C core (`src/mz_http.c`, 332 lines): blocking accept() loop,
  single-threaded, exact-path routes with a plain C handler callback
  `void (*)(const mz_http_request*, mz_http_response*)`.
- Adapter (`module/mz_http_module.c`): server handles as ints, static
  `(method, path) -> response` registry, `listen()` blocks the
  interpreter thread inside `mz_http_server_run`. Exports: version,
  create_server, get, post, listen, stop, drop, route_count, port.

### 1.5 ABI v2 compatibility risks identified

| Risk | Mitigation in this design |
| --- | --- |
| `MZX_ABI_VERSION` bump would make every *rebuilt v1 module* claim ABI 2 and get rejected by old runtimes | `MZX_ABI_VERSION` stays 1 forever; new `MZX_ABI_LATEST` = 2; only modules implementing `mz_module_init2` declare ABI 2 |
| Growing `mz_module_desc` would read past v1 modules' smaller static structs | struct unchanged; capabilities move to an optional `mz_module_capabilities` symbol |
| Growing `mz_value` would change layout for FFI modules | enum-only extension (`MZ_VALUE_CALLBACK = 8`), reuses the `as.i` slot — zero layout change |
| Value type 8 sent to a v1 module's exhaustive switch | runtime never sends `MZ_VALUE_CALLBACK` to v1-bound exports; function arguments keep the v1 rejection path |
| Callback fire during module unload / after release | registry entries are refcounted against in-flight requests; released handles fail cleanly; atexit sweeps after `mz_module_shutdown` |
| Cross-thread re-entrancy (callback → export → callback) deadlocking the plain runtime mutex | runtime lock becomes owner-thread recursive (also hardens the built-in web module) |
| Interpreter state torn by concurrent evaluation | all callback evaluation happens under the runtime lock; document the thread model (module worker threads park against the lock) |
| Old runtime installing a v2 module | old loader: `desc->abi (2) != 1` → PKG013 "rebuild the module or update Mozhi" (correct, actionable failure) |

## 2. ABI v2 design

### 2.1 Version and capability negotiation

- `MZX_ABI_VERSION` remains `1` (the v1 contract value),
  `MZX_ABI_LATEST` is `2` (what this runtime implements and what the
  container header stamp reports on new builds).
- New optional module symbol (preferred over v1 init when present):

```c
const mz_module_desc* mz_module_init2(const mz_host_api* host);
```

  The loader calls it after `mz_module_init`; the module stores the
  host pointer and returns its descriptor. A module returning
  `desc->abi == 2` binds as ABI 2; returning `desc->abi == 1` downgrades
  gracefully to the v1 binding (no function-argument conversion, no
  callbacks). A module compiled for v1 has no `mz_module_init2` and the
  loader falls back to the v1 path unchanged.
- New optional symbol:

```c
unsigned mz_module_capabilities(void);   /* bitmask */
#define MZX_CAP_CALLBACKS 0x1u
```

  Informational: recorded per loaded module and surfaced by
  `pkg inspect`; a v2-bound module that passes functions without
  declaring the capability still works (the capability describes intent,
  not permission), but the Mz-http adapter declares it.

- Old runtime + new module: the v1 loader sees `desc->abi == 2 != 1`
  and fails with the existing PKG013 "update Mozhi" message.
- New runtime + old container: identical behavior to 3.15.x (accept
  header ABI stamps 1 and 2; bind by `desc->abi`).

### 2.2 Callback handles

Passing a Mozhi function to an export of an ABI-2 module converts it to
an opaque handle at the ABI boundary:

- New value type `MZ_VALUE_CALLBACK = 8`; payload is the 64-bit handle
  in `as.i`. Host-issued, monotonically increasing, never reused.
- Only DIRECT export arguments are converted. A function nested inside
  an array/map argument is a hard conversion error ("callbacks must be
  passed as direct arguments") — deterministic, and it keeps ownership
  analysis trivial.
- Registration is implicit: the thunk registers the function in the
  host registry when the export receives it. There is no separate
  register call to forget.
- Release is explicit: `host->callback_release(handle)`; the module
  calls it when a handler is replaced or a server is dropped. Releasing
  a handle with an in-flight invocation defers the free until the
  request scope ends. Invoking a released handle returns a clean
  error. Unreleased handles are swept at process exit after
  `mz_module_shutdown`.

### 2.3 Host API (what `mz_module_init2` receives)

```c
typedef struct mz_host_api {
    unsigned version;   /* 2 */
    size_t   size;      /* sizeof(mz_host_api) compiled into the host */
    /* host-allocated values: build arguments/contexts, free returns.
     * Free ONLY via value_free — never with the module's allocator. */
    mz_value* (*value_new)(mz_type type);
    mz_value* (*value_int_new)(long long v);
    mz_value* (*value_float_new)(double v);
    mz_value* (*value_string_new)(const char* s);            /* copies */
    mz_value* (*value_string_len_new)(const char* s, size_t len);
    mz_value* (*value_bool_new)(int v);
    mz_value* (*value_error_new)(const char* message);       /* copies */
    mz_value* (*value_array_new)(size_t reserved);
    int       (*value_array_push)(mz_value* arr, mz_value* item);
    mz_value* (*value_map_new)(size_t reserved);
    int       (*value_map_set)(mz_value* map, const char* key, mz_value* v);
    void      (*value_free)(mz_value* v);
    /* invoke a registered callback. args: host-allocated MZ_VALUE_ARRAY
     * (ownership moves to the host; freed before invoke returns).
     * ctx: host-allocated value or NULL (ownership moves to the host).
     * Returns a host-allocated value — the handler's return converted,
     * or MZ_VALUE_ERROR when the handler failed. NULL only for host-side
     * misuse (unknown/released handle, allocation failure) with errbuf. */
    mz_value* (*callback_invoke)(unsigned long long handle,
                                 mz_value* args, mz_value* ctx,
                                 char* errbuf, size_t errlen);
    /* request scopes: bracket per-request callback activity. */
    unsigned long long (*request_begin)(const char* source); /* 0 = failure */
    void               (*request_end)(unsigned long long request_id);
} mz_host_api;
```

Ownership rules (explicit):

- Values built with `host->value_*` are host memory; free with
  `host->value_free` (e.g. a response value returned by invoke).
- `callback_invoke` takes ownership of `args` and `ctx` regardless of
  outcome — the module must not touch them after the call.
- The invoke return is host memory: check `type == MZ_VALUE_ERROR`
  for handler failure, free the tree with `host->value_free`.
- Module-allocated `mz_value` trees (v1 exports) are unaffected and
  keep using the module's `mz_value_free`.

### 2.4 Request-scoped context and concurrent isolation

- `request_begin(source)` opens a request scope (monotonic id,
  source string recorded for diagnostics); `request_end(id)` closes
  it. `callback_invoke` tags the invocation with the active scope and
  refuses cross-scope leakage by construction (all per-request host
  state lives in the `ctx` value the module passes per call).
- Every Mozhi evaluation happens under the runtime lock, which becomes
  owner-thread recursive: module worker threads serialize against the
  interpreter thread; a callback that itself triggers a module export
  that invokes another callback re-enters safely on the same thread.
- Thread model (documented contract, same as the built-in `web`
  module): the module may serve connections from its own threads; all
  Mozhi code runs serialized. Mz-http v1.1.0 keeps the single-threaded
  core, so simultaneous clients are serialized at the accept level —
  functional concurrency without shared-state hazards.

### 2.5 Runtime error propagation

- Handler runtime error → `interpreter_call_function` returns
  `OBJ_ERROR` → invoke returns host `MZ_VALUE_ERROR(message)`; the
  module decides the transport mapping (Mz-http: HTTP 500 with a
  generic body, message logged to stderr).
- Unknown/released handle or allocation failure → NULL + errbuf.
- Defensive: the invoke body is wrapped so nothing thrown across the
  C boundary aborts the process (converted to NULL + errbuf).

## 3. Mz-http v1.1.0 adapter changes

- `on_request(app, handler)`: registers a Mozhi callback as the dynamic
  handler of a server (replaces any previous one, releasing the old
  handle; `on_request(app, 0)` clears). Declares `MZX_CAP_CALLBACKS`.
- Dispatch order per request: exact-path static routes first (v1
  behavior preserved), else the dynamic handler:
  `args = [ {method, path, query, headers, body, client_ip} ]`, ctx =
  request map `{request_id, server}`; the handler returns
  `{status, content_type, body}` (defaults 200 / text/plain / "").
- `version()` reports `mz-http 1.1.0 (MZX library module, ABI 2)`;
  `mz_module_init2` present; descriptor ABI 2; shutdown releases
  callbacks and stops servers exactly as before.
- v1 programs (static routes only) run unchanged on the v2 module.

## 4. Runtime changes (explicit boundary)

- `mzx_abi.h`: `MZ_VALUE_CALLBACK`, `mz_host_api`, `mz_module_init2`
  declaration, capability macro. Everything v1 untouched.
- `mzx_module.cpp`: init2 detection + host API table, callback
  registry (recursive-lock-safe), function-argument conversion for
  ABI-2 slots only, `desc->abi ∈ {1,2}` acceptance, capabilities
  recording, atexit sweep.
- `mz_native.cpp`: recursive owner-thread runtime lock.
- `mz_pkgman.cpp` / `pkg inspect`: surface `capabilities` and ABI
  binding (display only).
- No CLI changes; no new commands; no manifest schema changes.
