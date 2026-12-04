/*
 * main.cpp — Mozhi CLI.
 *
 * Commands:
 *   mozhi                      interactive REPL
 *   mozhi <file.mz>            run a script
 *   mozhi run <file.mz>        run a script
 *   mozhi new <name> [--template web|minimal]
 *                              scaffold a new project
 *   mozhi dev                  run the project from mozhi.toml with
 *                              auto-reload on source/template changes
 *   mozhi serve [--host H] [--port P]
 *                              run the project without auto-reload;
 *                              overrides mozhi.toml [server]
 *   mozhi test [dir]           run *.test.mz files, report pass/fail
 *   mozhi fmt [path]           re-indent .mz files (string/comment aware)
 *   mozhi lint [path]          parse checks + basic warnings
 *   mozhi build [--release]    verify imports and emit dist/ bundle
 *   mozhi version | help
 */
#define _POSIX_C_SOURCE 200809L
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "interpreter.h"
#include "parser.h"
#include "lexer.h"
#include "token.h"
#include "mz_config.h"
#include <math.h>
#include "mz_diag.h"
#include "mz_diag_ai.h"
#include "mz_pkg.h"
#include "py_frontend.h"
#include "mz_version.h"
#include "mz_modules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#include <limits.h>
#include <time.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/wait.h>

#define MAX_LINE 4096

/* ================= diagnostics output options ================= */

/* Parsed once in main() from global flags (before the subcommand):
 *   --json / --no-color / --color / --verbose | -v / --no-ai / --ai
 * Used by every code path that reports diagnostics. */
static struct {
    int json_mode;
    int color_mode;      /* -1 auto, 0 off, 1 on  */
    int verbose;
    int flag_no_ai;
    int flag_ai;
} g_diag_opts = { 0, -1, 0, 0, 0 };

/* Returns the new argv offset after consuming global flags, or -1 on
 * unknown flag. */
static int parse_global_flags(int argc, char** argv) {
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--json") == 0) g_diag_opts.json_mode = 1;
        else if (strcmp(argv[i], "--no-color") == 0) g_diag_opts.color_mode = 0;
        else if (strcmp(argv[i], "--color") == 0) g_diag_opts.color_mode = 1;
        else if (strcmp(argv[i], "--verbose") == 0 || strcmp(argv[i], "-v") == 0)
            g_diag_opts.verbose = 1;
        else if (strcmp(argv[i], "--no-ai") == 0) g_diag_opts.flag_no_ai = 1;
        else if (strcmp(argv[i], "--ai") == 0) g_diag_opts.flag_ai = 1;
        else break;
        i++;
    }
    return i;
}

/* Prepare an engine with the resolved output options. */
static void diag_setup(MZDiagnostics* d, const char* source, const char* file) {
    mz_diag_init(d);
    mz_diag_set_source(d, source, file);
    mz_diag_set_output_mode(d, g_diag_opts.json_mode, g_diag_opts.color_mode,
                            g_diag_opts.verbose);
}

/* Report diagnostics + optional AI Diagnosis for a finished run.
 * `result` may be NULL. Returns the process exit code (0/1). */
static int diag_report(MZDiagnostics* d, Object* result, const char* source) {
    (void)source;
    if (result && result->type == OBJ_ERROR && result->as.error.message) {
        /* "Parse errors" is the generic wrapper the run loop returns when
         * the parser already produced detailed diagnostics — don't let the
         * classifier add a duplicate entry for it. */
        if (strcmp(result->as.error.message, "Parse errors") != 0) {
            mz_diag_classify_message(d, result->as.error.message);
        }
    }
    mz_diag_finalize(d);
    mz_diag_render(d, stderr);

    int has_errors = mz_diag_error_count(d) > 0;
    if (has_errors) {
        MZAiConfig ai;
        mz_ai_config_init(&ai, g_diag_opts.flag_no_ai, g_diag_opts.flag_ai);
        int interactive = isatty(fileno(stderr));
        int want_ai = ai.enabled && (interactive || g_diag_opts.flag_ai);
        if (want_ai && g_diag_opts.json_mode) {
            /* machine-readable mode: include an optional advisory object */
            char* ctx = mz_ai_build_context(&ai, d);
            char errbuf[256] = { 0 };
            char* suggestion = NULL;
            MZAiStatus st = mz_ai_diagnose(&ai, ctx, &suggestion, errbuf, sizeof(errbuf));
            free(ctx);
            char* esc = suggestion ? mz_diag_json_escape(suggestion) : NULL;
            fprintf(stderr, "{\"ai\": {\"status\": \"%s\", \"suggestion\": %s%s%s}}\n",
                    mz_ai_status_reason(st),
                    esc ? "\"" : "null", esc ? esc : "", esc ? "\"" : "");
            free(esc);
            free(suggestion);
        } else if (want_ai) {
            char* ctx = mz_ai_build_context(&ai, d);
            char errbuf[256] = { 0 };
            char* suggestion = NULL;
            fprintf(stderr, "\nrequesting AI Diagnosis...\n");
            fflush(stderr);
            MZAiStatus st = mz_ai_diagnose(&ai, ctx, &suggestion, errbuf, sizeof(errbuf));
            free(ctx);
            mz_ai_render_block(stderr, &ai, st, suggestion, errbuf, d->color);
            free(suggestion);
        }
    }
    return has_errors ? 1 : 0;
}

/* ================= helpers ================= */

static char* read_file_content(const char* path, long* out_size) {
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char* buffer = static_cast<char*>(malloc((size_t)size + 1));
    size_t rd = fread(buffer, 1, (size_t)size, file);
    buffer[rd] = 0;
    fclose(file);
    if (out_size) *out_size = (long)rd;
    return buffer;
}

