/*
 * main.c
 *
 * Simple NNTP -> SQL dumper supporting SSL/STARTTLS, AUTH, group selection,
 * headers-only (via XOVER) or full-headers (via HEAD/ARTICLE), and backends:
 *   sqlite3, mariadb/mysql
 *
 * Build (example):
 *   gcc -o nntp2sql main.c -lssl -lcrypto -lsqlite3 -lmysqlclient
 *
 * Note: link only the DB libs you need. Adjust include/library paths as required.
 *
 * Usage:
 *   nntp2sql --host HOST [--port PORT] [--ssl] [--starttls]
 *            [--user USER --pass PASS]
 *            --db-type {sqlite|mariadb|mysql} --db-name DBNAME
 *            [--db-host HOST --db-port PORT --db-user USER --db-pass PASS]
 *            --group GROUPNAME [--headers-only] [--limit N]
 *            [--progress-width N] [--init-db]
 *            [--conf FILE] [--write-conf FILE]
 *
 * This is a compact example for demonstration. Production code should add more
 * robust error handling, retries, better SQL escaping/prepared statements,
 * and concurrency considerations.
 */

#define _POSIX_C_SOURCE 200112L
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.78beta"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <limits.h>
#include <signal.h>
#include <poll.h>
#include <sys/time.h>
#include <sys/ioctl.h>

/* Optional DB client headers */
#include <sqlite3.h>
#if defined(__has_include) && __has_include(<mysql/mysql.h>)
#include <mysql/mysql.h>  /* MariaDB/MySQL */
#else
#include <mysql.h>
#endif
#ifdef HAVE_PQ
#include <libpq-fe.h>     /* PostgreSQL */
#endif
#include <pthread.h>

#include <openssl/ssl.h>
#include <openssl/err.h>
#include <zlib.h>
#include "src/export_html.h" /* HTML export declarations */
#include "src/progress.h"

#define BUFSZ 8192

/* Simple logging */
typedef enum {
    ERR_OK = 0,
    ERR_ARGS = 2,
    ERR_CONFIG = 3,
    ERR_NET_DNS = 10,
    ERR_NET_CONNECT = 11,
    ERR_TLS = 12,
    ERR_NNTP_GREETING = 13,
    ERR_NNTP_CMD = 14,
    ERR_AUTH = 15,
    ERR_DB_CONNECT = 20,
    ERR_DB_SCHEMA = 21,
    ERR_DB_PREPARE = 22,
    ERR_RUNTIME = 30
} AppError;

static FILE *g_log = NULL;
static int g_verbose = 0;
static int g_upsert = 1; /* default enabled so skeleton/initialized DBs accept new articles */
static int g_compress = 0; /* opt-in NNTP COMPRESS DEFLATE */
static volatile sig_atomic_t g_stop_requested = 0;
static volatile sig_atomic_t g_stop_signal = 0;
static int g_read_article_mode = 0;
static ProgressMode g_progress_mode = PROGRESS_ADAPTIVE;
static _Atomic long long g_sql_records_updated = 0;
static _Atomic long long g_articles_updated = 0;
static _Atomic long long g_groups_updated = 0;
static volatile sig_atomic_t g_resize_requested = 0;

static void handle_stop_signal(int sig) {
    g_stop_requested = 1;
    g_stop_signal = sig;
}

static void handle_resize_signal(int sig) {
    (void)sig;
    g_resize_requested = 1;
}

static const char *describe_error(AppError e) {
    switch (e) {
        case ERR_OK: return "ok";
        case ERR_ARGS: return "invalid or missing arguments";
        case ERR_CONFIG: return "configuration error";
        case ERR_NET_DNS: return "DNS resolution failed";
        case ERR_NET_CONNECT: return "network connect failed";
        case ERR_TLS: return "TLS/SSL error";
        case ERR_NNTP_GREETING: return "NNTP greeting failed";
        case ERR_NNTP_CMD: return "NNTP command failed";
        case ERR_AUTH: return "authentication failed";
        case ERR_DB_CONNECT: return "database connection failed";
        case ERR_DB_SCHEMA: return "database schema creation failed";
        case ERR_DB_PREPARE: return "database prepared statement failed";
        default: return "runtime error";
    }
}

