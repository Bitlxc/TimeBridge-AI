/* json.h - tiny JSON parser + helpers, tuned for AI API payloads.
 *
 * Why hand-rolled: old compilers + Win9x mean we avoid external deps.
 * The parser is a recursive-descent DOM over a single arena of nodes,
 * so freeing a parse is one free() of the node array + owned strings.
 *
 * Only what the app needs: objects, arrays, strings, numbers, bool,
 * null. Strings are decoded (\uXXXX -> UTF-8, escapes resolved).
 */
#ifndef JSON_H
#define JSON_H

#include <stddef.h>

typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} json_type;

typedef struct json_value json_value;

struct json_value {
    json_type type;
    /* For OBJECT: key of this member (NULL for non-members / root). */
    char *key;
    union {
        int          boolean;
        double       number;
        char        *string;   /* decoded UTF-8, NUL-terminated */
        struct {               /* ARRAY / OBJECT */
            json_value **items;
            size_t       count;
        } list;
    } u;
};

/* Parse a NUL-terminated (or length-bounded) buffer. Returns root node
 * or NULL on syntax error. Free with json_free(). */
json_value *json_parse(const char *text, size_t len);
void        json_free(json_value *v);

/* Navigation helpers (NULL-safe; return NULL/0 if missing or wrong type). */
json_value *json_obj_get(const json_value *obj, const char *key);
json_value *json_arr_at(const json_value *arr, size_t index);
const char *json_as_string(const json_value *v);   /* NULL if not a string */
double      json_as_number(const json_value *v, double def);
int         json_as_bool(const json_value *v, int def);

/* --- Builder helpers (write JSON into a str) --- */
#include "str.h"
/* Append a JSON-escaped string literal, including surrounding quotes. */
int json_write_string(str *s, const char *utf8);

#endif /* JSON_H */