static int path_is_dir(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int path_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static void ensure_dir(const char* path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len && tmp[len - 1] == '/') tmp[len - 1] = 0;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static int run_file(const char* path, int quiet_result) {
    char* source = read_file_content(path, NULL);
    if (!source) {
        MZDiagnostics d;
        diag_setup(&d, NULL, path);
        mz_diag_emit_code(&d, "CLI001", 0, 0, 0, 0, "cannot open file '%s'", path);
        mz_diag_finalize(&d);
        mz_diag_render(&d, stderr);
        return 1;
    }
    MZDiagnostics d;
    diag_setup(&d, source, path);
    Interpreter* interp = interpreter_new();
    interpreter_set_diagnostics(interp, &d);

    /* Relative imports ("../src/mod.mz", "src/x.mz") resolve against the
     * script's directory, so scripts behave the same from any CWD. The
     * previous context (if any) is restored after the run. */
    const char* saved_import_ctx = mz_pkg_current_dir();
    char script_dir[PATH_MAX];
    snprintf(script_dir, sizeof(script_dir), "%s", path);
    {
        char* slash = strrchr(script_dir, '/');
        if (slash) *slash = 0; else snprintf(script_dir, sizeof(script_dir), ".");
    }
    mz_pkg_set_current_dir(script_dir);

    Object* result = interpreter_run(interp, source);

    mz_pkg_set_current_dir(saved_import_ctx);
    int had_error = diag_report(&d, result, source);

    if (!had_error && !quiet_result) {
        switch (result->type) {
            case OBJ_INT: printf("%lld\n", result->as.int_val); break;
            case OBJ_FLOAT: {
                double fv = result->as.float_val;
                if (fv == floor(fv) && fabs(fv) < 1e15) printf("%.1f\n", fv);
                else printf("%g\n", fv);
                break;
            }
            case OBJ_STRING: printf("%s\n", result->as.string_val); break;
            case OBJ_BOOLEAN: printf("%s\n", result->as.bool_val ? "true" : "false"); break;
            default: break;
        }
    }

    if (result->type != OBJ_ARRAY && result->type != OBJ_MAP &&
        result->type != OBJ_NATIVE && result->type != OBJ_MODULE) {
        object_free(result);
    }
    interpreter_free(interp);
    mz_diag_free(&d);
    free(source);
    return had_error;
}

/* ================= REPL ================= */

static void repl(void) {
    Interpreter* interp = interpreter_new();
    char line[MAX_LINE];

    printf("Mozhi v3.0 REPL (native modules: math, json, web, http, fs, db, template)\n");
    printf("Type 'exit' to quit\n\n");

    while (1) {
        printf(">> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;

        line[strcspn(line, "\n")] = 0;

        if (strcmp(line, "exit") == 0 || strcmp(line, "quit") == 0) break;
        if (strlen(line) == 0) continue;

        Object* result = interpreter_run(interp, line);

        if (result->type != OBJ_NULL) {
            char* s = object_to_display_string(result);
            if (result->type == OBJ_STRING) {
                printf("\"%s\"\n", result->as.string_val);
            } else if (result->type == OBJ_ERROR) {
                /* structured diagnostics for the REPL line */
                MZDiagnostics d;
                diag_setup(&d, line, "<repl>");
                interpreter_set_diagnostics(interp, &d);
                /* re-run would double-execute; classify the message instead */
                mz_diag_classify_message(&d, result->as.error.message);
                mz_diag_finalize(&d);
                mz_diag_render(&d, stderr);
                mz_diag_free(&d);
            } else {
                printf("%s\n", s);
            }
            free(s);
        }

        if (result->type != OBJ_ARRAY && result->type != OBJ_MAP &&
            result->type != OBJ_NATIVE && result->type != OBJ_MODULE) {
            object_free(result);
        }
    }

    interpreter_free(interp);
    printf("\n");
}

/* ================= mozhi new ================= */

static const char* SCAFFOLD_MAIN =
    "import web\n"
    "import json\n"
    "import math\n"
    "\n"
    "let app = web.create()\n"
    "\n"
    "# request logging middleware\n"
    "app.use(fn(req, res, next) {\n"
    "    next()\n"
    "})\n"
    "\n"
    "app.get(\"/\", fn(req, res) {\n"
    "    return res.render(\"index.html\", {\n"
    "        title: \"Mozhi Web\",\n"
    "        message: \"One language. Full-stack development.\"\n"
    "    })\n"
    "})\n"
    "\n"
    "app.get(\"/api/health\", fn(req, res) {\n"
    "    return res.json({ status: \"ok\", language: \"Mozhi\" })\n"
    "})\n"
    "\n"
    "app.post(\"/api/calculate\", fn(req, res) {\n"
    "    let data = req.json()\n"
    "    if data.a == null or data.b == null {\n"
    "        res.status(400)\n"
    "        return res.json({ error: \"expected JSON body with a and b\" })\n"
    "    }\n"
    "    return res.json({ result: data.a + data.b })\n"
    "})\n"
    "\n"
    "let host = env(\"MOZHI_HOST\")\n"
    "let port = env(\"MOZHI_PORT\")\n"
    "if host == null { host = \"127.0.0.1\" }\n"
    "if port == null { port = 8080 }\n"
    "app.listen(host, int(port))\n";

static const char* SCAFFOLD_TOML =
    "[project]\n"
    "name = \"%s\"\n"
    "version = \"0.1.0\"\n"
    "entry = \"main.mz\"\n"
    "\n"
    "[server]\n"
    "host = \"127.0.0.1\"\n"
    "port = 8080\n"
    "\n"
    "[paths]\n"
    "public = \"public\"\n"
    "views = \"views\"\n"
    "data = \"data\"\n";

static const char* SCAFFOLD_INDEX =
    "<!DOCTYPE html>\n"
    "<html lang=\"en\">\n"
    "<head>\n"
    "    <meta charset=\"UTF-8\">\n"
    "    <meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
    "    <title>{{ title }}</title>\n"
    "    <link rel=\"stylesheet\" href=\"/style.css\">\n"
    "</head>\n"
    "<body>\n"
    "    <h1>{{ title }}</h1>\n"
    "    <p>{{ message }}</p>\n"
    "</body>\n"
    "</html>\n";

static const char* SCAFFOLD_CSS =
    "body {\n"
    "    font-family: system-ui, sans-serif;\n"
    "    max-width: 42rem;\n"
    "    margin: 4rem auto;\n"
    "    padding: 0 1rem;\n"
    "    color: #1a1a2e;\n"
    "}\n"
    "h1 { color: #16537e; }\n";

static const char* SCAFFOLD_TEST =
    "import json\n"
    "import math\n"
    "\n"
    "# Run with: mozhi test\n"
    "assert_eq(math.sqrt(16), 4, \"sqrt 16\")\n"
    "assert_eq(json.parse(\"[1,2,3]\").len(), 3, \"json array\")\n";

static void write_text_file(const char* path, const char* content) {
    FILE* f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "mozhi new: cannot write %s: %s\n", path, strerror(errno));
        return;
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
}

static int cmd_new(int argc, char** argv) {
    if (argc < 1) {
        fprintf(stderr, "usage: mozhi new <name> [--template web|minimal]\n");
        return 1;
    }
    const char* name = argv[0];
    int template_web = 1;   /* default template */
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--template") == 0 && i + 1 < argc) {
            i++;
            if (strcmp(argv[i], "minimal") == 0) template_web = 0;
            else if (strcmp(argv[i], "web") == 0) template_web = 1;
            else {
                fprintf(stderr, "mozhi new: unknown template '%s' (use web or minimal)\n", argv[i]);
                return 1;
            }
        }
    }
    if (path_exists(name)) {
        fprintf(stderr, "mozhi new: '%s' already exists\n", name);
        return 1;
    }

    ensure_dir(name);
    if (template_web) {
        char p[PATH_MAX];
        snprintf(p, sizeof(p), "%s/views", name); ensure_dir(p);
        snprintf(p, sizeof(p), "%s/public", name); ensure_dir(p);
        snprintf(p, sizeof(p), "%s/data", name); ensure_dir(p);
        snprintf(p, sizeof(p), "%s/tests", name); ensure_dir(p);

        char toml[1024];
        snprintf(toml, sizeof(toml), SCAFFOLD_TOML, name);

        snprintf(p, sizeof(p), "%s/main.mz", name); write_text_file(p, SCAFFOLD_MAIN);
        snprintf(p, sizeof(p), "%s/mozhi.toml", name); write_text_file(p, toml);
        snprintf(p, sizeof(p), "%s/views/index.html", name); write_text_file(p, SCAFFOLD_INDEX);
        snprintf(p, sizeof(p), "%s/public/style.css", name); write_text_file(p, SCAFFOLD_CSS);
        snprintf(p, sizeof(p), "%s/tests/app.test.mz", name); write_text_file(p, SCAFFOLD_TEST);
    } else {
        char p[PATH_MAX];
        char toml[1024];
        snprintf(toml, sizeof(toml), SCAFFOLD_TOML, name);
        snprintf(p, sizeof(p), "%s/main.mz", name);
        write_text_file(p, "echo(\"hello from Mozhi\")\n");
        snprintf(p, sizeof(p), "%s/mozhi.toml", name);
        write_text_file(p, toml);
    }

    printf("Created %s (%s template)\n", name, template_web ? "web" : "minimal");
    printf("Next steps:\n  cd %s\n  mozhi dev\n", name);
    return 0;
}

