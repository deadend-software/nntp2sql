/* Length of the valid UTF-8 sequence at s (1-4), or 0 if the bytes there are not valid UTF-8. */
static int utf8_seq_len(const unsigned char *s, size_t remaining) {
    if (s[0] < 0x80) return 1;
    if (s[0] >= 0xC2 && s[0] <= 0xDF)
        return remaining >= 2 && (s[1] & 0xC0) == 0x80 ? 2 : 0;
    if (s[0] >= 0xE0 && s[0] <= 0xEF) {
        if (remaining < 3) return 0;
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return 0;
        if (s[0] == 0xE0 && s[1] < 0xA0) return 0;  /* overlong */
        if (s[0] == 0xED && s[1] >= 0xA0) return 0; /* surrogate */
        return 3;
    }
    if (s[0] >= 0xF0 && s[0] <= 0xF4) {
        if (remaining < 4) return 0;
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 || (s[3] & 0xC0) != 0x80) return 0;
        if (s[0] == 0xF0 && s[1] < 0x90) return 0;  /* overlong */
        if (s[0] == 0xF4 && s[1] >= 0x90) return 0; /* beyond U+10FFFF */
        return 4;
    }
    return 0;
}

/* Invalid Latin-1/Windows-1252 bytes are converted to UTF-8. Valid input is borrowed. */
static const char *utf8_clean(const char *s, char **owned) {
    static const unsigned short cp1252[32] = {
        0x20AC,0x0081,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,0x02C6,0x2030,0x0160,0x2039,0x0152,0x008D,0x017D,0x008F,
        0x0090,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x02DC,0x2122,0x0161,0x203A,0x0153,0x009D,0x017E,0x0178};
    *owned = NULL;
    size_t n = strlen(s);
    size_t pos = 0;
    while (pos < n) {
        int len = utf8_seq_len((const unsigned char *)s + pos, n - pos);
        if (!len) break;
        pos += (size_t)len;
    }
    if (pos == n) return s;

    char *out = malloc(n * 3 + 1);
    if (!out) fatal(ERR_RUNTIME, "Out of memory sanitizing text");
    memcpy(out, s, pos);
    size_t o = pos;
    for (const unsigned char *p = (const unsigned char *)s + pos; *p; ) {
        size_t remaining = n - (size_t)(p - (const unsigned char *)s);
        int len = utf8_seq_len(p, remaining);
        if (len) { memcpy(out + o, p, (size_t)len); o += (size_t)len; p += len; continue; }
        unsigned cp = (*p >= 0x80 && *p <= 0x9F) ? cp1252[*p - 0x80] : *p;
        if (cp < 0x800) { out[o++] = (char)(0xC0 | (cp >> 6)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        else { out[o++] = (char)(0xE0 | (cp >> 12)); out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[o++] = (char)(0x80 | (cp & 0x3F)); }
        p++;
    }
    out[o] = '\0';
    *owned = out;
    return out;
}

/* All worker writes are serialized; return failure to the download coordinator. */
static int db_store_article(DB *db, const char *group, long long artnum, const char *subject,
                            const char *author, const char *date, const char *message_id,
                            const char *references, long long bytes, int lines) {
    /* Sanitize every text field so one bad byte cannot make the database reject the whole row. */
    char *owned[6] = {0};
    const char *clean[6] = {
        subject ? utf8_clean(subject, &owned[0]) : NULL, author ? utf8_clean(author, &owned[1]) : NULL,
        date ? utf8_clean(date, &owned[2]) : NULL, message_id ? utf8_clean(message_id, &owned[3]) : NULL,
        references ? utf8_clean(references, &owned[4]) : NULL, group ? utf8_clean(group, &owned[5]) : NULL};
    const char *values[9] = {clean[0], clean[1], clean[2], clean[3], clean[4], NULL, NULL, clean[5], NULL};
    int ok = 0;
    if (db->type == DB_SQLITE) {
        sqlite3_stmt *stmt = g_upsert ? db->sqlite_article_ins : db->sqlite_insert_article;
        if (stmt) {
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
            ok = 1;
            for (int i = 0; i < 9; ++i) {
                int rc;
                if (values[i]) {
                    rc = sqlite3_bind_text(stmt, i+1, values[i], -1, SQLITE_TRANSIENT);
                } else if (i == 6) {
                    rc = sqlite3_bind_int(stmt, i+1, lines);
                } else {
                    rc = sqlite3_bind_int64(stmt, i+1, i == 5 ? bytes : artnum);
                }
                if (rc != SQLITE_OK) ok = 0;
            }
            if (ok) ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db->sqlite) > 0;
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);
        }
        if (!ok) warnf("Article write failed for %s #%lld (use --upsert for new articles): %s", group, artnum, sqlite3_errmsg(db->sqlite));
    } else if (db->type == DB_MYSQL) {
        MYSQL_STMT *stmt = g_upsert ? db->mysql_article_ins : db->mysql_insert_article;
        if (stmt) {
            MYSQL_BIND binds[9] = {0};
            for (int i = 0; i < 9; ++i) {
                if (values[i]) {
                    binds[i].buffer_type = MYSQL_TYPE_STRING;
                    binds[i].buffer = (void *)values[i];
                    binds[i].buffer_length = (unsigned long)strlen(values[i]);
                } else if (i == 6) {
                    binds[i].buffer_type = MYSQL_TYPE_LONG;
                    binds[i].buffer = (void *)&lines;
                    binds[i].buffer_length = sizeof(int);
                } else {
                    binds[i].buffer_type = MYSQL_TYPE_LONGLONG;
                    binds[i].buffer = i == 5 ? (void *)&bytes : (void *)&artnum;
                    binds[i].buffer_length = sizeof(long long);
                }
            }
            ok = mysql_stmt_bind_param(stmt, binds) == 0 && mysql_stmt_execute(stmt) == 0;
            if (ok && !g_upsert) ok = mysql_stmt_affected_rows(stmt) > 0;
        }
        if (!ok) warnf("Article write failed for %s #%lld: %s", group, artnum, stmt ? mysql_stmt_error(stmt) : mysql_error(db->mysql));
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) {
        const char *update = "UPDATE articles SET subject=$1, author=$2, date=$3, message_id=$4, refs=$5, bytes=$6, line_count=$7 WHERE group_name=$8 AND artnum=$9";
        const char *insert = "INSERT INTO articles (subject,author,date,message_id,refs,bytes,line_count,group_name,artnum) VALUES ($1,$2,$3,$4,$5,$6,$7,$8,$9) "
                             "ON CONFLICT(group_name,artnum) DO UPDATE SET subject=excluded.subject,author=excluded.author,date=excluded.date,"
                             "message_id=excluded.message_id,refs=excluded.refs,bytes=excluded.bytes,line_count=excluded.line_count";
        char b[32], l[32], a[32];
        snprintf(b, sizeof(b), "%lld", bytes); snprintf(l, sizeof(l), "%d", lines); snprintf(a, sizeof(a), "%lld", artnum);
        values[5] = b; values[6] = l; values[8] = a;
        PGresult *r = PQexecParams((PGconn *)db->impl, g_upsert ? insert : update, 9, NULL, values, NULL, NULL, 0);
        ok = PQresultStatus(r) == PGRES_COMMAND_OK && atoll(PQcmdTuples(r)) > 0;
        if (!ok) warnf("Article write failed: %s", PQresultErrorMessage(r));
        PQclear(r);
    }
#endif
    for (int i = 0; i < 6; ++i) free(owned[i]);
    if (ok) {
        g_articles_updated++;
        g_sql_records_updated++;
    }
    return ok;
}

