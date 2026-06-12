/* config.c - INI load/save + built-in provider defaults. */
#include "config.h"
#include "compat.h"
#include "str.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- light obfuscation for the API key at rest ----
 * NOT real security: Win9x has no keystore. This only stops the key
 * from sitting in plain sight in the .ini. XOR with a fixed pad, then
 * hex-encode. Documented as such so nobody mistakes it for crypto. */
static const unsigned char KEY_PAD[] = {
    0x5A, 0xA5, 0x3C, 0xC3, 0x17, 0x71, 0x8E, 0xE8,
    0x24, 0x42, 0x99, 0x9D, 0x6B, 0xB6, 0x4F, 0xF4
};

static void obfuscate(const char *in, str *out)
{
    static const char *hexd = "0123456789abcdef";
    size_t i, n = strlen(in);
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)in[i] ^ KEY_PAD[i % sizeof(KEY_PAD)];
        str_append_char(out, hexd[(c >> 4) & 0xF]);
        str_append_char(out, hexd[c & 0xF]);
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void deobfuscate(const char *hex, char *out, size_t outsz)
{
    size_t n = strlen(hex), i, o = 0;
    for (i = 0; i + 1 < n && o + 1 < outsz; i += 2) {
        int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
        unsigned char c;
        if (hi < 0 || lo < 0) break;
        c = (unsigned char)((hi << 4) | lo);
        out[o++] = (char)(c ^ KEY_PAD[(i / 2) % sizeof(KEY_PAD)]);
    }
    out[o] = '\0';
}

/* ---- field helpers ---- */
static void set_field(char *dst, const char *src)
{
    size_t n = strlen(src);
    if (n >= CFG_STR) n = CFG_STR - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* trim trailing CR/LF/space in place */
static void rtrim(char *s)
{
    size_t n = strlen(s);
    while (n > 0) {
        char c = s[n - 1];
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t') s[--n] = '\0';
        else break;
    }
}

static void ltrim_copy(const char *s, char *out, size_t outsz)
{
    size_t o = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s && o + 1 < outsz) out[o++] = *s++;
    out[o] = '\0';
}

/* ---- built-in defaults ---- */
static void add_default(app_config *cfg, const char *id, const char *label,
                        const char *host, const char *path, const char *model)
{
    provider_cfg *p;
    if (cfg->count >= CFG_MAX_PROVIDERS) return;
    p = &cfg->providers[cfg->count++];
    memset(p, 0, sizeof(*p));
    set_field(p->id, id);
    set_field(p->label, label);
    set_field(p->host, host);
    p->port = 443;
    set_field(p->path, path);
    set_field(p->model, model);
    p->api_key[0] = '\0';
    p->stream = 1;
}

static void load_defaults(app_config *cfg)
{
    cfg->count = 0;
    /* All four below are OpenAI /chat/completions compatible. */
    add_default(cfg, "deepseek", "DeepSeek",
                "api.deepseek.com", "/chat/completions", "deepseek-chat");
    add_default(cfg, "openai", "OpenAI",
                "api.openai.com", "/v1/chat/completions", "gpt-4o-mini");
    add_default(cfg, "moonshot", "Moonshot (Kimi)",
                "api.moonshot.cn", "/v1/chat/completions", "moonshot-v1-8k");
    add_default(cfg, "zhipu", "Zhipu GLM",
                "open.bigmodel.cn", "/api/paas/v4/chat/completions", "glm-4-flash");
    cfg->active = 0;
}

/* ---- INI parsing ---- */
int config_find(const app_config *cfg, const char *id)
{
    int i;
    for (i = 0; i < cfg->count; i++)
        if (strcmp(cfg->providers[i].id, id) == 0) return i;
    return -1;
}

provider_cfg *config_active(app_config *cfg)
{
    if (cfg->active < 0 || cfg->active >= cfg->count) return NULL;
    return &cfg->providers[cfg->active];
}