/* ================= mozhi test ================= */

static int collect_test_files(const char* dir, char files[][PATH_MAX], int max) {
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* e;
    int n = 0;
    while ((e = readdir(d)) != NULL && n < max) {
        size_t len = strlen(e->d_name);
        if (len > 8 && strcmp(e->d_name + len - 8, ".test.mz") == 0) {
            snprintf(files[n], PATH_MAX, "%s/%s", dir, e->d_name);
            n++;
        }
    }
    closedir(d);
    /* sort for stable output */
    for (int i = 0; i < n - 1; i++) {
        for (int j = i + 1; j < n; j++) {
            if (strcmp(files[i], files[j]) > 0) {
                char tmp[PATH_MAX];
                snprintf(tmp, sizeof(tmp), "%s", files[i]);
                snprintf(files[i], PATH_MAX, "%s", files[j]);
                snprintf(files[j], PATH_MAX, "%s", tmp);
            }
        }
    }
    return n;
}

static int cmd_test(int argc, char** argv) {
    const char* dir = argc >= 1 ? argv[0] : "tests";
    if (!path_is_dir(dir)) {
        /* single test file */
        if (path_exists(dir)) {
            return run_file(dir, 1);
        }
        fprintf(stderr, "mozhi test: no test directory '%s'\n", dir);
        return 1;
    }

    char files[256][PATH_MAX];
    int count = collect_test_files(dir, files, 256);
    if (count == 0) {
        printf("No *.test.mz files in %s\n", dir);
        return 0;
    }

    int passed = 0, failed = 0;
    printf("Running %d test file(s) from %s\n", count, dir);
    for (int i = 0; i < count; i++) {
        printf("  %-40s ", files[i]);
        fflush(stdout);
        /* run in-process but with a fresh interpreter each time */
        pid_t pid = fork();
        if (pid == 0) {
            freopen("/dev/null", "w", stdout);   /* silence test output */
            _exit(run_file(files[i], 1));
        }
        int status = 0;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            printf("PASS\n");
            passed++;
        } else {
            printf("FAIL\n");
            failed++;
        }
    }
    printf("\n%d passed, %d failed\n", passed, failed);
    return failed > 0 ? 1 : 0;
}

/* ================= mozhi fmt ================= */

