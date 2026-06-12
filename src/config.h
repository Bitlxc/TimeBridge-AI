/* config.h - app configuration: provider profiles + active selection.
 *
 * Persisted to agent.ini next to the EXE. We use our own tiny INI
 * reader/writer instead of GetPrivateProfileString so behavior is
 * identical across Win9x revisions and we control encoding.
 *
 * INI shape:
 *   [general]
 *   active=deepseek
 *
 *   [provider.deepseek]
 *   label=DeepSeek
 *   host=api.deepseek.com
 *   port=443
 *   path=/chat/completions
 *   model=deepseek-chat
 *   api_key=<obfuscated>
 *   stream=1
 */
#ifndef CONFIG_H
#define CONFIG_H

#define CFG_MAX_PROVIDERS 12
#define CFG_STR           128

typedef struct {
    char id[CFG_STR];      /* ini section suffix, e.g. "deepseek" */
    char label[CFG_STR];   /* display name */
    char host[CFG_STR];    /* TLS hostname, also SNI */
    int  port;             /* usually 443 */
    char path[CFG_STR];    /* request path */
    char model[CFG_STR];
    char api_key[CFG_STR]; /* stored obfuscated, kept plaintext in memory */
    int  stream;           /* 1 = use SSE streaming */
} provider_cfg;

typedef struct {
    provider_cfg providers[CFG_MAX_PROVIDERS];
    int          count;
    int          active;   /* index into providers, -1 if none */
} app_config;

/* Load config from ini_path. If the file is missing, populate with a
 * set of sensible built-in defaults (DeepSeek/OpenAI/Moonshot/Zhipu)
 * with empty api_key fields. Always returns a usable config. */
void config_load(app_config *cfg, const char *ini_path);

/* Persist current config. Returns 1 on success. */
int  config_save(const app_config *cfg, const char *ini_path);

/* Convenience: pointer to active provider, or NULL. */
provider_cfg *config_active(app_config *cfg);

/* Find provider index by id, or -1. */
int  config_find(const app_config *cfg, const char *id);

#endif /* CONFIG_H */
