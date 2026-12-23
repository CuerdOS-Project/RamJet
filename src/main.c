/*
 * RamJet - Rice clone in C
 * Copyright (c) 2026 - Ported from Rust by Alecaishere/CuerdOS Dev. Team
 */
#include "ramjet.h"
#include "log.h"
#include "parse.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/*
 * SIGINT, SIGTERM and SIGHUP stay blocked and are collected with
 * sigtimedwait() between scans. A signal that arrives during a scan remains
 * pending, so it is never lost or delayed by a whole interval.
 */
static int block_signals(sigset_t *set) {
    sigemptyset(set);
    sigaddset(set, SIGINT);
    sigaddset(set, SIGTERM);
    sigaddset(set, SIGHUP);
    return sigprocmask(SIG_BLOCK, set, NULL);
}

/* Waits one scan interval. Returns the signal received, 0 if the interval
 * elapsed, -1 on error. */
static int wait_interval(const sigset_t *set, double seconds) {
    struct timespec ts;
    int sig;

    ts.tv_sec = (time_t)seconds;
    ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1e9);
    sig = sigtimedwait(set, NULL, &ts);
    if (sig >= 0) return sig;
    return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

void config_defaults(RamjetConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->config_dir, sizeof(cfg->config_dir), "%s", "/etc/ananicy.d");
    snprintf(cfg->conf_file, sizeof(cfg->conf_file), "%s", "/etc/ananicy.conf");
    cfg->check_freq = 5.0;
    cfg->cache_ttl = 60.0;
    cfg->type_load = 1;
    cfg->rule_load = 1;
    cfg->apply_nice = 1;
    cfg->apply_ionice = 1;
    cfg->apply_oom_score_adj = 1;
    cfg->log_applied_rule = 0;
    cfg->loglevel = RJ_LOG_INFO;
    cfg->dry_run = 0;
}

static int parse_bool(const char *v, int *out) {
    if (!v) return -1;
    if (!strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcasecmp(v, "1")) {
        *out = 1;
        return 0;
    }
    if (!strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off") || !strcasecmp(v, "0")) {
        *out = 0;
        return 0;
    }
    return -1;
}

static int parse_loglevel(const char *v, int *out) {
    if (!v) return -1;
    if (!strcasecmp(v, "trace") || !strcasecmp(v, "debug")) { *out = RJ_LOG_DEBUG; return 0; }
    if (!strcasecmp(v, "info"))  { *out = RJ_LOG_INFO;  return 0; }
    if (!strcasecmp(v, "warn") || !strcasecmp(v, "warning")) { *out = RJ_LOG_WARN; return 0; }
    if (!strcasecmp(v, "error") || !strcasecmp(v, "critical")) { *out = RJ_LOG_ERROR; return 0; }
    return -1;
}

/* Finite number in [0, 86400]; rejects empty input, trailing junk and NaN. */
static int parse_seconds(const char *s, double *out) {
    char *end = NULL;
    double d = strtod(s, &end);
    if (end == s || *end != '\0' || !(d >= 0.0 && d <= 86400.0)) return -1;
    *out = d;
    return 0;
}

static void apply_conf_key(RamjetConfig *cfg, const char *key, const char *value) {
    const struct { const char *key; int *field; } flags[] = {
        { "type_load",           &cfg->type_load },
        { "rule_load",           &cfg->rule_load },
        { "apply_nice",          &cfg->apply_nice },
        { "apply_ionice",        &cfg->apply_ionice },
        { "apply_oom_score_adj", &cfg->apply_oom_score_adj },
        { "log_applied_rule",    &cfg->log_applied_rule },
    };
    int level;
    double d;

    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
        if (strcmp(key, flags[i].key) != 0) continue;
        if (parse_bool(value, flags[i].field) != 0)
            rj_log(RJ_LOG_WARN, "invalid boolean '%s' for %s ignored", value, key);
        return;
    }

    if (!strcmp(key, "check_freq")) {
        if (parse_seconds(value, &d) == 0 && d >= 0.01) cfg->check_freq = d;
        else rj_log(RJ_LOG_WARN, "invalid check_freq '%s' ignored", value);
    } else if (!strcmp(key, "loglevel")) {
        if (parse_loglevel(value, &level) == 0) cfg->loglevel = level;
        else rj_log(RJ_LOG_WARN, "invalid loglevel '%s' ignored", value);
    } else if (!strcmp(key, "apply_latnice") || !strcmp(key, "apply_sched")) {
        /* recognized for compatibility with Ananicy configs, not supported */
        rj_log(RJ_LOG_DEBUG, "config key '%s' is not supported and is ignored", key);
    }
}