static int fmt_source(const char* src, char** out) {
    size_t cap = strlen(src) * 2 + 64;
    char* buf = static_cast<char*>(malloc(cap));
    size_t n = 0;
    int indent = 0;
    int i = 0;
    int in_string = 0, in_line_comment = 0, in_block_comment = 0;
    int at_line_start = 1;
    int pending_indent = 0;

    #define EMIT(c) do { \
        if (n + 2 >= cap) { cap *= 2; buf = static_cast<char*>(realloc(buf, cap)); } \
        buf[n++] = (char)(c); \
    } while (0)

    while (src[i]) {
        char c = src[i];
        if (in_line_comment) {
            EMIT(c);
            if (c == '\n') { in_line_comment = 0; at_line_start = 1; }
            i++;
            continue;
        }
        if (in_block_comment) {
            EMIT(c);
            if (c == '*' && src[i + 1] == '/') {
                EMIT('/');
                i += 2;
                in_block_comment = 0;
                continue;
            }
            if (c == '\n') at_line_start = 1;
            i++;
            continue;
        }
        if (in_string) {
            EMIT(c);
            if (c == '\\' && src[i + 1]) { EMIT(src[i + 1]); i += 2; continue; }
            if (c == '"') in_string = 0;
            i++;
            continue;
        }
        if (c == '"') {
            /* start of line: apply indentation first */
            if (at_line_start) {
                for (int t = 0; t < pending_indent; t++) { EMIT(' '); EMIT(' '); }
                pending_indent = indent;
                at_line_start = 0;
            }
            in_string = 1;
            EMIT(c);
            i++;
            continue;
        }
        if (c == '#' || (c == '/' && src[i + 1] == '/')) {
            if (at_line_start) {
                for (int t = 0; t < pending_indent; t++) { EMIT(' '); EMIT(' '); }
                pending_indent = indent;
                at_line_start = 0;
            }
            in_line_comment = 1;
            EMIT(c);
            i++;
            continue;
        }
        if (c == '/' && src[i + 1] == '*') {
            if (at_line_start) {
                for (int t = 0; t < pending_indent; t++) { EMIT(' '); EMIT(' '); }
                pending_indent = indent;
                at_line_start = 0;
            }
            in_block_comment = 1;
            EMIT(c); EMIT('*');
            i += 2;
            continue;
        }
        if (c == '{') {
            if (at_line_start) {
                for (int t = 0; t < pending_indent; t++) { EMIT(' '); EMIT(' '); }
                at_line_start = 0;
            }
            EMIT(c);
            indent++;
            pending_indent = indent;
            i++;
            continue;
        }
        if (c == '}') {
            indent--;
            if (indent < 0) indent = 0;
            pending_indent = indent;
            if (!at_line_start) {
                /* trim trailing spaces on this line */
                while (n > 0 && buf[n - 1] == ' ') n--;
                EMIT('\n');
                at_line_start = 1;
            }
            for (int t = 0; t < indent; t++) { EMIT(' '); EMIT(' '); }
            EMIT(c);
            i++;
            continue;
        }
        if (c == '\n') {
            /* trim trailing spaces */
            while (n > 0 && buf[n - 1] == ' ') n--;
            EMIT(c);
            at_line_start = 1;
            i++;
            continue;
        }
        if (at_line_start && c == ' ') {
            /* skip original leading whitespace */
            i++;
            continue;
        }
        if (at_line_start) {
            for (int t = 0; t < pending_indent; t++) { EMIT(' '); EMIT(' '); }
            pending_indent = indent;
            at_line_start = 0;
        }
        EMIT(c);
        i++;
    }
    /* ensure trailing newline */
    while (n > 0 && buf[n - 1] == ' ') n--;
    if (n > 0 && buf[n - 1] != '\n') EMIT('\n');
    buf[n] = 0;
    #undef EMIT
    *out = buf;
    return 0;
}

static int cmd_fmt(int argc, char** argv) {
    const char* path = argc >= 1 ? argv[0] : ".";
    char files[512][PATH_MAX];
    int count = 0;

    if (path_is_dir(path)) {
        DIR* d = opendir(path);
        if (!d) { fprintf(stderr, "mozhi fmt: cannot open %s\n", path); return 1; }
        struct dirent* e;
        while ((e = readdir(d)) != NULL && count < 512) {
            size_t len = strlen(e->d_name);
            if (len > 3 && strcmp(e->d_name + len - 3, ".mz") == 0) {
                snprintf(files[count], PATH_MAX, "%s/%s", path, e->d_name);
                count++;
            }
        }
        closedir(d);
    } else {
        snprintf(files[count++], PATH_MAX, "%s", path);
    }

    int changed = 0;
    for (int i = 0; i < count; i++) {
        long size = 0;
        char* src = read_file_content(files[i], &size);
        if (!src) { fprintf(stderr, "mozhi fmt: cannot read %s\n", files[i]); continue; }
        char* formatted = NULL;
        fmt_source(src, &formatted);
        long flen = (long)strlen(formatted);
        if (flen != size || memcmp(src, formatted, (size_t)size) != 0) {
            FILE* f = fopen(files[i], "wb");
            if (f) {
                fwrite(formatted, 1, (size_t)flen, f);
                fclose(f);
                printf("formatted %s\n", files[i]);
                changed++;
            }
        }
        free(src);
        free(formatted);
    }
    printf("%d file(s) formatted\n", changed);
    return 0;
}

/* ================= mozhi lint ================= */

static void lint_tokens(const char* path, const char* src, int* warnings) {
    /* token-level checks: assignment inside if-condition */
    Lexer* lex = lexer_new(src);
    Token* prev_if = NULL;
    int depth = 0;
    Token* tok;
    while ((tok = lexer_next_token(lex))->type != TOKEN_EOF) {
        if (tok->type == TOKEN_IF) prev_if = tok;
        else if (tok->type == TOKEN_LBRACE) { depth++; prev_if = NULL; }
        else if (tok->type == TOKEN_RBRACE) depth--;
        else if (tok->type == TOKEN_ASSIGN && prev_if) {
            printf("%s:%d: warning: assignment '=' inside if condition (use '==' to compare)\n",
                   path, tok->line);
            (*warnings)++;
            prev_if = NULL;
        }
    }
    lexer_free(lex);
}

static int cmd_lint(int argc, char** argv) {
    const char* path = argc >= 1 ? argv[0] : ".";
    char files[512][PATH_MAX];
    int count = 0;

    if (path_is_dir(path)) {
        DIR* d = opendir(path);
        if (!d) { fprintf(stderr, "mozhi lint: cannot open %s\n", path); return 1; }
        struct dirent* e;
        while ((e = readdir(d)) != NULL && count < 512) {
            size_t len = strlen(e->d_name);
            if (len > 3 && strcmp(e->d_name + len - 3, ".mz") == 0) {
                snprintf(files[count], PATH_MAX, "%s/%s", path, e->d_name);
                count++;
            }
        }
        closedir(d);
    } else {
        snprintf(files[count++], PATH_MAX, "%s", path);
    }

    int problems = 0, warnings = 0;
    for (int i = 0; i < count; i++) {
        long size = 0;
        char* src = read_file_content(files[i], &size);
        if (!src) { fprintf(stderr, "mozhi lint: cannot read %s\n", files[i]); problems++; continue; }

        /* parse check with the central diagnostics engine */
        MZDiagnostics d;
        diag_setup(&d, src, files[i]);
        Lexer* lex = lexer_new(src);
        Parser* parser = parser_new(lex);
        parser_set_diagnostics(parser, &d);
        Program* prog = parser_parse_program(parser);
        (void)prog;
        if (mz_diag_error_count(&d) > 0) {
            mz_diag_finalize(&d);
            mz_diag_render(&d, stderr);
            problems += mz_diag_error_count(&d);
        } else {
            lint_tokens(files[i], src, &warnings);
        }
        mz_diag_free(&d);
        parser_free(parser);
        lexer_free(lex);
        free(src);
    }

    printf("lint: %d file(s), %d error(s), %d warning(s)\n", count, problems, warnings);
    return problems > 0 ? 1 : 0;
}