void db_insert_article(DB *db, const char *group, long long artnum, const char *subject,
                       const char *author, const char *date, const char *message_id,
                       const char *references, long long bytes, int lines) {
    (void)db_store_article(db, group, artnum, subject, author, date, message_id, references, bytes, lines);
}

/* NNTP commands */

/* Authenticate using AUTHINFO USER/PASS */
static int nntp_auth(Conn *c, const char *user, const char *pass) {
    char resp[BUFSZ];
    conn_sendf(c, "AUTHINFO USER %s", user);
    if (conn_readline(c, resp, sizeof(resp)) <= 0) return -1;
    int code = atoi(resp);
    if (code == 381) {
        conn_sendf(c, "AUTHINFO PASS %s", pass);
        if (conn_readline(c, resp, sizeof(resp)) <= 0) return -1;
        return atoi(resp);
    }
    return code;
}

static void nntp_capabilities(Conn *c) {
    char line[BUFSZ];
    c->cap_over = c->cap_xover = c->cap_compress = 0;
    if (conn_sendf(c, "CAPABILITIES") <= 0 || conn_readline(c, line, sizeof(line)) <= 0 || atoi(line) != 101)
        return;
    char *caps = conn_read_multiline(c);
    if (!caps) return;
    char *save = NULL;
    for (char *p = strtok_r(caps, "\n", &save); p; p = strtok_r(NULL, "\n", &save)) {
        while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
        if (strncasecmp(p, "OVER", 4) == 0 && (p[4] == '\0' || p[4] == ' ' || p[4] == '\t' || p[4] == '\r')) c->cap_over = 1;
        if (strncasecmp(p, "XOVER", 5) == 0 && (p[5] == '\0' || p[5] == ' ' || p[5] == '\t' || p[5] == '\r')) c->cap_xover = 1;
        if (strncasecmp(p, "COMPRESS", 8) == 0 && (p[8] == ' ' || p[8] == '\t')) {
            for (char *q = p + 8; *q; ++q) {
                if (strncasecmp(q, "DEFLATE", 7) == 0) { c->cap_compress = 1; break; }
            }
        }
    }
    free(caps);
    infof("NNTP capabilities: OVER=%d XOVER=%d COMPRESS/DEFLATE=%d", c->cap_over, c->cap_xover, c->cap_compress);
}