static void log_open(const char *path) {
    if (path && *path) {
        g_log = fopen(path, "a");
        if (!g_log) {
            fprintf(stderr, "Could not open log file %s: %s\n", path, strerror(errno));
        }
    }
}

static void log_close(void) {
    if (g_log) { fclose(g_log); g_log = NULL; }
}

static void log_msg(const char *level, const char *fmt, va_list ap) {
    char tbuf[64];
    time_t now = time(NULL);
    struct tm tm; localtime_r(&now, &tm);
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &tm);
    FILE *out = g_log ? g_log : stderr;
    flockfile(out);
    fprintf(out, "%s [%s] ", tbuf, level);
    vfprintf(out, fmt, ap);
    fprintf(out, "\n");
    fflush(out);
    funlockfile(out);
}

static void infof(const char *fmt, ...) {
    if (!g_verbose) return;
    va_list ap; va_start(ap, fmt); log_msg("INFO", fmt, ap); va_end(ap);
}

static void warnf(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); log_msg("WARN", fmt, ap); va_end(ap);
}

static void fatal(AppError code, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); log_msg("ERROR", fmt, ap); va_end(ap);
    fprintf(stderr, "Error (code %d): %s\n", code, describe_error(code));
    log_close();
    exit(code);
}

/* Network/SSL wrapper */

typedef struct {
    int sock;
    SSL_CTX *ctx;
    SSL *ssl;
    int use_ssl;
    int last_code;
    long long bytes_read;
    char rbuf[65536];
    size_t rpos;
    size_t rlen;
    unsigned char netbuf[65536];
    size_t netpos;
    size_t netlen;
    int compressed;
    z_stream zin;
    z_stream zout;
    unsigned char zoutbuf[65536];
    int cap_over;
    int cap_xover;
    int cap_compress;
} Conn;

static int conn_wait_readable(Conn *c, int total_timeout_ms);

static int tcp_connect(const char *host, const char *port) {
    struct addrinfo hints, *res, *rp;
    int s, fd = -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    if ((s = getaddrinfo(host, port, &hints, &res)) != 0) {
        warnf("getaddrinfo failed for %s:%s: %s", host, port, gai_strerror(s));
        return -1;
    }
    for (int retry = 0; retry < 25 && fd == -1 && !g_stop_requested; ++retry) {
        if (retry > 0) {
            struct timespec ts = {0, 5000000};
            nanosleep(&ts, NULL);
            if (g_stop_requested) break;
        }
        for (rp = res; rp != NULL && !g_stop_requested; rp = rp->ai_next) {
            fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
            if (fd == -1) continue;
            int flags = fcntl(fd, F_GETFL, 0);
            if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); fd = -1; continue; }
            int connected = connect(fd, rp->ai_addr, rp->ai_addrlen) == 0;
            if (!connected && errno == EINPROGRESS) {
                int waited = 0;
                while (waited < 10000 && !g_stop_requested) {
                    struct pollfd event = {fd, POLLOUT, 0};
                    int prc = poll(&event, 1, 50);
                    if (prc > 0) {
                        if (!(event.revents & (POLLERR | POLLHUP))) {
                            int error = 0; socklen_t size = sizeof(error);
                            connected = getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
                            if (!connected && error) errno = error;
                        }
                        break;
                    }
                    if (prc < 0 && errno != EINTR) break;
                    waited += 50;
                }
            }
            if (fcntl(fd, F_SETFL, flags) < 0) connected = 0;
            struct timeval timeout = {15, 0};
            if (connected && (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)) connected = 0;
            if (connected) break;
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd == -1) {
        if (!g_stop_requested) warnf("Unable to connect to %s:%s: %s", host, port, strerror(errno));
        return -1;
    }
    return fd;
}