/* ================= mozhi build ================= */

/* Extract import module names from a source file (textual scan of parsed AST) */
typedef struct { char names[64][256]; int count; } ImportList;

static void collect_imports(const char* path, ImportList* list) {
    list->count = 0;
    char* src = read_file_content(path, NULL);
    if (!src) return;
    Lexer* lex = lexer_new(src);
    Parser* parser = parser_new(lex);
    Program* prog = parser_parse_program(parser);
    (void)prog;
    /* walk tokens instead of AST (simpler): import <ident> or import <ident> from "<pkg>" */
    Token* toks[16384];
    int n = 0;
    Token* t;
    while ((t = lexer_next_token(lex))->type != TOKEN_EOF && n < 16380) {
        toks[n++] = t;
    }
    for (int i = 0; i < n; i++) {
        if (toks[i]->type == TOKEN_IMPORT && i + 1 < n && toks[i + 1]->type == TOKEN_IDENT) {
            if (list->count < 64) {
                snprintf(list->names[list->count], 256, "%s", toks[i + 1]->literal);
                list->count++;
            }
        }
    }
    parser_free(parser);
    lexer_free(lex);
    free(src);
}

static int module_is_native(const char* name) {
    extern int native_module_exists(const char*);
    return native_module_exists(name);
}

static int resolve_module_file(const char* name, char* out, size_t outsize) {
    const char* patterns[] = { "./%s.mz", "./%s/%s.mz", "./src/%s.mz", "./.mozhi/libs/%s.mz" };
    char buf[PATH_MAX];
    for (int i = 0; i < 4; i++) {
        snprintf(buf, sizeof(buf), patterns[i], name, name);
        if (path_exists(buf)) {
            snprintf(out, outsize, "%s", buf);
            return 1;
        }
    }
    return 0;
}

/* Output paths are project-relative and may not traverse symlink directories.
 * Never pass user paths or compiler settings through a shell. */
