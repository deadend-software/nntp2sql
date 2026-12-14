#define _POSIX_C_SOURCE 200809L
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <curses.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define HOST_CAP 256
#define VALUE_CAP 512
#define STATUS_CAP 256

enum {
    FIELD_HOST,
    FIELD_PORT,
    FIELD_SECURITY,
    FIELD_NNTP_USER,
    FIELD_NNTP_PASS,
    FIELD_DB_TYPE,
    FIELD_DB_NAME,
    FIELD_DB_HOST,
    FIELD_DB_PORT,
    FIELD_DB_USER,
    FIELD_DB_PASS,
    FIELD_GROUP,
    FIELD_MODE,
    FIELD_LIMIT,
    FIELD_THREADS,
    FIELD_RETRIES,
    FIELD_PROGRESS_WIDTH,
    FIELD_PROGRESS_MODE,
    FIELD_COUNT
};

enum { THEME_AUTO, THEME_DARK, THEME_LIGHT };

typedef struct {
    char host[HOST_CAP];
    char port[16];
    int security;
    char user[HOST_CAP];
    char pass[VALUE_CAP];
    char db_type[16];
    char db_name[PATH_MAX];
    char db_host[HOST_CAP];
    char db_port[16];
    char db_user[HOST_CAP];
    char db_pass[VALUE_CAP];
    char group[VALUE_CAP];
    int headers_only;
    long long limit;
    int threads;
    int retries;
    int progress_width;
    char progress_mode[16];
} Config;

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_stop_signal = SIGINT;
static int g_theme = THEME_AUTO;
static int g_use_colors = 0;
static int g_has_colors = 0;

static const char *const field_names[FIELD_COUNT] = {
    "NNTP server", "NNTP port", "Security", "NNTP username", "NNTP password",
    "Database engine", "Database name / SQLite path", "Database host", "Database port",
    "Database username", "Database password", "Newsgroup", "Fetch mode",
    "Article limit (0 = all)", "Worker connections", "Retries", "Progress width", "Progress mode"
};

static void stop_handler(int sig) {
    g_stop = 1;
    g_stop_signal = sig;
}

static void set_status(char *status, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, STATUS_CAP, fmt, ap);
    va_end(ap);
}

static void config_defaults(Config *c) {
    memset(c, 0, sizeof(*c));
    snprintf(c->port, sizeof(c->port), "119");
    snprintf(c->db_type, sizeof(c->db_type), "sqlite");
    snprintf(c->db_name, sizeof(c->db_name), "nntp2sql.db");
    snprintf(c->db_host, sizeof(c->db_host), "localhost");
    c->headers_only = 1;
    c->threads = 16;
    c->retries = 3;
    c->progress_width = 24;
    snprintf(c->progress_mode, sizeof(c->progress_mode), "adaptive");
}

static void trim(char *s) {
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}

static int copy_value(char *dst, size_t cap, const char *value) {
    size_t n = strlen(value);
    if (n >= cap) return 0;
    memcpy(dst, value, n + 1);
    return 1;
}

static int parse_integer(const char *text, long long min, long long max, long long *out) {
    char *end = NULL;
    errno = 0;
    long long value = strtoll(text, &end, 10);
    if (errno || end == text || *end || value < min || value > max) return 0;
    *out = value;
    return 1;
}