void config_load(app_config *cfg, const char *ini_path)
{
    FILE *f;
    char line[1024];
    char cur_section[CFG_STR];
    char active_id[CFG_STR];
    provider_cfg *p = NULL;

    memset(cfg, 0, sizeof(*cfg));
    cfg->active = -1;
    cur_section[0] = '\0';
    active_id[0] = '\0';

    f = fopen(ini_path, "rb");
    if (!f) {
        load_defaults(cfg);
        return;
    }

    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        rtrim(s);
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '\0' || *s == ';' || *s == '#') continue;

        if (*s == '[') {
            char *end = strchr(s, ']');
            if (end) {
                size_t n = (size_t)(end - s - 1);
                if (n >= CFG_STR) n = CFG_STR - 1;
                memcpy(cur_section, s + 1, n);
                cur_section[n] = '\0';
                p = NULL;
                /* provider.<id> opens a new provider entry */
                if (strncmp(cur_section, "provider.", 9) == 0
                    && cfg->count < CFG_MAX_PROVIDERS) {
                    p = &cfg->providers[cfg->count++];
                    memset(p, 0, sizeof(*p));
                    set_field(p->id, cur_section + 9);
                    p->port = 443;
                    p->stream = 1;
                    set_field(p->label, p->id);
                }
            }
            continue;
        }

        {
            char *eq = strchr(s, '=');
            char keybuf[CFG_STR], valbuf[1024];
            if (!eq) continue;
            *eq = '\0';
            ltrim_copy(s, keybuf, sizeof(keybuf));
            rtrim(keybuf);
            ltrim_copy(eq + 1, valbuf, sizeof(valbuf));

            if (strcmp(cur_section, "general") == 0) {
                if (strcmp(keybuf, "active") == 0) set_field(active_id, valbuf);
            } else if (p) {
                if      (strcmp(keybuf, "label") == 0) set_field(p->label, valbuf);
                else if (strcmp(keybuf, "host")  == 0) set_field(p->host, valbuf);
                else if (strcmp(keybuf, "port")  == 0) p->port = atoi(valbuf);
                else if (strcmp(keybuf, "path")  == 0) set_field(p->path, valbuf);
                else if (strcmp(keybuf, "model") == 0) set_field(p->model, valbuf);
                else if (strcmp(keybuf, "stream")== 0) p->stream = atoi(valbuf);
                else if (strcmp(keybuf, "api_key") == 0)
                    deobfuscate(valbuf, p->api_key, sizeof(p->api_key));
            }
        }
    }
    fclose(f);

    if (cfg->count == 0) {
        load_defaults(cfg);
        return;
    }
    if (active_id[0]) cfg->active = config_find(cfg, active_id);
    if (cfg->active < 0) cfg->active = 0;
}

int config_save(const app_config *cfg, const char *ini_path)
{
    FILE *f = fopen(ini_path, "wb");
    int i;
    if (!f) return 0;

    fprintf(f, "[general]\r\n");
    if (cfg->active >= 0 && cfg->active < cfg->count)
        fprintf(f, "active=%s\r\n", cfg->providers[cfg->active].id);
    fprintf(f, "\r\n");

    for (i = 0; i < cfg->count; i++) {
        const provider_cfg *p = &cfg->providers[i];
        str enc;
        str_init(&enc);
        obfuscate(p->api_key, &enc);
        fprintf(f, "[provider.%s]\r\n", p->id);
        fprintf(f, "label=%s\r\n", p->label);
        fprintf(f, "host=%s\r\n", p->host);
        fprintf(f, "port=%d\r\n", p->port);
        fprintf(f, "path=%s\r\n", p->path);
        fprintf(f, "model=%s\r\n", p->model);
        fprintf(f, "stream=%d\r\n", p->stream);
        fprintf(f, "api_key=%s\r\n", enc.data ? enc.data : "");
        fprintf(f, "\r\n");
        str_free(&enc);
    }
    fclose(f);
    return 1;
}