static int nntp_compress(Conn *c) {
    char line[BUFSZ];
    if (conn_sendf(c, "COMPRESS DEFLATE") <= 0 || conn_readline(c, line, sizeof(line)) <= 0 || atoi(line) != 206)
        return 0;
    size_t leftover = c->rlen > c->rpos ? c->rlen - c->rpos : 0;
    if (leftover > sizeof(c->netbuf)) return 0;
    if (leftover) memcpy(c->netbuf, c->rbuf + c->rpos, leftover);
    c->netpos = 0;
    c->netlen = leftover;
    if (inflateInit(&c->zin) != Z_OK || deflateInit(&c->zout, Z_DEFAULT_COMPRESSION) != Z_OK) return 0;
    c->zin.next_in = leftover ? c->netbuf : Z_NULL;
    c->zin.avail_in = (uInt)leftover;
    c->rpos = c->rlen = 0;
    c->compressed = 1;
    infof("NNTP DEFLATE compression enabled");
    return 1;
}

/* request STARTTLS */
static int nntp_starttls(Conn *c) {
    char resp[BUFSZ];
    conn_sendf(c, "STARTTLS");
    if (conn_readline(c, resp, sizeof(resp)) <= 0) return -1;
    return atoi(resp);
}

static int nntp_group(Conn *c, const char *group, long long *count, long long *first, long long *last) {
    char buf[BUFSZ];
    conn_sendf(c, "GROUP %s", group);
    if (conn_readline(c, buf, sizeof(buf)) <= 0) return -1;
    int code = atoi(buf);
    if (code >= 200 && code < 300) {
        /* parse: 211 <count> <first> <last> <groupname> (64-bit article numbers) */
        long long cnt = 0, f = 0, l = 0;
        sscanf(buf, "%*d %lld %lld %lld", &cnt, &f, &l);
        if (count) *count = cnt;
        if (first) *first = f;
        if (last) *last = l;
    }
    return code;
}

/* fetch XOVER for a range; returns malloc'd content with lines separated by \n */
static char *nntp_xover(Conn *c, long long first, long long last) {
    char buf[BUFSZ];
    c->last_code = 0;
    if (conn_sendf(c, c->cap_over ? "OVER %lld-%lld" : "XOVER %lld-%lld", first, last) <= 0) return NULL;
    if (conn_readline(c, buf, sizeof(buf)) <= 0) return NULL;
    size_t blen = strlen(buf);
    while (blen && (buf[blen-1] == '\r' || buf[blen-1] == '\n')) buf[--blen] = '\0';
    int code = c->last_code = atoi(buf);
    if (code != 224) {
        if (code == 423) infof("XOVER empty range %lld-%lld: %s", first, last, buf);
        else warnf("XOVER rejected: %s", buf);
        return NULL;
    }
    return conn_read_multiline_ex(c, 1);
}

