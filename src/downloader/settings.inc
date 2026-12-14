typedef struct {
    void (*callback)(const char *, const char *, void *);
    void *userdata;
    int rows;
} SettingForward;

static void db_forward_setting(const char *key, const char *value, void *userdata) {
    SettingForward *forward = userdata;
    forward->rows++;
    forward->callback(key, value, forward->userdata);
}

static void db_each_setting_table(DB *db, const char *table,
                                  void (*cb)(const char *, const char *, void *), void *ud) {
    if (db->type == DB_SQLITE && db->sqlite) {
        sqlite3_stmt *st = NULL;
        char sql[320];
        snprintf(sql, sizeof(sql), "SELECT key, value FROM \"%s\"", table);
        if (sqlite3_prepare_v2(db->sqlite, sql, -1, &st, NULL) == SQLITE_OK) {
            while (sqlite3_step(st) == SQLITE_ROW) {
                const char *k = (const char *)sqlite3_column_text(st, 0), *v = (const char *)sqlite3_column_text(st, 1);
                if (k && v) cb(k, v, ud);
            }
            sqlite3_finalize(st);
        }
    } else if (db->type == DB_MYSQL && db->mysql) {
        MYSQL_RES *res = NULL;
        char sql[320];
        snprintf(sql, sizeof(sql), "SELECT `key`, `value` FROM `%s`", table);
        if (!mysql_query(db->mysql, sql) && (res = mysql_store_result(db->mysql))) {
            MYSQL_ROW row;
            while ((row = mysql_fetch_row(res))) if (row[0] && row[1]) cb(row[0], row[1], ud);
            mysql_free_result(res);
        }
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES && db->impl) {
        char sql[320];
        snprintf(sql, sizeof(sql), "SELECT key, value FROM \"%s\"", table);
        PGresult *r = PQexec((PGconn *)db->impl, sql);
        if (PQresultStatus(r) == PGRES_TUPLES_OK)
            for (int i = 0; i < PQntuples(r); ++i) cb(PQgetvalue(r, i, 0), PQgetvalue(r, i, 1), ud);
        PQclear(r);
    }
#endif
}

/* A read-only article lookup can read legacy settings without migrating or changing the database. */
static void db_each_setting(DB *db, void (*cb)(const char *, const char *, void *), void *ud) {
    SettingForward forward = {cb, ud, 0};
    db_each_setting_table(db, g_settings_table, db_forward_setting, &forward);
    if (g_read_article_mode && !forward.rows && strcmp(g_settings_table, "settings") != 0)
        db_each_setting_table(db, "settings", cb, ud);
}

static void count_any_setting(const char *k, const char *v, void *ud) { (void)k; (void)v; ++*(int *)ud; }

/* Databases made by earlier versions keep their options in a table simply called "settings". The first time a
 * database is opened with the per-database table still empty, those rows are copied across (the old table is left
 * untouched). */
static void db_migrate_legacy_settings(DB *db) {
    if (!strcmp(g_settings_table, "settings")) return;
    int rows = 0;
    db_each_setting(db, count_any_setting, &rows);
    if (rows) return;
    char sql[512];
    int copied = 0;
    if (db->type == DB_SQLITE && db->sqlite) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->sqlite, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='settings'", -1, &st, NULL) == SQLITE_OK) {
            if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) > 0) {
                snprintf(sql, sizeof(sql), "INSERT OR IGNORE INTO \"%s\" (key, value) SELECT key, value FROM settings", g_settings_table);
                copied = sqlite3_exec(db->sqlite, sql, NULL, NULL, NULL) == SQLITE_OK ? sqlite3_changes(db->sqlite) : 0;
            }
            sqlite3_finalize(st);
        }
    } else if (db->type == DB_MYSQL && db->mysql) {
        snprintf(sql, sizeof(sql), "INSERT IGNORE INTO `%s` (`key`, `value`) SELECT `key`, `value` FROM `settings`", g_settings_table);
        if (!mysql_query(db->mysql, sql)) copied = (int)mysql_affected_rows(db->mysql); /* fails quietly when there is no old table */
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES && db->impl) {
        snprintf(sql, sizeof(sql), "INSERT INTO \"%s\" (key, value) SELECT key, value FROM settings ON CONFLICT DO NOTHING", g_settings_table);
        PGresult *r = PQexec((PGconn *)db->impl, sql);
        if (PQresultStatus(r) == PGRES_COMMAND_OK) copied = atoi(PQcmdTuples(r));
        PQclear(r);
    }