static void conn_init(Conn *c) {
    memset(c, 0, sizeof(*c));
    c->sock = -1;
}

static void conn_cleanup(Conn *c) {
    if (!c) return;
    if (c->compressed) {
        inflateEnd(&c->zin);
        deflateEnd(&c->zout);
        c->compressed = 0;
    }
    if (c->ssl) {
        if (!g_stop_requested) SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
        c->ssl = NULL;
    }
    if (c->ctx) { SSL_CTX_free(c->ctx); c->ctx = NULL; }
    if (c->sock >= 0) close(c->sock);
    c->sock = -1;
    c->use_ssl = 0;
    c->last_code = 0;
    c->rpos = 0;
    c->rlen = 0;
}

static ssize_t conn_read_raw(Conn *c, void *buf, size_t len) {
    ssize_t r = c->use_ssl ? SSL_read(c->ssl, buf, (int)len) : recv(c->sock, buf, len, 0);
    if (r > 0) c->bytes_read += (long long)r;
    return r;
}

static ssize_t conn_write_raw(Conn *c, const void *buf, size_t len) {
    return c->use_ssl ? SSL_write(c->ssl, buf, (int)len) : send(c->sock, buf, len, 0);
}

static int conn_fill_compressed(Conn *c) {
    c->rpos = c->rlen = 0;
    while (c->rlen == 0) {
        if (c->zin.avail_in == 0) {
            c->netpos = c->netlen = 0;
            if (!conn_wait_readable(c, 15000)) return 0;
            ssize_t n = conn_read_raw(c, c->netbuf, sizeof(c->netbuf));
            if (n <= 0) return 0;
            c->zin.next_in = c->netbuf;
            c->zin.avail_in = (uInt)n;
        }
        c->zin.next_out = (Bytef *)c->rbuf;
        c->zin.avail_out = (uInt)sizeof(c->rbuf);
        int rc = inflate(&c->zin, Z_SYNC_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) return 0;
        c->rlen = sizeof(c->rbuf) - c->zin.avail_out;
        if (rc == Z_STREAM_END && c->rlen == 0) return 0;
    }
    return 1;
}

static int conn_wait_readable(Conn *c, int total_timeout_ms) {
    if (g_stop_requested || !c || c->sock < 0) return 0;
    if (c->rpos < c->rlen) return 1;
    if (c->use_ssl && c->ssl && SSL_pending(c->ssl) > 0) return 1;
    int waited = 0;
    while (waited < total_timeout_ms) {
        if (g_stop_requested) return 0;
        struct pollfd pfd = { c->sock, POLLIN, 0 };
        int rc = poll(&pfd, 1, 50);
        if (rc > 0) return 1;
        if (rc < 0) {
            if (errno == EINTR) {
                if (g_stop_requested) return 0;
                continue;
            }
            return 0;
        }
        waited += 50;
    }
    return 0;
}

/* read one line (CRLF terminated) into buf (null-terminated) using 64 KB read buffer */
static ssize_t conn_readline(Conn *c, char *buf, size_t bufsz) {
    if (bufsz == 0) return -1;
    size_t pos = 0;
    while (pos + 1 < bufsz) {
        if (g_stop_requested) return -1;
        if (c->rpos >= c->rlen) {
            c->rpos = c->rlen = 0;
            if (!conn_wait_readable(c, 15000)) return -1;
            if (c->compressed) {
                if (!conn_fill_compressed(c)) return -1;
            } else {
                ssize_t r = conn_read_raw(c, c->rbuf, sizeof(c->rbuf));
                if (r <= 0) return -1;
                c->rlen = (size_t)r;
            }
        }
        size_t avail = c->rlen - c->rpos;
        size_t room = bufsz - 1 - pos;
        size_t look = avail < room ? avail : room;
        char *nl = memchr(c->rbuf + c->rpos, '\n', look);
        if (nl) {
            size_t chunk = (size_t)(nl - (c->rbuf + c->rpos)) + 1;
            memcpy(buf + pos, c->rbuf + c->rpos, chunk);
            c->rpos += chunk;
            pos += chunk;
            break;
        } else {
            memcpy(buf + pos, c->rbuf + c->rpos, look);
            c->rpos += look;
            pos += look;
        }
    }
    buf[pos] = '\0';
    if (pos < 2 || buf[pos-2] != '\r' || buf[pos-1] != '\n') return -1;
    return (ssize_t)pos;
}