static int apply_config_value(Config *c, const char *key, const char *value) {
    long long number;
    if (!strcasecmp(key, "host")) return copy_value(c->host, sizeof(c->host), value);
    if (!strcasecmp(key, "port")) return copy_value(c->port, sizeof(c->port), value);
    if (!strcasecmp(key, "user")) return copy_value(c->user, sizeof(c->user), value);
    if (!strcasecmp(key, "pass")) return copy_value(c->pass, sizeof(c->pass), value);
    if (!strcasecmp(key, "db_type") || !strcasecmp(key, "db-type"))
        return copy_value(c->db_type, sizeof(c->db_type), value);
    if (!strcasecmp(key, "db_name") || !strcasecmp(key, "db-name"))
        return copy_value(c->db_name, sizeof(c->db_name), value);
    if (!strcasecmp(key, "db_host") || !strcasecmp(key, "db-host"))
        return copy_value(c->db_host, sizeof(c->db_host), value);
    if (!strcasecmp(key, "db_port") || !strcasecmp(key, "db-port"))
        return copy_value(c->db_port, sizeof(c->db_port), value);
    if (!strcasecmp(key, "db_user") || !strcasecmp(key, "db-user"))
        return copy_value(c->db_user, sizeof(c->db_user), value);
    if (!strcasecmp(key, "db_pass") || !strcasecmp(key, "db-pass"))
        return copy_value(c->db_pass, sizeof(c->db_pass), value);
    if (!strcasecmp(key, "group")) return copy_value(c->group, sizeof(c->group), value);
    if (!strcasecmp(key, "ssl")) {
        if (!parse_integer(value, 0, 1, &number)) return 0;
        if (number) c->security = 1;
        else if (c->security == 1) c->security = 0;
        return 1;
    }
    if (!strcasecmp(key, "starttls")) {
        if (!parse_integer(value, 0, 1, &number)) return 0;
        if (number) c->security = 2;
        else if (c->security == 2) c->security = 0;
        return 1;
    }
    if (!strcasecmp(key, "headers_only") || !strcasecmp(key, "headers-only")) {
        if (!parse_integer(value, 0, 1, &number)) return 0;
        c->headers_only = (int)number;
        return 1;
    }
    if (!strcasecmp(key, "limit") || !strcasecmp(key, "articles") || !strcasecmp(key, "count")) {
        if (!parse_integer(value, 0, LLONG_MAX, &number)) return 0;
        c->limit = number;
        return 1;
    }
    if (!strcasecmp(key, "threads")) {
        if (!parse_integer(value, 1, 64, &number)) return 0;
        c->threads = (int)number;
        return 1;
    }
    if (!strcasecmp(key, "retries")) {
        if (!parse_integer(value, 0, 10, &number)) return 0;
        c->retries = (int)number;
        return 1;
    }
    if (!strcasecmp(key, "progress_width") || !strcasecmp(key, "progress-width")) {
        if (!parse_integer(value, 5, 200, &number)) return 0;
        c->progress_width = (int)number;
        return 1;
    }
    if (!strcasecmp(key, "progress_mode") || !strcasecmp(key, "progress-mode")) {
        if (strcmp(value, "adaptive") && strcmp(value, "compact") &&
            strcmp(value, "detailed") && strcmp(value, "off")) return 0;
        return copy_value(c->progress_mode, sizeof(c->progress_mode), value);
    }
    return 0;
}

static int load_config(const char *path, Config *config, char *error, size_t error_cap) {
    error[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(error, error_cap, "Cannot read %s: %s", path, strerror(errno));
        return 0;
    }
    Config loaded;
    config_defaults(&loaded);
    char line[4096];
    int line_number = 0, port_seen = 0;
    while (fgets(line, sizeof(line), f)) {
        line_number++;
        if (!strchr(line, '\n') && !feof(f)) {
            snprintf(error, error_cap, "Config line %d is too long", line_number);
            fclose(f);
            return 0;
        }
        trim(line);
        if (!*line || *line == '#' || *line == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) {
            snprintf(error, error_cap, "Config line %d has no '='", line_number);
            fclose(f);
            return 0;
        }
        *eq = '\0';
        char *key = line;
        char *value = eq + 1;
        trim(key);
        trim(value);
        if (!*key || !apply_config_value(&loaded, key, value)) {
            snprintf(error, error_cap, "Invalid value on config line %d", line_number);
            fclose(f);
            return 0;
        }
        if (!strcasecmp(key, "port")) port_seen = 1;
    }
    if (ferror(f)) {
        int read_error = errno;
        fclose(f);
        errno = read_error;
        snprintf(error, error_cap, "Cannot read %s: %s", path, strerror(errno));
        return 0;
    }
    if (fclose(f) != 0) {
        snprintf(error, error_cap, "Cannot close %s: %s", path, strerror(errno));
        return 0;
    }
    if (!port_seen && loaded.security == 1) snprintf(loaded.port, sizeof(loaded.port), "563");
    *config = loaded;
    return 1;
}