#endif
    if (copied > 0) infof("Copied %d settings from the old 'settings' table into '%s'", copied, g_settings_table);
}

typedef struct {
    const char **host, **port, **user, **pass, **group;
    int *use_ssl, *do_starttls, *headers_only, *threads, *retries, *progress_width;
    ProgressMode *progress_mode;
    long long *limit;
    int has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls, has_cli_group, has_cli_headers_only,
        has_cli_threads, has_cli_retries, has_cli_limit, has_cli_progress_width, has_cli_progress_mode;
} StoredDefaults;

static void apply_stored_default(const char *k, const char *v, void *ud) {
    StoredDefaults *d = ud;
    if (!d->has_cli_host && strcmp(k, "host") == 0 && *v) *d->host = strdup(v);
    else if (!d->has_cli_port && strcmp(k, "port") == 0 && *v) *d->port = strdup(v);
    else if (!d->has_cli_ssl && strcmp(k, "ssl") == 0) *d->use_ssl = atoi(v) ? 1 : 0;
    else if (!d->has_cli_starttls && strcmp(k, "starttls") == 0) *d->do_starttls = atoi(v) ? 1 : 0;
    /* Credentials only fill gaps: anything given on the command line or in a config file wins. */
    else if (strcmp(k, "user") == 0 && *v && !*d->user) *d->user = strdup(v);
    else if (strcmp(k, "pass") == 0 && *v && !*d->pass) *d->pass = strdup(v);
    else if (!d->has_cli_group && strcmp(k, "group") == 0 && *v) *d->group = strdup(v);
    else if (!d->has_cli_headers_only && strcmp(k, "headers_only") == 0) *d->headers_only = atoi(v) ? 1 : 0;
    else if (!d->has_cli_threads && strcmp(k, "threads") == 0 && atoi(v) >= 1 && atoi(v) <= 64) *d->threads = atoi(v);
    else if (!d->has_cli_retries && strcmp(k, "retries") == 0 && atoi(v) >= 0 && atoi(v) <= 10) *d->retries = atoi(v);
    else if (!d->has_cli_limit && strcmp(k, "limit") == 0 && atoll(v) >= 0) *d->limit = atoll(v);
    else if (!d->has_cli_progress_width && strcmp(k, "progress_width") == 0 && atoi(v) >= 5 && atoi(v) <= 200) *d->progress_width = atoi(v);
    else if (!d->has_cli_progress_mode && strcmp(k, "progress_mode") == 0)
        (void)progress_mode_parse(v, d->progress_mode);
}

static void db_load_skeleton_defaults(DB *db, const char **host, const char **port, int *use_ssl, int *do_starttls,
                                      const char **user, const char **pass,
                                      const char **group, int *headers_only, int *threads, int *retries,
                                      long long *limit, int *progress_width, ProgressMode *progress_mode,
                                      int has_cli_host, int has_cli_port, int has_cli_ssl, int has_cli_starttls,
                                      int has_cli_group, int has_cli_headers_only, int has_cli_threads,
                                      int has_cli_retries, int has_cli_limit, int has_cli_progress_width,
                                      int has_cli_progress_mode) {
    StoredDefaults d = {host, port, user, pass, group, use_ssl, do_starttls, headers_only, threads, retries,
                        progress_width, progress_mode, limit, has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls,
                        has_cli_group, has_cli_headers_only, has_cli_threads, has_cli_retries, has_cli_limit,
                        has_cli_progress_width, has_cli_progress_mode};
    db_each_setting(db, apply_stored_default, &d);
}

static int str_differs(const char *a, const char *b) { return strcmp(a ? a : "", b ? b : "") != 0; }

/* --confirm-db-defaults: show what the database's stored settings would change, ask, and apply them only
 * on a yes. Returns 1 if they were applied. Never blocks a non-interactive run: with no terminal on stdin
 * the stored defaults are skipped. */
static void count_host_setting(const char *k, const char *v, void *ud) { (void)v; if (strcmp(k, "host") == 0) ++*(int *)ud; }