/* fetch full header for article number */
static char *nntp_head(Conn *c, long long artnum) {
    char buf[BUFSZ];
    c->last_code = 0;
    if (conn_sendf(c, "HEAD %lld", artnum) <= 0) return NULL;
    if (conn_readline(c, buf, sizeof(buf)) <= 0) return NULL;
    size_t blen = strlen(buf);
    while (blen && (buf[blen-1] == '\r' || buf[blen-1] == '\n')) buf[--blen] = '\0';
    int code = c->last_code = atoi(buf);
    if (code != 221) {
        if (code == 423 || code == 430) infof("HEAD missing for %lld: %s", artnum, buf);
        else warnf("HEAD rejected for %lld: %s", artnum, buf);
        return NULL;
    }
    return conn_read_multiline(c);
}

static char *nntp_article(Conn *c, long long artnum) {
    char buf[BUFSZ];
    c->last_code = 0;
    if (conn_sendf(c, "ARTICLE %lld", artnum) <= 0) return NULL;
    if (conn_readline(c, buf, sizeof(buf)) <= 0) return NULL;
    size_t blen = strlen(buf);
    while (blen && (buf[blen-1] == '\r' || buf[blen-1] == '\n')) buf[--blen] = '\0';
    int code = c->last_code = atoi(buf);
    if (code != 220) {
        if (code == 423 || code == 430) infof("ARTICLE missing for %lld: %s", artnum, buf);
        else warnf("ARTICLE rejected for %lld: %s", artnum, buf);
        return NULL;
    }
    return conn_read_multiline(c);
}

/* parse XOVER line: fields are tab-separated. Common format:
   article-number TAB subject TAB author TAB date TAB message-id TAB references TAB bytes TAB lines TAB xref
   We'll read first 8 fields.
*/
static int parse_xover_line(const char *line, long long *artnum, char **subject, char **author, char **date,
                            char **message_id, char **references, long long *bytes, int *lines) {
    char *tmp = strdup(line);
    if (!tmp) fatal(ERR_RUNTIME, "Out of memory parsing overview");
    char *fields[8], *p = tmp;
    for (int i = 0; i < 8; ++i) {
        fields[i] = p;
        char *tab = strchr(p, '\t');
        if (tab) { *tab = '\0'; p = tab + 1; }
        else if (i < 7) { free(tmp); return 0; }
    }
    char *end = NULL;
    errno = 0;
    long long id = strtoll(fields[0], &end, 10);
    if (errno == ERANGE || !end || *end || id < 1) { free(tmp); return 0; }
    *artnum = id;
    *subject = strdup(fields[1]); *author = strdup(fields[2]); *date = strdup(fields[3]);
    *message_id = strdup(fields[4]); *references = strdup(fields[5]);
    *bytes = atoll(fields[6]); *lines = atoi(fields[7]);
    free(tmp);
    if (!*subject || !*author || !*date || !*message_id || !*references)
        fatal(ERR_RUNTIME, "Out of memory copying overview");
    return 1;
}

static void strip_field_ws(char *s) {
    if (!s) return;
    char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r')) s[--n] = '\0';
}