static void write_optional(FILE *f, const char *key, const char *value) {
    if (value && *value) fprintf(f, "%s=%s\n", key, value);
}

static int make_parent_directories(const char *path) {
    if (!path || !*path) {
        errno = EINVAL;
        return 0;
    }
    char *copy = strdup(path);
    if (!copy) return 0;
    for (char *p = copy + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        if (mkdir(copy, 0700) != 0 && errno != EEXIST) {
            free(copy);
            return 0;
        }
        *p = '/';
    }
    free(copy);
    return 1;
}

static int save_config(const char *path, const Config *c, char *error, size_t error_cap) {
    error[0] = '\0';
    if (!make_parent_directories(path)) {
        snprintf(error, error_cap, "Cannot create config directory: %s", strerror(errno));
        return 0;
    }
    size_t n = strlen(path) + sizeof(".tmp.XXXXXX");
    char *temporary = malloc(n);
    if (!temporary) {
        snprintf(error, error_cap, "Out of memory saving config");
        return 0;
    }
    snprintf(temporary, n, "%s.tmp.XXXXXX", path);
    int fd = mkstemp(temporary);
    if (fd < 0) {
        snprintf(error, error_cap, "Cannot create config: %s", strerror(errno));
        free(temporary);
        return 0;
    }
    int ok = fchmod(fd, 0600) == 0;
    FILE *f = ok ? fdopen(fd, "w") : NULL;
    if (!f) {
        close(fd);
        snprintf(error, error_cap, "Cannot open config for writing: %s", strerror(errno));
        unlink(temporary);
        free(temporary);
        return 0;
    }
    fprintf(f, "# nntp2sql configuration managed by tetra\n");
    write_optional(f, "host", c->host);
    write_optional(f, "port", c->port);
    fprintf(f, "ssl=%d\nstarttls=%d\n", c->security == 1, c->security == 2);
    write_optional(f, "user", c->user);
    write_optional(f, "pass", c->pass);
    write_optional(f, "db_type", c->db_type);
    write_optional(f, "db_name", c->db_name);
    write_optional(f, "db_host", c->db_host);
    write_optional(f, "db_port", c->db_port);
    write_optional(f, "db_user", c->db_user);
    write_optional(f, "db_pass", c->db_pass);
    write_optional(f, "group", c->group);
    fprintf(f, "headers_only=%d\nlimit=%lld\nprogress_width=%d\nprogress_mode=%s\nthreads=%d\nretries=%d\n",
            c->headers_only, c->limit, c->progress_width, c->progress_mode, c->threads, c->retries);
    ok = ok && fflush(f) == 0 && fsync(fd) == 0;
    if (fclose(f) != 0) ok = 0;
    if (ok && rename(temporary, path) != 0) {
        snprintf(error, error_cap, "Cannot replace config: %s", strerror(errno));
        ok = 0;
    }
    if (!ok) {
        if (!error[0]) snprintf(error, error_cap, "Cannot write config: %s", strerror(errno));
        unlink(temporary);
    }
    free(temporary);
    return ok;
}

static char *default_config_path(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[PATH_MAX];
    if (xdg && *xdg) {
        if (snprintf(path, sizeof(path), "%s/nntp2sql/nntp2sql.conf", xdg) >= (int)sizeof(path)) return NULL;
    } else if (home && *home) {
        if (snprintf(path, sizeof(path), "%s/.config/nntp2sql/nntp2sql.conf", home) >= (int)sizeof(path)) return NULL;
    } else {
        return NULL;
    }
    return strdup(path);
}