static int build_output_path(const MzConfig* cfg, char* out, size_t len) {
    if (cfg->build_output[0]) snprintf(out, len, "%s", cfg->build_output);
    else snprintf(out, len, strcmp(cfg->build_mode, "native") == 0
                  ? "dist/release/%s" : "dist/%s.mz",
                  cfg->project_name[0] ? cfg->project_name : "app");
    if (!out[0] || out[0] == '/' || strchr(out, '\\') || strchr(out, ':') ||
        out[strlen(out) - 1] == '/') return 0;
    char copy[PATH_MAX];
    snprintf(copy, sizeof(copy), "%s", out);
    char* save = NULL;
    for (char* part = strtok_r(copy, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
        if (strcmp(part, "..") == 0 || strcmp(part, ".") == 0) return 0;
    }
    return 1;
}

static int prepare_build_output(const char* output, const char* entry) {
    char partial[PATH_MAX];
    snprintf(partial, sizeof(partial), "%s", output);
    struct stat st, src;
    for (char* p = partial; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(partial, 0755) != 0 && errno != EEXIST) return 0;
        if (lstat(partial, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
        *p = '/';
    }
    if (lstat(output, &st) == 0) {
        if (!S_ISREG(st.st_mode)) return 0;
        if (stat(entry, &src) == 0 && src.st_dev == st.st_dev && src.st_ino == st.st_ino) return 0;
    }
    return 1;
}

#ifdef MZ_EMBEDDED_NATIVE
/* Rust owns its allocations; only caller-owned strings cross this ABI. */
extern "C" int mz_compile_native(const char*, const char*, int, char*, size_t);
extern "C" int mz_compile_native_profile(const char*, const char*, const char*, char*, size_t);
#endif

static int native_build(const MzConfig* cfg, const char* entry, const char* output) {
#ifdef MZ_EMBEDDED_NATIVE
    char error[2048] = {0};
    int status = cfg->build_profile[0]
        ? mz_compile_native_profile(entry, output, cfg->build_profile, error, sizeof(error))
        : mz_compile_native(entry, output, cfg->build_release, error, sizeof(error));
    if (status != 0) fprintf(stderr, "mozhi build: %s\n", error);
    return status;
#else
    fprintf(stderr, "mozhi build: this source-only Mozhi build has native compilation disabled.\n"
                    "  Rebuild Mozhi with MOZHI_NATIVE=1 and a Rust toolchain; no separate CLI is needed.\n");
    return 1;
#endif
}

static int cmd_build(int argc, char** argv) {
    char errbuf[512];
    MzConfig cfg;
    mz_config_init(&cfg);
    if (path_exists("mozhi.toml")) {
        if (!mz_config_load(&cfg, "mozhi.toml", errbuf, sizeof(errbuf))) {
            fprintf(stderr, "mozhi build: %s\n", errbuf);
            return 1;
        }
    }
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--release") == 0) { cfg.build_release = 1; cfg.build_profile[0] = 0; }
        else if (strcmp(argv[i], "--debug") == 0) { cfg.build_release = 0; cfg.build_profile[0] = 0; }
        else if ((strcmp(argv[i], "--mode") == 0 || strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--profile") == 0) && i + 1 < argc) {
            int mode = strcmp(argv[i], "--mode") == 0;
            int profile = strcmp(argv[i], "--profile") == 0;
            const char* value = argv[++i];
            if (mode && strcmp(value, "native") != 0 && strcmp(value, "interpreter") != 0) {
                fprintf(stderr, "mozhi build: mode must be interpreter or native\n"); return 1;
            }
            if (profile) {
                if (strcmp(value, "debug") != 0 && strcmp(value, "release") != 0 &&
                    strcmp(value, "performance") != 0 && strcmp(value, "portable") != 0) {
                    fprintf(stderr, "mozhi build: profile must be debug, release, performance or portable\n"); return 1;
                }
                snprintf(cfg.build_profile, sizeof(cfg.build_profile), "%s", value);
            }
            else if (mode) snprintf(cfg.build_mode, sizeof(cfg.build_mode), "%s", value);
            else if (strlen(value) < sizeof(cfg.build_output)) snprintf(cfg.build_output, sizeof(cfg.build_output), "%s", value);
            else { fprintf(stderr, "mozhi build: output path too long\n"); return 1; }
        } else { fprintf(stderr, "mozhi build: unknown or incomplete option '%s'\n", argv[i]); return 1; }
    }
    const char* entry = cfg.project_entry[0] ? cfg.project_entry : "main.mz";
    if (!path_exists(entry)) {
        fprintf(stderr, "mozhi build: entry '%s' not found (set [project] entry in mozhi.toml)\n", entry);
        return 1;
    }

    char outpath[PATH_MAX];
    if (!build_output_path(&cfg, outpath, sizeof(outpath)) || !prepare_build_output(outpath, entry)) {
        fprintf(stderr, "mozhi build: unsafe/unwritable output path (must stay inside project and not overwrite entry)\n");
        return 1;
    }
    if (strcmp(cfg.build_mode, "native") == 0) return native_build(&cfg, entry, outpath);

    /* resolve all imports recursively */
    char queue[128][PATH_MAX];
    char visited[128][PATH_MAX];
    int qn = 0, vn = 0;
    int unresolved = 0;

    snprintf(queue[qn++], PATH_MAX, "%s", entry);
    while (qn > 0) {
        char cur[PATH_MAX];
        snprintf(cur, sizeof(cur), "%s", queue[--qn]);

        int already = 0;
        for (int i = 0; i < vn; i++) if (strcmp(visited[i], cur) == 0) already = 1;
        if (already) continue;
        snprintf(visited[vn++], PATH_MAX, "%s", cur);

        ImportList imports;
        collect_imports(cur, &imports);
        for (int i = 0; i < imports.count; i++) {
            if (module_is_native(imports.names[i])) continue;
            char dep[PATH_MAX];
            if (resolve_module_file(imports.names[i], dep, sizeof(dep))) {
                snprintf(queue[qn++], PATH_MAX, "%s", dep);
            } else {
                fprintf(stderr, "mozhi build: unresolved import '%s' (from %s)\n", imports.names[i], cur);
                unresolved++;
            }
        }
    }

    if (unresolved > 0) return 1;

    /* emit bundle: dependencies in topo-ish order (excluding entry), then entry */
    const char* appname = cfg.project_name[0] ? cfg.project_name : "app";

    FILE* out = fopen(outpath, "wb");
    if (!out) {
        fprintf(stderr, "mozhi build: cannot write %s\n", outpath);
        return 1;
    }
    fprintf(out, "# bundled by mozhi build — %s v%s\n", appname,
            cfg.project_version[0] ? cfg.project_version : "0.0.0");

    for (int i = 0; i < vn; i++) {
        if (strcmp(visited[i], entry) == 0) continue;
        long size = 0;
        char* src = read_file_content(visited[i], &size);
        if (!src) continue;
        /* strip local import lines for bundled modules */
        char* line = src;
        while (line && *line) {
            char* nl = strchr(line, '\n');
            size_t len = nl ? (size_t)(nl - line) : strlen(line);
            char stripped = 0;
            for (int k = 0; k < vn; k++) {
                if (strcmp(visited[k], entry) == 0) continue;
                const char* base = strrchr(visited[k], '/');
                base = base ? base + 1 : visited[k];
                char expect[256];
                snprintf(expect, sizeof(expect), "import %.*s", (int)strcspn(base, "."), base);
                if (len >= strlen(expect) && strncmp(line, expect, strlen(expect)) == 0) {
                    stripped = 1;
                    break;
                }
            }
            if (!stripped) fwrite(line, 1, len, out), fputc('\n', out);
            line = nl ? nl + 1 : NULL;
        }
        fputc('\n', out);
        free(src);
    }
    {
        long size = 0;
        char* src = read_file_content(entry, &size);
        if (src) {
            fwrite(src, 1, (size_t)size, out);
            free(src);
        }
    }
    fclose(out);

    printf("build: verified %d file(s), wrote %s\n", vn, outpath);
    return 0;
}

/* `mozhi run` with no file selects the project mode. Explicit .mz file
 * execution remains interpreted for compatibility and tests. */
static int cmd_run_project(void) {
    MzConfig cfg;
    char err[512], output[PATH_MAX];
    mz_config_init(&cfg);
    if (!mz_config_load(&cfg, "mozhi.toml", err, sizeof(err))) {
        fprintf(stderr, "mozhi run: %s\n", err); return 1;
    }
    const char* entry = cfg.project_entry[0] ? cfg.project_entry : "main.mz";
    if (strcmp(cfg.build_mode, "interpreter") == 0) return run_file(entry, 0);
    if (!build_output_path(&cfg, output, sizeof(output)) || cmd_build(0, NULL) != 0) return 1;
    char* absolute = realpath(output, NULL);
    if (!absolute) { perror("mozhi run"); return 1; }
    execl(absolute, absolute, (char*)NULL);
    perror("mozhi run: cannot execute build output");
    free(absolute);
    return 1;
}

/* ================= mozhi dev / serve ================= */

static long file_mtime(const char* path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (long)st.st_mtime;
}

typedef struct {
    char paths[256][PATH_MAX];
    int count;
    long mtimes[256];
    volatile int changed;
} WatchState;

static void* watch_thread(void* raw) {
    WatchState* w = (WatchState*)raw;
    while (!w->changed) {
        for (int i = 0; i < w->count; i++) {
            long m = file_mtime(w->paths[i]);
            if (m != w->mtimes[i]) {
                w->changed = 1;
                mz_http_request_reload();
                return NULL;
            }
        }
        struct timespec ts = { 0, 400 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

static void watch_scan(WatchState* w, const char* entry) {
    w->count = 0;
    w->changed = 0;
    snprintf(w->paths[w->count], PATH_MAX, "%s", entry);
    w->mtimes[w->count] = file_mtime(entry);
    w->count++;
    if (path_exists("mozhi.toml")) {
        snprintf(w->paths[w->count], PATH_MAX, "mozhi.toml");
        w->mtimes[w->count] = file_mtime("mozhi.toml");
        w->count++;
    }
    /* views/*.html */
    DIR* d = opendir("views");
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL && w->count < 255) {
            size_t len = strlen(e->d_name);
            if ((len > 5 && strcmp(e->d_name + len - 5, ".html") == 0)) {
                char p[PATH_MAX];
                snprintf(p, sizeof(p), "views/%s", e->d_name);
                snprintf(w->paths[w->count], PATH_MAX, "%s", p);
                w->mtimes[w->count] = file_mtime(p);
                w->count++;
            }
        }
        closedir(d);
    }
}

static int cmd_dev_serve(int serve_only, int argc, char** argv) {
    char errbuf[512];
    MzConfig cfg;
    mz_config_init(&cfg);
    if (path_exists("mozhi.toml")) {
        if (!mz_config_load(&cfg, "mozhi.toml", errbuf, sizeof(errbuf))) {
            fprintf(stderr, "mozhi: %s\n", errbuf);
            return 1;
        }
    }
    const char* entry = cfg.project_entry[0] ? cfg.project_entry : "main.mz";
    if (!path_exists(entry)) {
        fprintf(stderr, "mozhi: entry '%s' not found\n", entry);
        return 1;
    }

    /* CLI overrides + env for the app */
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            setenv("MOZHI_HOST", argv[++i], 1);
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            setenv("MOZHI_PORT", argv[++i], 1);
        }
    }
    if (!getenv("MOZHI_HOST") && cfg.server_host[0]) setenv("MOZHI_HOST", cfg.server_host, 0);
    if (!getenv("MOZHI_PORT")) {
        char port[16];
        snprintf(port, sizeof(port), "%d", cfg.server_port);
        setenv("MOZHI_PORT", port, 0);
    }

    /* sandbox roots from [paths] */
    if (cfg.paths_views[0]) setenv("MOZHI_VIEWS", cfg.paths_views, 0);

    mz_config_apply(&cfg);

    int reloads = 0;
    while (1) {
        WatchState* w = NULL;
        pthread_t tid;
        if (!serve_only) {
            w = static_cast<WatchState*>(malloc(sizeof(WatchState)));
            watch_scan(w, entry);
            pthread_create(&tid, NULL, watch_thread, w);
        }

        int rc = run_file(entry, 1);

        if (!serve_only) {
            pthread_join(tid, NULL);
            int was_reload = w->changed;
            free(w);
            mz_http_clear_reload();
            if (rc != 0) {
                fprintf(stderr, "mozhi dev: script exited with an error; waiting for changes...\n");
                /* keep watching and retry on change */
                WatchState* w2 = static_cast<WatchState*>(malloc(sizeof(WatchState)));
                watch_scan(w2, entry);
                while (!w2->changed) {
                    struct timespec ts = { 0, 300 * 1000 * 1000 };
                    nanosleep(&ts, NULL);
                    for (int i = 0; i < w2->count; i++) {
                        long m = file_mtime(w2->paths[i]);
                        if (m != w2->mtimes[i]) { w2->changed = 1; break; }
                    }
                }
                free(w2);
                continue;
            }
            if (!was_reload) break;   /* server stopped for another reason */
            reloads++;
            printf("mozhi dev: change detected — reloading (%d)\n", reloads);
        } else {
            break;
        }
    }
    return 0;
}

/* ================= main dispatch ================= */

/* ================= universal language import =================
 * `mz import <file> --to mz [-o out]` converts a foreign-language source
 * file (implemented: python .py, frontend v0.1) into Mozhi source text —
 * the textual IR consumed by the normal pipeline. Conversion is in-process
 * and never executes the original source.
 * Specification: docs/UNIVERSAL_IMPORT.md. */

/* Language name for a source-file extension (NULL = unknown). */
static const char* lang_for_extension(const char* path) {
    const char* dot = strrchr(path, '.');
    if (!dot) return NULL;
    if (strcmp(dot, ".py") == 0) return "python";
    if (strcmp(dot, ".js") == 0 || strcmp(dot, ".mjs") == 0) return "javascript";
    if (strcmp(dot, ".ts") == 0) return "typescript";
    if (strcmp(dot, ".c") == 0) return "c";
    if (strcmp(dot, ".cpp") == 0 || strcmp(dot, ".cc") == 0) return "cpp";
    if (strcmp(dot, ".rs") == 0) return "rust";
    if (strcmp(dot, ".go") == 0) return "go";
    if (strcmp(dot, ".java") == 0) return "java";
    return NULL;
}

static void print_frontend_diags(PyDiagList* diags) {
    for (int i = 0; i < diags->count; i++) {
        fprintf(stderr, "%s[%d:%d]: %s\n",
                diags->items[i].code, diags->items[i].line,
                diags->items[i].col, diags->items[i].message);
    }
}

/* Read a source file with the frontend size cap. Returns malloc'd buffer
 * or NULL (message printed). */
static char* read_source_capped(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open '%s'\n", path); return NULL; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); fprintf(stderr, "cannot size '%s'\n", path); return NULL; }
    if (sz > (long)PY_MAX_SOURCE_BYTES) {
        fclose(f);
        fprintf(stderr, "'%s' exceeds the source size limit (%d bytes)\n",
                path, PY_MAX_SOURCE_BYTES);
        return NULL;
    }
    fseek(f, 0, SEEK_SET);
    char* buf = static_cast<char*>(malloc((size_t)sz + 1));
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = 0;
    if (out_len) *out_len = rd;
    return buf;
}

/* mz import <file> --to mz [-o out] */
static int cmd_import(int argc, char** argv) {
    const char* file = NULL;
    const char* to = NULL;
    const char* out = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--to") == 0 && i + 1 < argc) {
            to = argv[++i];
        } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) &&
                   i + 1 < argc) {
            out = argv[++i];
        } else if (!file) {
            file = argv[i];
        }
    }
    if (!file || !to) {
        fprintf(stderr, "usage: mozhi import <file> --to mz [-o <out>]\n");
        return 1;
    }
    if (strcmp(to, "mz") != 0) {
        fprintf(stderr,
                "unsupported conversion target '%s' (implemented: mz)\n", to);
        return 1;
    }
    const char* lang = lang_for_extension(file);
    if (!lang) {
        fprintf(stderr,
                "no language frontend is registered for this file type "
                "(implemented: python [.py])\n");
        return 1;
    }
    if (!mz_frontend_available(lang)) {
        const char* v = mz_frontend_version(lang);
        fprintf(stderr,
                "language frontend '%s' is not implemented in this build "
                "(implemented: python v%s) — see docs/UNIVERSAL_IMPORT.md\n",
                lang, v ? v : "none");
        return 1;
    }
    size_t len = 0;
    char* src = read_source_capped(file, &len);
    if (!src) return 1;
    PyDiagList diags;
    char* converted = mz_frontend_convert(lang, src, len, &diags);
    free(src);
    if (!converted) {
        print_frontend_diags(&diags);
        fprintf(stderr, "conversion of '%s' failed with %d diagnostic(s)\n",
                file, diags.total);
        return 1;
    }
    FILE* dst = stdout;
    if (out) {
        dst = fopen(out, "wb");
        if (!dst) {
            fprintf(stderr, "cannot write '%s'\n", out);
            free(converted);
            return 1;
        }
    }
    fwrite(converted, 1, strlen(converted), dst);
    if (out) fclose(dst);
    fprintf(stderr, "converted %s -> %s (python frontend v%s, %zu bytes)\n",
            file, out ? out : "<stdout>", mz_frontend_version(lang),
            strlen(converted));
    free(converted);
    return 0;
}