/* Strip header values: find "Subject: ..." lines etc., supporting RFC 5322 folded headers */
static void extract_from_headers(const char *hdrs, char **subject, char **from, char **date,
                                 char **message_id, char **references, long long *bytes, int *lines) {
    *subject = strdup("");
    *from = strdup("");
    *date = strdup("");
    *message_id = strdup("");
    *references = strdup("");
    *bytes = 0; *lines = 0;
    char *copy = strdup(hdrs);
    if (!copy) fatal(ERR_RUNTIME, "Out of memory parsing headers");
    char *save = NULL;
    char **current = NULL;
    for (char *raw = strtok_r(copy, "\n", &save); raw; raw = strtok_r(NULL, "\n", &save)) {
        if ((*raw == ' ' || *raw == '\t') && current && *current) {
            char *cont = raw;
            while (*cont == ' ' || *cont == '\t') cont++;
            size_t clen = strlen(cont);
            while (clen && (cont[clen-1] == ' ' || cont[clen-1] == '\t' || cont[clen-1] == '\r')) cont[--clen] = '\0';
            if (clen > 0) {
                size_t old_len = strlen(*current);
                char *grown = realloc(*current, old_len + clen + 2);
                if (grown) {
                    *current = grown;
                    if (old_len > 0) (*current)[old_len++] = ' ';
                    memcpy(*current + old_len, cont, clen + 1);
                }
            }
            continue;
        }
        current = NULL;
        char *line = raw;
        while (*line && isspace((unsigned char)*line)) line++;
        if (strncasecmp(line, "Subject:", 8) == 0) {
            free(*subject); *subject = strdup(line + 8); strip_field_ws(*subject); current = subject;
        } else if (strncasecmp(line, "From:", 5) == 0) {
            free(*from); *from = strdup(line + 5); strip_field_ws(*from); current = from;
        } else if (strncasecmp(line, "Date:", 5) == 0) {
            free(*date); *date = strdup(line + 5); strip_field_ws(*date); current = date;
        } else if (strncasecmp(line, "Message-ID:", 11) == 0) {
            free(*message_id); *message_id = strdup(line + 11); strip_field_ws(*message_id); current = message_id;
        } else if (strncasecmp(line, "References:", 11) == 0) {
            free(*references); *references = strdup(line + 11); strip_field_ws(*references); current = references;
        } else if (strncasecmp(line, "Lines:", 6) == 0) {
            *lines = atoi(line + 6);
        } else if (strncasecmp(line, "Bytes:", 6) == 0) {
            *bytes = atoll(line + 6);
        }
    }
    free(copy);
}

typedef struct {
    char *name;
    char *value;
} ArticleHeader;

typedef struct {
    ArticleHeader *items;
    size_t count;
} ArticleHeaders;

static void article_headers_add(ArticleHeaders *headers, const char *name, const char *value) {
    ArticleHeader *grown = realloc(headers->items, (headers->count + 1) * sizeof(*grown));
    if (!grown) fatal(ERR_RUNTIME, "Out of memory parsing article headers");
    headers->items = grown;
    headers->items[headers->count].name = strdup(name);
    headers->items[headers->count].value = strdup(value);
    if (!headers->items[headers->count].name || !headers->items[headers->count].value)
        fatal(ERR_RUNTIME, "Out of memory parsing article headers");
    headers->count++;
}

static void article_header_append(ArticleHeader *header, const char *value) {
    size_t old_len = strlen(header->value), value_len = strlen(value);
    char *grown = realloc(header->value, old_len + value_len + 2);
    if (!grown) fatal(ERR_RUNTIME, "Out of memory parsing folded article header");
    header->value = grown;
    if (old_len) header->value[old_len++] = ' ';
    memcpy(header->value + old_len, value, value_len + 1);
}

static void article_headers_parse(const char *raw, ArticleHeaders *headers) {
    char *copy = strdup(raw);
    if (!copy) fatal(ERR_RUNTIME, "Out of memory parsing article headers");
    char *save = NULL;
    ArticleHeader *current = NULL;
    for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t len = strlen(line);
        while (len && line[len - 1] == '\r') line[--len] = '\0';
        if (!len) break;
        if ((*line == ' ' || *line == '\t') && current) {
            char *value = line;
            while (*value == ' ' || *value == '\t') value++;
            size_t value_len = strlen(value);
            while (value_len && isspace((unsigned char)value[value_len - 1])) value[--value_len] = '\0';
            article_header_append(current, value);
            continue;
        }
        current = NULL;
        char *colon = strchr(line, ':');
        if (!colon || colon == line) continue;
        *colon = '\0';
        char *value = colon + 1;
        while (*value == ' ' || *value == '\t') value++;
        size_t value_len = strlen(value);
        while (value_len && isspace((unsigned char)value[value_len - 1])) value[--value_len] = '\0';
        article_headers_add(headers, line, value);
        current = &headers->items[headers->count - 1];
    }
    free(copy);
}

static const char *article_header_value(const ArticleHeaders *headers, const char *name) {
    for (size_t i = 0; i < headers->count; ++i)
        if (strcasecmp(headers->items[i].name, name) == 0) return headers->items[i].value;
    return NULL;
}