/* read multiline dot-terminated response; caller must free returned char*; lines are '\n' separated */
static char *conn_read_multiline_ex(Conn *c, int allow_partial_on_stop) {
    size_t cap = 8192, len = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    out[0] = '\0';
    char line[BUFSZ];
    while (1) {
        if (conn_readline(c, line, sizeof(line)) <= 0) {
            if (g_stop_requested && allow_partial_on_stop && len > 0) return out;
            free(out);
            return NULL;
        }
        /* strip CRLF */
        size_t l = strlen(line);
        while (l && (line[l-1] == '\r' || line[l-1] == '\n')) line[--l] = '\0';
        if (strcmp(line, ".") == 0) break;
        /* handle transparent dot-stuffing */
        if (line[0] == '.' ) { memmove(line, line+1, strlen(line)); --l; }
        size_t need = len + l + 2;
        if (need > cap) {
            cap = need * 2;
            char *grown = realloc(out, cap);
            if (!grown) { free(out); return NULL; }
            out = grown;
        }
        memcpy(out + len, line, l);
        len += l;
        out[len++] = '\n';
        out[len] = '\0';
    }
    return out;
}

static char *conn_read_multiline(Conn *c) {
    return conn_read_multiline_ex(c, 0);
}

static ssize_t conn_sendf(Conn *c, const char *fmt, ...) {
    char buf[BUFSZ];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t len = strlen(buf);
    /* ensure CRLF at end */
    if (len < 2 || buf[len-2] != '\r' || buf[len-1] != '\n') {
        if (len + 2 >= sizeof(buf)) return -1;
        buf[len++] = '\r'; buf[len++] = '\n'; buf[len] = '\0';
    }
    if (!c->compressed) {
        size_t sent = 0;
        while (sent < len) {
            ssize_t n = conn_write_raw(c, buf + sent, len - sent);
            if (n < 0 && !c->use_ssl && errno == EINTR) continue;
            if (n <= 0) return -1;
            sent += (size_t)n;
        }
        return (ssize_t)sent;
    }
    c->zout.next_in = (Bytef *)buf;
    c->zout.avail_in = (uInt)len;
    do {
        c->zout.next_out = c->zoutbuf;
        c->zout.avail_out = (uInt)sizeof(c->zoutbuf);
        int rc = deflate(&c->zout, Z_SYNC_FLUSH);
        if (rc != Z_OK) return -1;
        size_t produced = sizeof(c->zoutbuf) - c->zout.avail_out;
        size_t sent = 0;
        while (sent < produced) {
            ssize_t n = conn_write_raw(c, c->zoutbuf + sent, produced - sent);
            if (n < 0 && !c->use_ssl && errno == EINTR) continue;
            if (n <= 0) return -1;
            sent += (size_t)n;
        }
    } while (c->zout.avail_in > 0);
    return (ssize_t)len;
}

/* initialize SSL for client */
static void ssl_init(void) {
    SSL_library_init();
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();
}

/* start tls on existing conn */
static int conn_starttls(Conn *c) {
    if (c->use_ssl) return 1;
    c->rpos = 0;
    c->rlen = 0;
    ssl_init();
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (!c->ctx) return 0;
    c->ssl = SSL_new(c->ctx);
    if (!c->ssl) return 0;
    if (!SSL_set_fd(c->ssl, c->sock)) return 0;
    if (SSL_connect(c->ssl) <= 0) {
        ERR_print_errors_fp(stderr);
        return 0;
    }
    c->use_ssl = 1;
    return 1;
}