static void print_usage(void) {
    printf("Mozhi v" MOZHI_VERSION " — a full-stack language with native web, JSON, fs, math and SQLite\n\n");
    printf("usage:\n");
    printf("  mozhi                       start the REPL\n");
    printf("  mozhi <file.mz>             run a script\n");
    printf("  mozhi run <file.mz>         run a script\n");
    printf("  mozhi new <name> [--template web|minimal]\n");
    printf("                              scaffold a new project\n");
    printf("  mozhi dev                   run the project (mozhi.toml) with auto-reload\n");
    printf("  mozhi serve [--host H] [--port P]\n");
    printf("                              run the project without auto-reload\n");
    printf("  mozhi test [dir]            run *.test.mz files (default tests/)\n");
    printf("  mozhi fmt [path]            re-indent .mz files\n");
    printf("  mozhi lint [path]           parse checks + basic warnings\n");
    printf("  mozhi build [--mode interpreter|native] [-o path] [--release|--debug] [--profile name]\n");
    printf("  mozhi import <file> --to mz [-o out]\n");
    printf("                              convert a foreign source (python .py) to .mz\n");
    printf("  mozhi run                  run project using [build] mode from mozhi.toml\n");
    printf("  mozhi version               print version\n");
    printf("  mozhi help                  this help\n");
    printf("\nglobal options (before any command; the short alias 'mz' behaves identically):\n");
    printf("  --json                      emit machine-readable diagnostics (JSON) to stderr\n");
    printf("  --no-color | --color        force plain-text or ANSI-colored diagnostics\n");
    printf("  --verbose | -v              also show grouped/cascade diagnostics\n");
    printf("  --no-ai                     disable the free AI Diagnosis\n");
    printf("  --ai                        force-enable AI Diagnosis (default: interactive runs)\n");
    printf("\ndiagnostics help: every error carries a stable code and a docs URL, e.g.\n");
    printf("  https://crossberry-in.github.io/mozhi-doc/errors/LEX001\n");
}

