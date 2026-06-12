/* json.c - recursive-descent JSON parser + string builder. */
#include "json.h"
#include <stdlib.h>
#include <string.h>

/* ---------- parser state ---------- */
typedef struct {
    const char *p;     /* current position */
    const char *end;   /* one past last byte */
    int         ok;    /* set to 0 on any error */
    int         depth; /* recursion guard against stack overflow on Win9x */
} jp;

#define JSON_MAX_DEPTH 64

static void skip_ws(jp *j)
{
    while (j->p < j->end) {
        char c = *j->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') j->p++;
        else break;
    }
}

static json_value *new_node(json_type t)
{
    json_value *v = (json_value *)calloc(1, sizeof(json_value));
    if (v) v->type = t;
    return v;
}

static json_value *parse_value(jp *j); /* fwd */

/* Encode one Unicode code point as UTF-8 into dst (4 bytes max). Returns count. */
static int utf8_encode(unsigned long cp, char *dst)
{
    if (cp < 0x80) { dst[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    dst[0] = (char)(0xF0 | (cp >> 18));
    dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int hex4(const char *p, unsigned long *out)
{
    unsigned long v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned long)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned long)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned long)(c - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

/* Parse a JSON string (assumes current char is the opening quote).
 * Returns a freshly malloc'd decoded UTF-8 string, or NULL on error. */
static char *parse_string_raw(jp *j)
{
    str out;
    str_init(&out);
    if (!out.data) { j->ok = 0; return NULL; }

    j->p++; /* skip opening quote */
    while (j->p < j->end) {
        char c = *j->p++;
        if (c == '"') {
            return str_detach(&out);
        }
        if (c == '\\') {
            char e;
            if (j->p >= j->end) break;
            e = *j->p++;
            switch (e) {
                case '"':  str_append_char(&out, '"');  break;
                case '\\': str_append_char(&out, '\\'); break;
                case '/':  str_append_char(&out, '/');  break;
                case 'b':  str_append_char(&out, '\b'); break;
                case 'f':  str_append_char(&out, '\f'); break;
                case 'n':  str_append_char(&out, '\n'); break;
                case 'r':  str_append_char(&out, '\r'); break;
                case 't':  str_append_char(&out, '\t'); break;
                case 'u': {
                    unsigned long cp;
                    char buf[4];
                    int n;
                    if (j->p + 4 > j->end || !hex4(j->p, &cp)) goto fail;
                    j->p += 4;
                    /* surrogate pair */
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        unsigned long lo;
                        if (j->p + 6 <= j->end && j->p[0] == '\\' && j->p[1] == 'u'
                            && hex4(j->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            j->p += 6;
                        }
                    }
                    n = utf8_encode(cp, buf);
                    str_append(&out, buf, (size_t)n);
                    break;
                }
                default: goto fail;
            }
        } else {
            str_append_char(&out, c);
        }
    }
fail:
    str_free(&out);
    j->ok = 0;
    return NULL;
}

static json_value *parse_string(jp *j)
{
    json_value *v;
    char *s = parse_string_raw(j);
    if (!s) return NULL;
    v = new_node(JSON_STRING);
    if (!v) { free(s); j->ok = 0; return NULL; }
    v->u.string = s;
    return v;
}

static json_value *parse_number(jp *j)
{
    const char *start = j->p;
    char tmp[64];
    size_t n;
    json_value *v;

    if (j->p < j->end && (*j->p == '-' || *j->p == '+')) j->p++;
    while (j->p < j->end) {
        char c = *j->p;
        if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E'
            || c == '+' || c == '-') j->p++;
        else break;
    }
    n = (size_t)(j->p - start);
    if (n == 0 || n >= sizeof(tmp)) { j->ok = 0; return NULL; }
    memcpy(tmp, start, n);
    tmp[n] = '\0';

    v = new_node(JSON_NUMBER);
    if (!v) { j->ok = 0; return NULL; }
    v->u.number = atof(tmp);
    return v;
}

static int match_lit(jp *j, const char *lit)
{
    size_t n = strlen(lit);
    if ((size_t)(j->end - j->p) < n) return 0;
    if (memcmp(j->p, lit, n) != 0) return 0;
    j->p += n;
    return 1;
}

/* Append a child pointer to a list-bearing node. */
static int list_push(json_value *parent, json_value *child)
{
    size_t nc = parent->u.list.count + 1;
    json_value **ni = (json_value **)realloc(parent->u.list.items,
                                             nc * sizeof(json_value *));
    if (!ni) return 0;
    parent->u.list.items = ni;
    parent->u.list.items[parent->u.list.count] = child;
    parent->u.list.count = nc;
    return 1;
}

static json_value *parse_array(jp *j)
{
    json_value *arr = new_node(JSON_ARRAY);
    if (!arr) { j->ok = 0; return NULL; }
    j->p++; /* [ */
    skip_ws(j);
    if (j->p < j->end && *j->p == ']') { j->p++; return arr; }
    for (;;) {
        json_value *item = parse_value(j);
        if (!j->ok || !item) { json_free(arr); return NULL; }
        if (!list_push(arr, item)) { json_free(item); json_free(arr); j->ok = 0; return NULL; }
        skip_ws(j);
        if (j->p >= j->end) { json_free(arr); j->ok = 0; return NULL; }
        if (*j->p == ',') { j->p++; skip_ws(j); continue; }
        if (*j->p == ']') { j->p++; return arr; }
        json_free(arr); j->ok = 0; return NULL;
    }
}

static json_value *parse_object(jp *j)
{
    json_value *obj = new_node(JSON_OBJECT);
    if (!obj) { j->ok = 0; return NULL; }
    j->p++; /* { */
    skip_ws(j);
    if (j->p < j->end && *j->p == '}') { j->p++; return obj; }
    for (;;) {
        char *key;
        json_value *val;
        skip_ws(j);
        if (j->p >= j->end || *j->p != '"') { json_free(obj); j->ok = 0; return NULL; }
        key = parse_string_raw(j);
        if (!key) { json_free(obj); return NULL; }
        skip_ws(j);
        if (j->p >= j->end || *j->p != ':') { free(key); json_free(obj); j->ok = 0; return NULL; }
        j->p++;
        val = parse_value(j);
        if (!j->ok || !val) { free(key); json_free(obj); return NULL; }
        val->key = key; /* val now owns key */
        if (!list_push(obj, val)) { json_free(val); json_free(obj); j->ok = 0; return NULL; }
        skip_ws(j);
        if (j->p >= j->end) { json_free(obj); j->ok = 0; return NULL; }
        if (*j->p == ',') { j->p++; continue; }
        if (*j->p == '}') { j->p++; return obj; }
        json_free(obj); j->ok = 0; return NULL;
    }
}

static json_value *parse_value(jp *j)
{
    json_value *v;
    if (j->depth >= JSON_MAX_DEPTH) { j->ok = 0; return NULL; }
    j->depth++;
    skip_ws(j);
    if (j->p >= j->end) { j->ok = 0; j->depth--; return NULL; }

    switch (*j->p) {
        case '"': v = parse_string(j); break;
        case '{': v = parse_object(j); break;
        case '[': v = parse_array(j); break;
        case 't':
            v = match_lit(j, "true") ? new_node(JSON_BOOL) : NULL;
            if (v) v->u.boolean = 1; else j->ok = 0;
            break;
        case 'f':
            v = match_lit(j, "false") ? new_node(JSON_BOOL) : NULL;
            if (v) v->u.boolean = 0; else j->ok = 0;
            break;
        case 'n':
            v = match_lit(j, "null") ? new_node(JSON_NULL) : NULL;
            if (!v) j->ok = 0;
            break;
        default:
            v = parse_number(j);
            break;
    }
    j->depth--;
    return v;
}

json_value *json_parse(const char *text, size_t len)
{
    jp j;
    json_value *root;
    j.p = text;
    j.end = text + len;
    j.ok = 1;
    j.depth = 0;
    root = parse_value(&j);
    if (!j.ok) {
        if (root) json_free(root);
        return NULL;
    }
    return root;
}

void json_free(json_value *v)
{
    if (!v) return;
    if (v->key) free(v->key);
    switch (v->type) {
        case JSON_STRING:
            if (v->u.string) free(v->u.string);
            break;
        case JSON_ARRAY:
        case JSON_OBJECT: {
            size_t i;
            for (i = 0; i < v->u.list.count; i++)
                json_free(v->u.list.items[i]);
            if (v->u.list.items) free(v->u.list.items);
            break;
        }
        default: break;
    }
    free(v);
}

json_value *json_obj_get(const json_value *obj, const char *key)
{
    size_t i;
    if (!obj || obj->type != JSON_OBJECT) return NULL;
    for (i = 0; i < obj->u.list.count; i++) {
        json_value *m = obj->u.list.items[i];
        if (m->key && strcmp(m->key, key) == 0) return m;
    }
    return NULL;
}

json_value *json_arr_at(const json_value *arr, size_t index)
{
    if (!arr || arr->type != JSON_ARRAY) return NULL;
    if (index >= arr->u.list.count) return NULL;
    return arr->u.list.items[index];
}

const char *json_as_string(const json_value *v)
{
    if (!v || v->type != JSON_STRING) return NULL;
    return v->u.string;
}

double json_as_number(const json_value *v, double def)
{
    if (!v || v->type != JSON_NUMBER) return def;
    return v->u.number;
}

int json_as_bool(const json_value *v, int def)
{
    if (!v || v->type != JSON_BOOL) return def;
    return v->u.boolean;
}

/* ---------- builder ---------- */
int json_write_string(str *s, const char *utf8)
{
    const unsigned char *p = (const unsigned char *)utf8;
    if (!str_append_char(s, '"')) return 0;
    if (utf8) {
        for (; *p; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"':  str_append_cstr(s, "\\\""); break;
                case '\\': str_append_cstr(s, "\\\\"); break;
                case '\b': str_append_cstr(s, "\\b");  break;
                case '\f': str_append_cstr(s, "\\f");  break;
                case '\n': str_append_cstr(s, "\\n");  break;
                case '\r': str_append_cstr(s, "\\r");  break;
                case '\t': str_append_cstr(s, "\\t");  break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        /* control char -> \u00XX */
                        static const char *hexd = "0123456789abcdef";
                        buf[0] = '\\'; buf[1] = 'u'; buf[2] = '0'; buf[3] = '0';
                        buf[4] = hexd[(c >> 4) & 0xF];
                        buf[5] = hexd[c & 0xF];
                        str_append(s, buf, 6);
                    } else {
                        /* pass through (UTF-8 bytes go through verbatim) */
                        str_append_char(s, (char)c);
                    }
            }
        }
    }
    return str_append_char(s, '"');
}