static void print_stored_setting(const char *k, const char *v, void *ud) {
    int secret = strcmp(k, "pass") == 0 || strcmp(k, "db_pass") == 0;
    printf("  %-16s %s\n", k, secret && *v ? "********" : v);
    ++*(int *)ud;
}

static int db_load_defaults_confirmed(DB *db, const char *db_name, int ask, int explicit_read,
                                      const char **host, const char **port, int *use_ssl,
                                      int *do_starttls, const char **user, const char **pass, const char **group,
                                      int *headers_only, int *threads, int *retries, long long *limit, int *progress_width,
                                      ProgressMode *progress_mode,
                                      int has_cli_host, int has_cli_port, int has_cli_ssl, int has_cli_starttls,
                                      int has_cli_group, int has_cli_headers_only, int has_cli_threads,
                                      int has_cli_retries, int has_cli_limit, int has_cli_progress_width,
                                      int has_cli_progress_mode) {
    if (explicit_read) {
        int stored = 0;
        db_each_setting(db, count_host_setting, &stored);
        if (!stored) fatal(ERR_CONFIG, "--load-config-db: database '%s' has no stored settings in '%s' (create them with --save-config-db)", db_name, g_settings_table);
        printf("Settings stored in table '%s' of database '%s':\n", g_settings_table, db_name);
        int shown = 0;
        db_each_setting(db, print_stored_setting, &shown);
        printf("%d settings stored.\n", shown);
        if (explicit_read == 2) return 0; /* read-only request: nothing to apply */
        printf("\n");
    }
    /* Dry run on copies: command-line options (has_cli_*) and anything already set are respected, exactly as a real load would. */
    const char *h = *host, *po = *port, *u = *user, *pw = *pass, *g = *group;
    int ssl = *use_ssl, st = *do_starttls, ho = *headers_only, th = *threads, re = *retries, pwid = *progress_width;
    ProgressMode pm = *progress_mode;
    long long lim = *limit;
    db_load_skeleton_defaults(db, &h, &po, &ssl, &st, &u, &pw, &g, &ho, &th, &re, &lim, &pwid, &pm,
                              has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls, has_cli_group,
                              has_cli_headers_only, has_cli_threads, has_cli_retries, has_cli_limit,
                              has_cli_progress_width, has_cli_progress_mode);
    int changes = 0;
    char cur[160], now[160];
#define SHOW(label, differs, curfmt, curarg, nowfmt, nowarg) \
    if (differs) { \
        if (!changes++) printf("The database '%s' has stored defaults that would change this run:\n", db_name); \
        snprintf(cur, sizeof(cur), curfmt, curarg); snprintf(now, sizeof(now), nowfmt, nowarg); \
        printf("  %-16s %-28s (currently: %s)\n", label, now, cur); }
    SHOW("host", str_differs(h, *host), "%s", *host ? *host : "not set", "%s", h ? h : "not set")
    SHOW("port", str_differs(po, *port), "%s", *port ? *port : "default", "%s", po ? po : "default")
    SHOW("ssl", ssl != *use_ssl, "%s", *use_ssl ? "on" : "off", "%s", ssl ? "on" : "off")
    SHOW("starttls", st != *do_starttls, "%s", *do_starttls ? "on" : "off", "%s", st ? "on" : "off")
    SHOW("user", str_differs(u, *user), "%s", *user ? *user : "not set", "%s", u ? u : "not set")
    SHOW("pass", str_differs(pw, *pass), "%s", *pass ? "********" : "not set", "%s", pw ? "********" : "not set")
    SHOW("group", str_differs(g, *group), "%s", *group ? *group : "not set", "%s", g ? g : "not set")
    SHOW("headers_only", ho != *headers_only, "%d", *headers_only, "%d", ho)
    SHOW("threads", th != *threads, "%d", *threads, "%d", th)
    SHOW("retries", re != *retries, "%d", *retries, "%d", re)
    SHOW("limit", lim != *limit, "%lld", *limit, "%lld", lim)
    SHOW("progress_width", pwid != *progress_width, "%d", *progress_width, "%d", pwid)
    SHOW("progress_mode", pm != *progress_mode, "%s", progress_mode_name(*progress_mode),
         "%s", progress_mode_name(pm))
#undef SHOW
    if (!changes) {
        printf("The database '%s' has no stored defaults that differ from this run's settings.\n", db_name);
        return 0;
    }
    if (ask && !isatty(STDIN_FILENO)) {
        printf("Not applying them: stdin is not a terminal, so they cannot be confirmed.\n");
        return 0;
    }
    if (ask) {
        printf("Use these stored defaults? [y/N] ");
        fflush(stdout);
        char answer[16] = "";
        if (!fgets(answer, sizeof(answer), stdin) || g_stop_requested) { printf("\nNot applying them.\n"); return 0; }
        if (answer[0] != 'y' && answer[0] != 'Y') { printf("Not applying them; continuing with this run's settings.\n"); return 0; }
    }
    db_load_skeleton_defaults(db, host, port, use_ssl, do_starttls, user, pass, group, headers_only, threads, retries, limit,
                              progress_width, progress_mode, has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls,
                              has_cli_group, has_cli_headers_only, has_cli_threads, has_cli_retries, has_cli_limit,
                              has_cli_progress_width, has_cli_progress_mode);
    printf("Applied the stored defaults.\n");
    return 1;
}