int main(int argc, char* argv[]) {
    /* Best-effort: raise the stack limit so deep (legitimate) recursion
     * has headroom. The call-depth guard in the interpreter still bounds
     * runaway recursion with a proper diagnostic instead of a crash. */
#ifdef __linux__
    {
        struct rlimit rl;
        if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur < rl.rlim_max) {
            rl.rlim_cur = rl.rlim_max;
            setrlimit(RLIMIT_STACK, &rl);
        }
    }
#endif

    if (argc < 2) {
        repl();
        return 0;
    }

    int consumed = parse_global_flags(argc, argv); /* count includes argv[0] */
    if (consumed >= argc) {
        /* only global flags were given: start the REPL */
        repl();
        return 0;
    }
    argv += consumed - 1; /* keep argv[0] = program name */
    argc -= consumed - 1;

    const char* cmd = argv[1];

    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("Mozhi " MOZHI_VERSION "\n");
        return 0;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "run") == 0) {
        if (argc == 2 && path_exists("mozhi.toml")) return cmd_run_project();
        if (argc < 3) {
            MZDiagnostics d;
            diag_setup(&d, NULL, "<cli>");
            mz_diag_emit_code(&d, "CLI003", 0, 0, 0, 0,
                              "'mozhi run' needs a script file argument");
            mz_diag_set_help(&d, "usage: mozhi run <file.mz>");
            mz_diag_finalize(&d);
            mz_diag_render(&d, stderr);
            return 1;
        }
        object_set_script_args(argc - 3, argv + 3);
        return run_file(argv[2], 0);
    }
    if (strcmp(cmd, "new") == 0) {
        return cmd_new(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "test") == 0) {
        return cmd_test(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "fmt") == 0) {
        return cmd_fmt(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "lint") == 0) {
        return cmd_lint(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "import") == 0) {
        return cmd_import(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "build") == 0) {
        return cmd_build(argc - 2, argv + 2);
    }
    if (strcmp(cmd, "dev") == 0) {
        return cmd_dev_serve(0, argc - 2, argv + 2);
    }
    if (strcmp(cmd, "serve") == 0) {
        return cmd_dev_serve(1, argc - 2, argv + 2);
    }
    if (strcmp(cmd, "repl") == 0) {
        repl();
        return 0;
    }

    /* Unknown word that is not an existing file: report it as an unknown
     * command instead of a confusing "cannot open file". Legacy behavior
     * is preserved for anything that names an existing path or *.mz file. */
    if (!path_exists(cmd) && !strchr(cmd, '/') && strcmp(strrchr(cmd, '.') ? strrchr(cmd, '.') : "", ".mz") != 0) {
        MZDiagnostics d;
        diag_setup(&d, NULL, "<cli>");
        mz_diag_emit_code(&d, "CLI002", 0, 0, 0, 0,
                          "unknown command '%s'", cmd);
        mz_diag_set_help(&d, "run 'mozhi help' to list commands, or pass a .mz script path");
        mz_diag_finalize(&d);
        mz_diag_render(&d, stderr);
        return 1;
    }

    /* default: treat as a script path */
    object_set_script_args(argc - 2, argv + 2);
    return run_file(argv[1], 0);
}