int config_load(RamjetConfig *cfg) {
    FILE *fp;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    int applied = 0;
    char key[128], value[512];

    fp = fopen(cfg->conf_file, "r");
    if (!fp) return -1; /* errno says why; the defaults apply */
    while ((len = getline(&line, &cap, fp)) != -1) {
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (parse_kv_line(line, key, sizeof(key), value, sizeof(value)) == 1) {
            apply_conf_key(cfg, key, value);
            applied++;
        }
    }
    free(line);
    fclose(fp);
    return applied;
}

/* Command line overrides. Kept apart from RamjetConfig so they can be put
 * back on top of ananicy.conf at startup and again on every SIGHUP. */
typedef struct {
    const char *config_dir;   /* NULL: not given */
    const char *conf_file;    /* NULL: not given */
    double check_freq;        /* < 0: not given */
    double cache_ttl;         /* < 0: not given */
    int loglevel;             /* < 0: not given */
    int dry_run;
} CliOptions;

static void build_config(RamjetConfig *cfg, const CliOptions *cli) {
    config_defaults(cfg);
    /* Set the level first so it also filters warnings about the file itself. */
    rj_set_loglevel(cli->loglevel >= 0 ? cli->loglevel : cfg->loglevel);

    if (cli->conf_file)
        snprintf(cfg->conf_file, sizeof(cfg->conf_file), "%s", cli->conf_file);
    if (config_load(cfg) < 0 && (cli->conf_file || errno != ENOENT))
        rj_log(RJ_LOG_WARN, "cannot read %s: %s", cfg->conf_file, strerror(errno));

    if (cli->config_dir)
        snprintf(cfg->config_dir, sizeof(cfg->config_dir), "%s", cli->config_dir);
    if (cli->check_freq >= 0) cfg->check_freq = cli->check_freq;
    if (cli->cache_ttl >= 0) cfg->cache_ttl = cli->cache_ttl;
    if (cli->loglevel >= 0) cfg->loglevel = cli->loglevel;
    cfg->dry_run = cli->dry_run;
    rj_set_loglevel(cfg->loglevel);
}

/* ------------------------------------------------------------------ */
/* Loading (startup + SIGHUP)                                          */
/* ------------------------------------------------------------------ */

typedef struct {
    const ProcTypeMap *types;
    int missing;
} TypeCheckCtx;

static void check_rule_type_cb(const Rule *r, void *user_data) {
    TypeCheckCtx *c = user_data;
    if (r->proc_type_name[0] && !proc_type_map_get(c->types, r->proc_type_name)) {
        rj_log(RJ_LOG_WARN, "rule '%s' references undefined type '%s'",
               r->name, r->proc_type_name);
        c->missing++;
    }
}