/* Highest article number already stored for a group (0 if none), for --resume. */
static long long db_max_artnum(DB *db, const char *group) {
    long long max_num = 0;
    if (db->type == DB_SQLITE && db->sqlite) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->sqlite, "SELECT MAX(artnum) FROM articles WHERE group_name = ?", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, group, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st) == SQLITE_ROW) max_num = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    } else if (db->type == DB_MYSQL && db->mysql) {
        char esc[1024], sql[1280];
        mysql_real_escape_string(db->mysql, esc, group, (unsigned long)strlen(group));
        snprintf(sql, sizeof(sql), "SELECT MAX(`artnum`) FROM `articles` WHERE `group_name`='%s'", esc);
        MYSQL_RES *res = NULL;
        if (!mysql_query(db->mysql, sql) && (res = mysql_store_result(db->mysql))) {
            MYSQL_ROW row = mysql_fetch_row(res);
            if (row && row[0]) max_num = atoll(row[0]);
            mysql_free_result(res);
        }
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES && db->impl) {
        const char *params[1] = {group};
        PGresult *r = PQexecParams((PGconn *)db->impl, "SELECT MAX(artnum) FROM articles WHERE group_name = $1",
                                   1, NULL, params, NULL, NULL, 0);
        if (PQresultStatus(r) == PGRES_TUPLES_OK && PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) max_num = atoll(PQgetvalue(r, 0, 0));
        PQclear(r);
    }
#endif
    return max_num;
}

/* --save-config: store the connection/download configuration in the database's settings table so it
 * travels with the data. isotope-viewer reads these keys. The NNTP password is stored in plain text. */
static void db_save_config(DB *db, const char *host, const char *port, int use_ssl, int do_starttls,
                           const char *user, const char *pass, const char *group, int headers_only,
                           int threads, int retries, long long limit, int progress_width,
                           ProgressMode progress_mode) {
    char buf[64];
    db_set_setting(db, "schema_version", "1");
    db_set_setting(db, "host", host && *host ? host : "localhost");
    db_set_setting(db, "port", port && *port ? port : (use_ssl ? "563" : "119"));
    snprintf(buf, sizeof(buf), "%d", use_ssl ? 1 : 0); db_set_setting(db, "ssl", buf);
    snprintf(buf, sizeof(buf), "%d", do_starttls ? 1 : 0); db_set_setting(db, "starttls", buf);
    db_set_setting(db, "user", user ? user : "");
    db_set_setting(db, "pass", pass ? pass : "");
    db_set_setting(db, "group", group ? group : "");
    snprintf(buf, sizeof(buf), "%d", headers_only ? 1 : 0); db_set_setting(db, "headers_only", buf);
    snprintf(buf, sizeof(buf), "%d", threads); db_set_setting(db, "threads", buf);
    snprintf(buf, sizeof(buf), "%d", retries); db_set_setting(db, "retries", buf);
    snprintf(buf, sizeof(buf), "%lld", limit); db_set_setting(db, "limit", buf);
    snprintf(buf, sizeof(buf), "%d", progress_width); db_set_setting(db, "progress_width", buf);
    db_set_setting(db, "progress_mode", progress_mode_name(progress_mode));
}