static void article_headers_free(ArticleHeaders *headers) {
    for (size_t i = 0; i < headers->count; ++i) {
        free(headers->items[i].name);
        free(headers->items[i].value);
    }
    free(headers->items);
}

static void output_text_safe(FILE *out, const char *text) {
    char *owned = NULL;
    text = utf8_clean(text, &owned);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '\n' || *p == '\t' || (*p >= 0x20 && *p != 0x7f)) {
            fputc(*p, out);
        } else {
            fprintf(out, "\\x%02X", *p);
        }
    }
    free(owned);
}

static void output_json_string(FILE *out, const char *text) {
    static const char hex[] = "0123456789abcdef";
    char *owned = NULL;
    text = utf8_clean(text, &owned);
    const unsigned char *p = (const unsigned char *)text;
    size_t len = strlen(text), i = 0;
    fputc('"', out);
    while (i < len) {
        unsigned char c = p[i];
        if (c == '"' || c == '\\') {
            fputc('\\', out);
            fputc(c, out);
            i++;
        } else if (c < 0x20) {
            fputs("\\u00", out);
            fputc(hex[c >> 4], out);
            fputc(hex[c & 0x0f], out);
            i++;
        } else if (c < 0x80) {
            fputc(c, out);
            i++;
        } else {
            int seq_len = utf8_seq_len(p + i, len - i);
            if (seq_len) {
                fwrite(p + i, 1, (size_t)seq_len, out);
                i += (size_t)seq_len;
            } else {
                fputs("\\u00", out);
                fputc(hex[c >> 4], out);
                fputc(hex[c & 0x0f], out);
                i++;
            }
        }
    }
    fputc('"', out);
    free(owned);
}

static void output_article(FILE *out, const char *host, const char *group, long long number,
                           const char *headers_raw, const char *body, int json) {
    ArticleHeaders headers = {0};
    article_headers_parse(headers_raw, &headers);
    const char *metadata_names[] = {"subject", "from", "date", "message_id", "newsgroups", "references", "bytes", "lines"};
    const char *header_names[] = {"Subject", "From", "Date", "Message-ID", "Newsgroups", "References", "Bytes", "Lines"};
    if (json) {
        fprintf(out, "{\n  \"server\": ");
        output_json_string(out, host);
        fprintf(out, ",\n  \"group\": ");
        output_json_string(out, group);
        fprintf(out, ",\n  \"article_number\": %lld,\n  \"metadata\": {", number);
        for (size_t i = 0; i < sizeof(metadata_names) / sizeof(metadata_names[0]); ++i) {
            const char *value = article_header_value(&headers, header_names[i]);
            fprintf(out, "%s\n    \"%s\": ", i ? "," : "", metadata_names[i]);
            if (value) output_json_string(out, value);
            else fputs("null", out);
        }
        fprintf(out, "\n  },\n  \"headers\": [");
        for (size_t i = 0; i < headers.count; ++i) {
            fprintf(out, "%s\n    {\"name\": ", i ? "," : "");
            output_json_string(out, headers.items[i].name);
            fputs(", \"value\": ", out);
            output_json_string(out, headers.items[i].value);
            fputc('}', out);
        }
        fprintf(out, "\n  ],\n  \"raw_headers\": ");
        output_json_string(out, headers_raw);
        fprintf(out, ",\n  \"body\": ");
        if (body) output_json_string(out, body);
        else fputs("null", out);
        fputs("\n}\n", out);
    } else {
        fprintf(out, "Server: %s\nGroup: %s\nArticle: %lld\n", host, group, number);
        for (size_t i = 0; i < sizeof(metadata_names) / sizeof(metadata_names[0]); ++i) {
            const char *value = article_header_value(&headers, header_names[i]);
            if (value) {
                fprintf(out, "%s: ", header_names[i]);
                output_text_safe(out, value);
                fputc('\n', out);
            }
        }
        fputs("\nHeaders:\n", out);
        output_text_safe(out, headers_raw);
        if (!*headers_raw || headers_raw[strlen(headers_raw) - 1] != '\n') fputc('\n', out);
        if (body) {
            fputs("\nArticle body:\n", out);
            output_text_safe(out, body);
            if (!*body || body[strlen(body) - 1] != '\n') fputc('\n', out);
        }
    }
    article_headers_free(&headers);
}

