/*
 * mz_json.cpp — native `json` module.
 *
 * import json
 * json.parse(text)                  -> map/array/number/string/bool/null
 * json.stringify(value)             -> compact JSON string
 * json.stringify_pretty(value, ind) -> indented JSON string (default 2)
 * json.validate(text)               -> { valid: true/false, error, position }
 *
 * Parsing is strict RFC 8259 with a 128-depth limit; malformed input yields
 * OBJ_ERROR with byte position. Serializing unsupported values (functions,
 * native handles, errors, NaN/Inf) yields OBJ_ERROR.
 */
#include "mz_modules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#define JSON_MAX_DEPTH 128

/* ================= parser ================= */

typedef struct {
    const char* src;
    size_t pos;
    size_t len;
    int depth;
    char err[256];
} JsonParser;

static void jp_skip_ws(JsonParser* p) {
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static Object* jp_fail(JsonParser* p, const char* msg) {
    char buf[512];
    snprintf(buf, sizeof(buf), "json.parse: %s at position %zu", msg, p->pos);
    return object_error_new(buf);
}

static Object* jp_value(JsonParser* p);

static Object* jp_string(JsonParser* p) {
    /* expects p->src[p->pos] == '"' */
    p->pos++;   /* skip opening quote */
    size_t cap = 32;
    char* buf = static_cast<char*>(malloc(cap));
    size_t n = 0;
    while (1) {
        if (p->pos >= p->len) { free(buf); return jp_fail(p, "unterminated string"); }
        unsigned char c = (unsigned char)p->src[p->pos];
        if (c == '"') { p->pos++; break; }
        if (c == '\\') {
            if (p->pos + 1 >= p->len) { free(buf); return jp_fail(p, "bad escape"); }
            char e = p->src[p->pos + 1];
            p->pos += 2;
            char decoded = 0;
            switch (e) {
                case '"': decoded = '"'; break;
                case '\\': decoded = '\\'; break;
                case '/': decoded = '/'; break;
                case 'b': decoded = '\b'; break;
                case 'f': decoded = '\f'; break;
                case 'n': decoded = '\n'; break;
                case 'r': decoded = '\r'; break;
                case 't': decoded = '\t'; break;
                case 'u': {
                    if (p->pos + 4 > p->len) { free(buf); return jp_fail(p, "bad \\u escape"); }
                    unsigned int cp = 0;
                    for (int i = 0; i < 4; i++) {
                        char h = p->src[p->pos + i];
                        int hv = (h >= '0' && h <= '9') ? h - '0'
                               : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                               : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                        if (hv < 0) { free(buf); return jp_fail(p, "bad \\u escape"); }
                        cp = cp * 16 + (unsigned)hv;
                    }
                    p->pos += 4;
                    /* surrogate pair */
                    if (cp >= 0xD800 && cp <= 0xDBFF && p->pos + 6 <= p->len &&
                        p->src[p->pos] == '\\' && p->src[p->pos + 1] == 'u') {
                        unsigned int lo = 0;
                        int ok_lo = 1;
                        for (int i = 0; i < 4; i++) {
                            char h = p->src[p->pos + 2 + i];
                            int hv = (h >= '0' && h <= '9') ? h - '0'
                                   : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                                   : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                            if (hv < 0) { ok_lo = 0; break; }
                            lo = lo * 16 + (unsigned)hv;
                        }
                        if (ok_lo && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p->pos += 6;
                        }
                    }
                    /* encode UTF-8 */
                    char utf8[4];
                    int ulen = 0;
                    if (cp < 0x80) { utf8[ulen++] = (char)cp; }
                    else if (cp < 0x800) {
                        utf8[ulen++] = (char)(0xC0 | (cp >> 6));
                        utf8[ulen++] = (char)(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        utf8[ulen++] = (char)(0xE0 | (cp >> 12));
                        utf8[ulen++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        utf8[ulen++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        utf8[ulen++] = (char)(0xF0 | (cp >> 18));
                        utf8[ulen++] = (char)(0x80 | ((cp >> 12) & 0x3F));
                        utf8[ulen++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        utf8[ulen++] = (char)(0x80 | (cp & 0x3F));
                    }
                    if (n + (size_t)ulen + 1 > cap) { cap = (n + ulen + 1) * 2; buf = static_cast<char*>(realloc(buf, cap)); }
                    memcpy(buf + n, utf8, (size_t)ulen);
                    n += (size_t)ulen;
                    continue;
                }
                default: free(buf); return jp_fail(p, "invalid escape sequence");
            }
            if (n + 2 > cap) { cap *= 2; buf = static_cast<char*>(realloc(buf, cap)); }
            buf[n++] = decoded;
            continue;
        }
        if (c < 0x20) { free(buf); return jp_fail(p, "control character in string"); }
        if (n + 2 > cap) { cap *= 2; buf = static_cast<char*>(realloc(buf, cap)); }
        buf[n++] = (char)c;
        p->pos++;
    }
    buf[n] = 0;
    Object* out = object_string_new(buf);
    free(buf);
    return out;
}

static Object* jp_number(JsonParser* p) {
    size_t start = p->pos;
    if (p->pos < p->len && (p->src[p->pos] == '-' || p->src[p->pos] == '+')) p->pos++;
    int is_float = 0;
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (isdigit((unsigned char)c)) p->pos++;
        else if (c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') { is_float = 1; p->pos++; }
        else break;
    }
    char tmp[64];
    size_t n = p->pos - start;
    if (n == 0 || n >= sizeof(tmp)) return jp_fail(p, "invalid number");
    memcpy(tmp, p->src + start, n);
    tmp[n] = 0;
    if (is_float) {
        return object_float_new(strtod(tmp, NULL));
    }
    long long v = strtoll(tmp, NULL, 10);
    if (v > 2147483647LL || v < -2147483648LL) return object_float_new((double)v);
    return object_int_new((int)v);
}

static Object* jp_value(JsonParser* p) {
    if (++p->depth > JSON_MAX_DEPTH) {
        p->depth--;
        return jp_fail(p, "maximum nesting depth exceeded");
    }
    jp_skip_ws(p);
    if (p->pos >= p->len) { p->depth--; return jp_fail(p, "unexpected end of input"); }
    char c = p->src[p->pos];
    Object* out = NULL;
    if (c == '{') {
        p->pos++;
        Object* map = object_map_new();
        jp_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '}') {
            p->pos++;
            p->depth--;
            return map;
        }
        while (1) {
            jp_skip_ws(p);
            if (p->pos >= p->len || p->src[p->pos] != '"') {
                object_free(map);
                p->depth--;
                return jp_fail(p, "expected string key in object");
            }
            Object* key = jp_string(p);
            if (key->type == OBJ_ERROR) { object_free(map); p->depth--; return key; }
            jp_skip_ws(p);
            if (p->pos >= p->len || p->src[p->pos] != ':') {
                object_free(map); object_free(key);
                p->depth--;
                return jp_fail(p, "expected ':' after object key");
            }
            p->pos++;
            Object* val = jp_value(p);
            if (val->type == OBJ_ERROR) { object_free(map); object_free(key); p->depth--; return val; }
            map_set(map, key->as.string_val, val);  /* duplicate keys: last wins */
            object_free(key);
            jp_skip_ws(p);
            if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->src[p->pos] == '}') { p->pos++; break; }
            object_free(map);
            p->depth--;
            return jp_fail(p, "expected ',' or '}' in object");
        }
        out = map;
    } else if (c == '[') {
        p->pos++;
        Object* arr = object_array_new(0);
        jp_skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == ']') {
            p->pos++;
            p->depth--;
            return arr;
        }
        int count = 0;
        while (1) {
            Object* val = jp_value(p);
            if (val->type == OBJ_ERROR) { object_free(arr); p->depth--; return val; }
            arr->as.array.elements = static_cast<Object**>(realloc(arr->as.array.elements, sizeof(Object*) * (size_t)(count + 1)));
            arr->as.array.elements[count++] = val;
            arr->as.array.count = count;
            jp_skip_ws(p);
            if (p->pos < p->len && p->src[p->pos] == ',') { p->pos++; continue; }
            if (p->pos < p->len && p->src[p->pos] == ']') { p->pos++; break; }
            object_free(arr);
            p->depth--;
            return jp_fail(p, "expected ',' or ']' in array");
        }
        out = arr;
    } else if (c == '"') {
        out = jp_string(p);
    } else if (c == 't' && p->pos + 4 <= p->len && strncmp(p->src + p->pos, "true", 4) == 0) {
        p->pos += 4;
        out = object_boolean_new(1);
    } else if (c == 'f' && p->pos + 5 <= p->len && strncmp(p->src + p->pos, "false", 5) == 0) {
        p->pos += 5;
        out = object_boolean_new(0);
    } else if (c == 'n' && p->pos + 4 <= p->len && strncmp(p->src + p->pos, "null", 4) == 0) {
        p->pos += 4;
        out = object_null_new();
    } else if (c == '-' || c == '+' || isdigit((unsigned char)c)) {
        out = jp_number(p);
    } else {
        return jp_fail(p, "unexpected character");
    }
    p->depth--;
    return out;
}

Object* mz_json_parse(const char* text) {
    if (!text) return object_error_new("json.parse: input is null");
    JsonParser p = { text, 0, strlen(text), 0, {0} };
    Object* v = jp_value(&p);
    if (v->type == OBJ_ERROR) return v;
    jp_skip_ws(&p);
    if (p.pos < p.len) {
        object_free(v);
        return jp_fail(&p, "unexpected trailing content");
    }
    return v;
}

/* ================= serializer ================= */

typedef struct {
    char* buf;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_put(StrBuf* sb, const char* s) {
    size_t n = strlen(s);
    if (sb->len + n + 1 > sb->cap) {
        while (sb->len + n + 1 > sb->cap) sb->cap = sb->cap < 64 ? 64 : sb->cap * 2;
        sb->buf = static_cast<char*>(realloc(sb->buf, sb->cap));
    }
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = 0;
}

static void sb_putc(StrBuf* sb, char c) {
    char tmp[2] = { c, 0 };
    sb_put(sb, tmp);
}

static void sb_indent(StrBuf* sb, int pretty, int depth, int indent) {
    if (!pretty) return;
    sb_putc(sb, '\n');
    for (int i = 0; i < depth * indent; i++) sb_putc(sb, ' ');
}

static int serialize(StrBuf* sb, Object* obj, int pretty, int depth, int indent, char* errbuf, size_t errlen);

static int serialize(StrBuf* sb, Object* obj, int pretty, int depth, int indent, char* errbuf, size_t errlen) {
    char tmp[64];
    if (!obj) { sb_put(sb, "null"); return 1; }
    switch (obj->type) {
        case OBJ_NULL:
            sb_put(sb, "null");
            return 1;
        case OBJ_BOOLEAN:
            sb_put(sb, obj->as.bool_val ? "true" : "false");
            return 1;
        case OBJ_INT:
            snprintf(tmp, sizeof(tmp), "%lld", obj->as.int_val);
            sb_put(sb, tmp);
            return 1;
        case OBJ_FLOAT:
            if (isnan(obj->as.float_val) || isinf(obj->as.float_val)) {
                snprintf(errbuf, errlen, "json.stringify: cannot serialize NaN/Infinity");
                return 0;
            }
            snprintf(tmp, sizeof(tmp), "%.17g", obj->as.float_val);
            sb_put(sb, tmp);
            return 1;
        case OBJ_STRING: {
            char* esc = mz_json_escape(obj->as.string_val);
            sb_putc(sb, '"');
            sb_put(sb, esc);
            sb_putc(sb, '"');
            free(esc);
            return 1;
        }
        case OBJ_ARRAY:
            if (depth > JSON_MAX_DEPTH) {
                snprintf(errbuf, errlen, "json.stringify: maximum nesting depth exceeded");
                return 0;
            }
            if (obj->as.array.count == 0) { sb_put(sb, "[]"); return 1; }
            sb_putc(sb, '[');
            for (int i = 0; i < obj->as.array.count; i++) {
                if (i > 0) sb_putc(sb, pretty ? ',' : ',');
                if (pretty) sb_indent(sb, pretty, depth + 1, indent);
                if (!serialize(sb, obj->as.array.elements[i], pretty, depth + 1, indent, errbuf, errlen)) return 0;
            }
            if (pretty) sb_indent(sb, pretty, depth, indent);
            sb_putc(sb, ']');
            return 1;
        case OBJ_MAP:
            if (depth > JSON_MAX_DEPTH) {
                snprintf(errbuf, errlen, "json.stringify: maximum nesting depth exceeded");
                return 0;
            }
            if (obj->as.map.count == 0) { sb_put(sb, "{}"); return 1; }
            sb_putc(sb, '{');
            for (int i = 0; i < obj->as.map.count; i++) {
                if (i > 0) sb_putc(sb, ',');
                if (pretty) sb_indent(sb, pretty, depth + 1, indent);
                char* esc = mz_json_escape(obj->as.map.keys[i]);
                sb_putc(sb, '"');
                sb_put(sb, esc);
                free(esc);
                sb_putc(sb, '"');
                sb_putc(sb, ':');
                if (pretty) sb_putc(sb, ' ');
                if (!serialize(sb, obj->as.map.values[i], pretty, depth + 1, indent, errbuf, errlen)) return 0;
            }
            if (pretty) sb_indent(sb, pretty, depth, indent);
            sb_putc(sb, '}');
            return 1;
        default:
            snprintf(errbuf, errlen, "json.stringify: unsupported value of type %s",
                     object_type_name(obj->type));
            return 0;
    }
}

char* mz_json_stringify(Object* obj, char* errbuf, size_t errlen) {
    StrBuf sb = { NULL, 0, 0 };
    errbuf[0] = 0;
    if (!serialize(&sb, obj, 0, 0, 0, errbuf, errlen)) {
        free(sb.buf);
        return NULL;
    }
    if (!sb.buf) sb.buf = strdup("");
    return sb.buf;
}

char* mz_json_stringify_pretty(Object* obj, int indent, char* errbuf, size_t errlen) {
    if (indent < 1) indent = 2;
    if (indent > 16) indent = 16;
    StrBuf sb = { NULL, 0, 0 };
    errbuf[0] = 0;
    if (!serialize(&sb, obj, 1, 0, indent, errbuf, errlen)) {
        free(sb.buf);
        return NULL;
    }
    if (!sb.buf) sb.buf = strdup("");
    return sb.buf;
}

/* ================= module functions ================= */

static Object* json_parse_fn(Object* args) {
    const char* text = mz_arg_string(args, 0);
    if (!text) return mz_errorf("json.parse(text): text must be a string");
    return mz_json_parse(text);
}

static Object* json_stringify_fn(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("json.stringify(value): expected 1 argument");
    char errbuf[256];
    char* out = mz_json_stringify(args->as.array.elements[0], errbuf, sizeof(errbuf));
    if (!out) return object_error_new(errbuf);
    Object* s = object_string_new(out);
    free(out);
    return s;
}

static Object* json_stringify_pretty_fn(Object* args) {
    if (mz_argc(args) < 1) return mz_errorf("json.stringify_pretty(value[, indent]): expected at least 1 argument");
    int err = 0;
    long long indent = 2;
    if (mz_argc(args) >= 2) indent = mz_arg_int(args, 1, &err);
    char errbuf[256];
    char* out = mz_json_stringify_pretty(args->as.array.elements[0], (int)indent, errbuf, sizeof(errbuf));
    if (!out) return object_error_new(errbuf);
    Object* s = object_string_new(out);
    free(out);
    return s;
}

static Object* json_validate_fn(Object* args) {
    const char* text = mz_arg_string(args, 0);
    if (!text) return mz_errorf("json.validate(text): text must be a string");
    JsonParser p = { text, 0, strlen(text), 0, {0} };
    Object* v = jp_value(&p);
    Object* result = object_map_new();
    if (v->type == OBJ_ERROR) {
        map_set(result, "valid", object_boolean_new(0));
        map_set(result, "error", object_string_new(v->as.error.message));
        map_set(result, "position", object_int_new((int)p.pos));
        object_free(v);
        return result;
    }
    object_free(v);
    jp_skip_ws(&p);
    if (p.pos < p.len) {
        map_set(result, "valid", object_boolean_new(0));
        map_set(result, "error", object_string_new("unexpected trailing content"));
        map_set(result, "position", object_int_new((int)p.pos));
        return result;
    }
    map_set(result, "valid", object_boolean_new(1));
    return result;
}

Object* mz_json_module(void) {
    Environment* menv = env_new(NULL);
    env_set(menv, "parse", object_builtin_new_fn("parse", json_parse_fn));
    env_set(menv, "stringify", object_builtin_new_fn("stringify", json_stringify_fn));
    env_set(menv, "stringify_pretty", object_builtin_new_fn("stringify_pretty", json_stringify_pretty_fn));
    env_set(menv, "validate", object_builtin_new_fn("validate", json_validate_fn));
    return object_module_new("json", menv);
}