static void load_all(ProcTypeMap *types, RuleMap *rules, const RamjetConfig *cfg) {
    TypeCheckCtx check = { NULL, 0 };

    if (cfg->type_load) {
        if (build_types(types, cfg->config_dir) != 0)
            rj_log(RJ_LOG_WARN, "failed to load some types");
        rj_log(RJ_LOG_INFO, "%d types loaded", proc_type_map_count(types));
    } else {
        proc_type_map_init(types);
    }

    if (cfg->rule_load) {
        if (build_rules(rules, cfg->config_dir) != 0)
            rj_log(RJ_LOG_WARN, "failed to load some rules");
        rj_log(RJ_LOG_INFO, "%d rules loaded", rule_map_count(rules));
    } else {
        rule_map_init(rules);
    }

    check.types = types;
    rule_map_foreach(rules, check_rule_type_cb, &check);
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void usage(FILE *out) {
    fprintf(out,
        "ramjet %s - process priority daemon (CuerdOS)\n\n"
        "Usage: ramjet [OPTIONS]\n\n"
        "Options:\n"
        "  -c DIR      rules/types directory (default: /etc/ananicy.d)\n"
        "  -f FILE     key=value config file (default: /etc/ananicy.conf)\n"
        "  -t SECONDS  scan interval (default: 5, range 0.01..86400)\n"
        "  -T SECONDS  cache TTL, 0 disables the cache (default: 60)\n"
        "  -l LEVEL    log level: debug, info, warn, error (default: info)\n"
        "  -n          dry run: log what would be applied, change nothing\n"
        "  -d          shortcut for -l debug\n"
        "  -V          print version and exit\n"
        "  -h          show this help and exit\n\n"
        "Signals:\n"
        "  SIGINT/SIGTERM  stop\n"
        "  SIGHUP          reload ananicy.conf, rules and types\n",
        RAMJET_VERSION);
}

int main(int argc, char **argv) {
    RamjetConfig cfg;
    ProcTypeMap types;
    RuleMap rules;
    ProcCache cache;
    CliOptions cli = { NULL, NULL, -1.0, -1.0, -1, 0 };
    static char log_buffer[BUFSIZ];
    sigset_t signals;
    int opt, status = 0;

    /* One write(2) per log line instead of one per fragment. */
    setvbuf(stderr, log_buffer, _IOLBF, sizeof(log_buffer));

    while ((opt = getopt(argc, argv, "c:f:t:T:l:ndVh")) != -1) {
        switch (opt) {
            case 'c':
                cli.config_dir = optarg;
                break;
            case 'f':
                cli.conf_file = optarg;
                break;
            case 't':
                if (parse_seconds(optarg, &cli.check_freq) != 0 || cli.check_freq < 0.01) {
                    fprintf(stderr, "ramjet: invalid interval '%s'\n", optarg);
                    return 1;
                }
                break;
            case 'T':
                if (parse_seconds(optarg, &cli.cache_ttl) != 0) {
                    fprintf(stderr, "ramjet: invalid cache TTL '%s'\n", optarg);
                    return 1;
                }
                break;
            case 'l':
                if (parse_loglevel(optarg, &cli.loglevel) != 0) {
                    fprintf(stderr, "ramjet: invalid log level '%s'\n", optarg);
                    return 1;
                }
                break;
            case 'n':
                cli.dry_run = 1;
                break;
            case 'd':
                cli.loglevel = RJ_LOG_DEBUG;
                break;
            case 'V':
                printf("ramjet %s\n", RAMJET_VERSION);
                return 0;
            case 'h':
                usage(stdout);
                return 0;
            default:
                usage(stderr);
                return 1;
        }
    }

    if (block_signals(&signals) != 0) {
        rj_log(RJ_LOG_ERROR, "failed to block signals: %s", strerror(errno));
        return 1;
    }
    build_config(&cfg, &cli);

    rj_log(RJ_LOG_INFO, "ramjet %s starting (config dir: %s, interval %.3gs, cache TTL %gs)",
           RAMJET_VERSION, cfg.config_dir, cfg.check_freq, cfg.cache_ttl);
    if (cfg.dry_run)
        rj_log(RJ_LOG_INFO, "dry-run mode: no changes will be applied");

    load_all(&types, &rules, &cfg);
    proc_cache_init(&cache);

    for (;;) {
        /* Each distinct failure is already warned once; the per-scan total
         * would repeat forever, so it is debug only. */
        int errors = apply_all_rules(&rules, &types, &cfg, &cache);
        if (errors > 0)
            rj_log(RJ_LOG_DEBUG, "%d errors during rule application", errors);

        int sig = wait_interval(&signals, cfg.check_freq);
        if (sig == SIGINT || sig == SIGTERM) break;
        if (sig < 0) {
            rj_log(RJ_LOG_ERROR, "sigtimedwait failed: %s", strerror(errno));
            status = 1;
            break;
        }
        if (sig == SIGHUP) {
            rj_log(RJ_LOG_INFO, "SIGHUP received, reloading configuration");
            rule_map_free(&rules);
            proc_type_map_free(&types);
            build_config(&cfg, &cli);
            load_all(&types, &rules, &cfg);
            proc_cache_reset(&cache);
        }
    }

    rule_map_free(&rules);
    proc_type_map_free(&types);
    proc_cache_free(&cache);
    rj_log(RJ_LOG_INFO, "shutting down");
    return status;
}