static int read_article_from_server(const char *host, const char *port, int use_ssl, int do_starttls,
                                    const char *user, const char *pass, const char *group, long long number,
                                    int include_body, const char *output_path, int json) {
    Conn c;
    conn_init(&c);
    c.sock = tcp_connect(host, port);
    if (g_stop_requested) {
        conn_cleanup(&c);
        fprintf(stdout, "Interrupted (Ctrl+C)\n");
        log_close();
        return 128 + (g_stop_signal ? (int)g_stop_signal : SIGINT);
    }
    if (c.sock < 0) fatal(ERR_NET_CONNECT, "Unable to connect to %s:%s", host, port);
    if (use_ssl) {
        ssl_init();
        c.ctx = SSL_CTX_new(TLS_client_method());
        if (!c.ctx) fatal(ERR_TLS, "SSL_CTX_new failed");
        c.ssl = SSL_new(c.ctx);
        if (!c.ssl) fatal(ERR_TLS, "SSL_new failed");
        if (!SSL_set_fd(c.ssl, c.sock)) fatal(ERR_TLS, "SSL_set_fd failed");
        if (SSL_connect(c.ssl) <= 0) { ERR_print_errors_fp(stderr); fatal(ERR_TLS, "SSL_connect failed"); }
        c.use_ssl = 1;
    }
    char line[BUFSZ];
    if (conn_readline(&c, line, sizeof(line)) <= 0) {
        if (g_stop_requested) goto interrupted;
        fatal(ERR_NNTP_GREETING, "No greeting from server");
    }
    int greeting = atoi(line);
    if (greeting < 200 || greeting >= 300) fatal(ERR_NNTP_GREETING, "Server error: %s", line);
    if (do_starttls && !use_ssl) {
        int rc = nntp_starttls(&c);
        if (g_stop_requested) goto interrupted;
        if (rc < 200 || rc >= 300) fatal(ERR_TLS, "STARTTLS failed: %d", rc);
        if (!conn_starttls(&c)) fatal(ERR_TLS, "TLS handshake failed");
    }
    if (user && pass) {
        int rc = nntp_auth(&c, user, pass);
        if (g_stop_requested) goto interrupted;
        if (rc < 200 || rc >= 300) fatal(ERR_AUTH, "AUTH failed: %d", rc);
    }
    int rc = nntp_group(&c, group, NULL, NULL, NULL);
    if (g_stop_requested) goto interrupted;
    if (rc < 200 || rc >= 300) fatal(ERR_NNTP_CMD, "GROUP %s failed: %d", group, rc);

    char *response = include_body ? nntp_article(&c, number) : nntp_head(&c, number);
    if (g_stop_requested) {
        free(response);
        goto interrupted;
    }
    if (!response) fatal(ERR_NNTP_CMD, "%s for article %lld failed: %d",
                         include_body ? "ARTICLE" : "HEAD", number, c.last_code);

    char *separator = strstr(response, "\n\n");
    size_t headers_len = separator ? (size_t)(separator - response) : strlen(response);
    /* strndup is POSIX/GNU, not part of ISO C99; keep the CLI portable. */
    char *headers = malloc(headers_len + 1);
    if (headers) {
        memcpy(headers, response, headers_len);
        headers[headers_len] = '\0';
    }
    const char *body = separator ? separator + 2 : include_body ? "" : NULL;
    if (!headers) fatal(ERR_RUNTIME, "Out of memory preparing article output");
    FILE *out = stdout;
    if (output_path) {
        out = fopen(output_path, "w");
        if (!out) fatal(ERR_RUNTIME, "Could not open output file '%s': %s", output_path, strerror(errno));
    }
    output_article(out, host, group, number, headers, body, json);
    int failed = ferror(out);
    if (output_path && fclose(out) != 0) failed = 1;
    free(headers);
    free(response);
    conn_cleanup(&c);
    if (failed) fatal(ERR_RUNTIME, "Failed writing article output%s%s",
                       output_path ? " to " : "", output_path ? output_path : "");
    log_close();
    return ERR_OK;

interrupted:
    conn_cleanup(&c);
    fprintf(stdout, "Interrupted (Ctrl+C)\n");
    log_close();
    return 128 + (g_stop_signal ? (int)g_stop_signal : SIGINT);
}

