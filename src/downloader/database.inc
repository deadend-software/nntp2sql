/* DB abstraction: using declarations from src/db.h via export_html */

/* Iteration helpers for article queries by group */
static sqlite3_stmt *sqlite_q_stmt = NULL;
int db_query_articles_begin(DB *db, const char *group_name){
    if (db->type == DB_SQLITE){
        const char *sql = "SELECT artnum, subject, author, date FROM articles WHERE group_name = ? ORDER BY artnum";
        if (sqlite_q_stmt) { sqlite3_finalize(sqlite_q_stmt); sqlite_q_stmt = NULL; }
        if (sqlite3_prepare_v2(db->sqlite, sql, -1, &sqlite_q_stmt, NULL) != SQLITE_OK) return 0;
        if (sqlite3_bind_text(sqlite_q_stmt, 1, group_name, -1, SQLITE_TRANSIENT) != SQLITE_OK) return 0;
        return 1;
    } else if (db->type == DB_MYSQL){
        /* Use simple query; caller will fetch using mysql_use_result */
        char esc[512]; mysql_real_escape_string(db->mysql, esc, group_name, (unsigned long)strlen(group_name));
        char q[1024]; snprintf(q, sizeof(q), "SELECT artnum, subject, author, date FROM articles WHERE group_name='%s' ORDER BY artnum", esc);
        if (mysql_query(db->mysql, q)) { warnf("mysql query failed: %s", mysql_error(db->mysql)); return 0; }
        return 1;
    }
    return 0;
}

int db_query_articles_next(DB *db, DBRow *out){
    if (db->type == DB_SQLITE){
        int rc = sqlite3_step(sqlite_q_stmt);
        if (rc != SQLITE_ROW) return 0;
        out->artnum = sqlite3_column_int64(sqlite_q_stmt, 0);
        out->subject = (const char*)sqlite3_column_text(sqlite_q_stmt, 1);
        out->author  = (const char*)sqlite3_column_text(sqlite_q_stmt, 2);
        out->date    = (const char*)sqlite3_column_text(sqlite_q_stmt, 3);
        return 1;
    } else if (db->type == DB_MYSQL){
        static MYSQL_RES *res = NULL; static MYSQL_ROW row;
        static int initialized = 0;
        if (!initialized){ res = mysql_store_result(db->mysql); initialized = 1; }
        if (!res) return 0;
        row = mysql_fetch_row(res);
        if (!row) return 0;
        out->artnum = row[0] ? atoll(row[0]) : 0;
        out->subject = row[1]; out->author = row[2]; out->date = row[3];
        return 1;
    }
    return 0;
}

void db_query_articles_end(DB *db){
    if (db->type == DB_SQLITE){
        if (sqlite_q_stmt) { sqlite3_finalize(sqlite_q_stmt); sqlite_q_stmt = NULL; }
    } else if (db->type == DB_MYSQL){
        MYSQL_RES *res = mysql_store_result(db->mysql); /* ensure drained */
        if (res) mysql_free_result(res);
    }
}

void db_close(DB *db) {
    if (!db) return;
    if (db->type == DB_SQLITE) {
        if (db->sqlite_insert_article) sqlite3_finalize(db->sqlite_insert_article);
        if (db->sqlite_insert_group) sqlite3_finalize(db->sqlite_insert_group);
        if (db->sqlite_article_ins) sqlite3_finalize(db->sqlite_article_ins);
        if (db->sqlite_group_ins) sqlite3_finalize(db->sqlite_group_ins);
        if (db->sqlite) sqlite3_wal_checkpoint_v2(db->sqlite, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
    } else if (db->type == DB_MYSQL) {
        if (db->mysql_insert_article) mysql_stmt_close(db->mysql_insert_article);
        if (db->mysql_article_ins) mysql_stmt_close(db->mysql_article_ins);
    }
    if (db->sqlite) sqlite3_close(db->sqlite);
    if (db->mysql) mysql_close(db->mysql);
    /* no postgres */
    memset(db, 0, sizeof(*db));
}

/* Settings live in a table named after the database: news0 -> news0_settings. For SQLite the name comes from
 * the file (data/news.db -> news_settings). Only letters, digits and '_' survive, so the name is always safe to
 * put in a statement. The old shared table called "settings" is still read, and copied over on first use. */
static char g_settings_table[96] = "settings";
static void set_settings_table(const char *db_name, int is_file) {
    char stem[64] = "";
    const char *base = db_name ? db_name : "";
    if (is_file) {
        const char *slash = strrchr(base, '/');
        if (slash) base = slash + 1;
    }
    size_t n = 0;
    for (const char *p = base; *p && n < sizeof(stem) - 1; ++p) {
        if (is_file && *p == '.' && p > base && strchr(p + 1, '.') == NULL) break; /* drop the file extension */
        stem[n++] = (isalnum((unsigned char)*p) || *p == '_') ? *p : '_';
    }
    stem[n] = '\0';
    if (!*stem) snprintf(stem, sizeof(stem), "nntp2sql");
    snprintf(g_settings_table, sizeof(g_settings_table), "%s_settings", stem);
}

static void db_exec(DB *db, const char *sql) {
    if (db->type == DB_SQLITE) {
        char *err = NULL;
        if (sqlite3_exec(db->sqlite, sql, NULL, NULL, &err) != SQLITE_OK) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s", err ? err : sqlite3_errmsg(db->sqlite));
            if (err) sqlite3_free(err);
            fatal(ERR_DB_SCHEMA, "sqlite schema error: %s", msg);
        }
    } else if (db->type == DB_MYSQL) {
        if (mysql_query(db->mysql, sql)) {
            fatal(ERR_DB_SCHEMA, "mysql schema error: %s", mysql_error(db->mysql));
        }
    }
}

/* Basic escaping for SQL insertion; for production use prepared statements. */
char *db_escape(DB *db, const char *s) {
    if (!s) return strdup("");
    if (db->type == DB_SQLITE) {
        /* simple safe allocator: replace single quote with two single quotes */
        size_t n = strlen(s);
        size_t cap = n * 2 + 3;
        char *out = malloc(cap);
        char *p = out;
        *p++ = '\'';
        for (; *s; s++) {
            if (*s == '\'') { *p++ = '\''; *p++ = '\''; }
            else *p++ = *s;
        }
        *p++ = '\'';
        *p++ = '\0';
        return out;
    } else if (db->type == DB_MYSQL) {
        unsigned long len = (unsigned long)strlen(s);
        char *buf = malloc(len*2 + 3);
        mysql_real_escape_string(db->mysql, buf, s, len);
        /* wrap in quotes */
        char *out = malloc(strlen(buf) + 3);
        sprintf(out, "'%s'", buf);
        free(buf);
        return out;
    }
    return strdup("''");
}

/* Create tables */
void db_init_schema(DB *db) {
    /* Note: MySQL reserves GROUPS, REFERENCES, LINES. Avoid reserved words: use article_count, refs, line_count. Quote MySQL identifiers. */
    if (db->type == DB_SQLITE) {
        sqlite3_busy_timeout(db->sqlite, 10000);
        sqlite3_exec(db->sqlite, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-65536;", NULL, NULL, NULL);
        db_exec(db,
            "CREATE TABLE IF NOT EXISTS groups ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "name TEXT UNIQUE NOT NULL DEFAULT '', "
            "article_count INTEGER NOT NULL DEFAULT 0, "
            "first INTEGER NOT NULL DEFAULT 0, "
            "last INTEGER NOT NULL DEFAULT 0);"
        );
        db_exec(db,
            "CREATE TABLE IF NOT EXISTS articles ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "artnum INTEGER NOT NULL DEFAULT 0, "
            "subject TEXT NOT NULL DEFAULT '', "
            "author TEXT NOT NULL DEFAULT '', "
            "date TEXT NOT NULL DEFAULT '', "
            "message_id TEXT NOT NULL DEFAULT '', "
            "refs TEXT NOT NULL DEFAULT '', "
            "bytes INTEGER NOT NULL DEFAULT 0, "
            "line_count INTEGER NOT NULL DEFAULT 0, "
            "group_name TEXT NOT NULL DEFAULT '');"
        );
        db_exec(db,
            "CREATE UNIQUE INDEX IF NOT EXISTS idx_articles_group_artnum ON articles(group_name, artnum);"
        );
        db_exec(db,
            "CREATE INDEX IF NOT EXISTS idx_articles_subject ON articles(subject);"
        );
        db_exec(db,
            "CREATE INDEX IF NOT EXISTS idx_articles_author ON articles(author);"
        );
        db_exec(db,
            "CREATE INDEX IF NOT EXISTS idx_articles_message_id ON articles(message_id);"
        );
        {
            char sql[320];
            snprintf(sql, sizeof(sql), "CREATE TABLE IF NOT EXISTS \"%s\" (key TEXT PRIMARY KEY NOT NULL DEFAULT '', value TEXT NOT NULL DEFAULT '');", g_settings_table);
            db_exec(db, sql);
        }
        if (db->sqlite_insert_article) { sqlite3_finalize(db->sqlite_insert_article); db->sqlite_insert_article = NULL; }
        if (db->sqlite_article_ins) { sqlite3_finalize(db->sqlite_article_ins); db->sqlite_article_ins = NULL; }
        if (db->sqlite_insert_group) { sqlite3_finalize(db->sqlite_insert_group); db->sqlite_insert_group = NULL; }
        if (db->sqlite_group_ins) { sqlite3_finalize(db->sqlite_group_ins); db->sqlite_group_ins = NULL; }
        if (sqlite3_prepare_v2(db->sqlite,
            "UPDATE articles SET subject=?, author=?, date=?, message_id=?, refs=?, bytes=?, line_count=? WHERE group_name=? AND artnum=?",
            -1, &db->sqlite_insert_article, NULL) != SQLITE_OK) {
            fatal(ERR_DB_PREPARE, "sqlite prepare article-update failed: %s", sqlite3_errmsg(db->sqlite));
        }
        if (sqlite3_prepare_v2(db->sqlite,
            "INSERT INTO articles (subject,author,date,message_id,refs,bytes,line_count,group_name,artnum) VALUES (?,?,?,?,?,?,?,?,?) "
            "ON CONFLICT(group_name,artnum) DO UPDATE SET subject=excluded.subject,author=excluded.author,date=excluded.date,"
            "message_id=excluded.message_id,refs=excluded.refs,bytes=excluded.bytes,line_count=excluded.line_count",
            -1, &db->sqlite_article_ins, NULL) != SQLITE_OK) {
            fatal(ERR_DB_PREPARE, "sqlite prepare article-insert failed: %s", sqlite3_errmsg(db->sqlite));
        }
        if (sqlite3_prepare_v2(db->sqlite,
            "UPDATE groups SET article_count=?, first=?, last=? WHERE name=?",
            -1, &db->sqlite_insert_group, NULL) != SQLITE_OK) {
            fatal(ERR_DB_PREPARE, "sqlite prepare group-update failed: %s", sqlite3_errmsg(db->sqlite));
        }
        if (sqlite3_prepare_v2(db->sqlite,
            "INSERT INTO groups (name, article_count, first, last) VALUES (?,?,?,?)",
            -1, &db->sqlite_group_ins, NULL) != SQLITE_OK) {
            fatal(ERR_DB_PREPARE, "sqlite prepare group-insert failed: %s", sqlite3_errmsg(db->sqlite));
        }
    } else if (db->type == DB_MYSQL) {
        if (mysql_query(db->mysql,
            "CREATE TABLE IF NOT EXISTS `groups` ("
            "id INT AUTO_INCREMENT PRIMARY KEY, "
            "name VARCHAR(255) UNIQUE NOT NULL DEFAULT '', "
            "article_count BIGINT NOT NULL DEFAULT 0, "
            "first BIGINT NOT NULL DEFAULT 0, "
            "last BIGINT NOT NULL DEFAULT 0) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;")) {
            fatal(ERR_DB_SCHEMA, "mysql schema error (groups): %s", mysql_error(db->mysql));
        }
        /* include unique key and search indexes in table create for fresh databases */
        if (mysql_query(db->mysql,
            "CREATE TABLE IF NOT EXISTS `articles` ("
            "id BIGINT AUTO_INCREMENT PRIMARY KEY, "
            "`artnum` BIGINT NOT NULL DEFAULT 0, "
            "`subject` TEXT, "
            "`author` TEXT, "
            "`date` TEXT, "
            "`message_id` TEXT, "
            "`refs` TEXT, "
            "`bytes` BIGINT NOT NULL DEFAULT 0, "
            "`line_count` INT NOT NULL DEFAULT 0, "
            "`group_name` VARCHAR(255) NOT NULL DEFAULT '', "
            "UNIQUE KEY `idx_articles_group_artnum` (`group_name`,`artnum`), "
            "KEY `idx_articles_subject` (`subject`(191)), "
            "KEY `idx_articles_author` (`author`(191)), "
            "KEY `idx_articles_message_id` (`message_id`(191))) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;")) {
            fatal(ERR_DB_SCHEMA, "mysql schema error (articles): %s", mysql_error(db->mysql));
        }
        char settings_sql[320];
        snprintf(settings_sql, sizeof(settings_sql), "CREATE TABLE IF NOT EXISTS `%s` (`key` VARCHAR(191) PRIMARY KEY NOT NULL DEFAULT '', `value` TEXT) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;", g_settings_table);
        if (mysql_query(db->mysql, settings_sql)) {
            fatal(ERR_DB_SCHEMA, "mysql schema error (settings): %s", mysql_error(db->mysql));
        }
        /* for existing tables, ensure 64-bit BIGINT columns and unique key */
        (void)mysql_query(db->mysql, "ALTER TABLE `groups` MODIFY `article_count` BIGINT NOT NULL DEFAULT 0, MODIFY `first` BIGINT NOT NULL DEFAULT 0, MODIFY `last` BIGINT NOT NULL DEFAULT 0;");
        (void)mysql_query(db->mysql, "ALTER TABLE `articles` MODIFY `id` BIGINT AUTO_INCREMENT, MODIFY `artnum` BIGINT NOT NULL DEFAULT 0, MODIFY `bytes` BIGINT NOT NULL DEFAULT 0;");
        if (mysql_query(db->mysql, "ALTER TABLE `articles` ADD UNIQUE KEY `idx_articles_group_artnum` (`group_name`,`artnum`);")) {
            /* duplicate key name or existing index -> non-fatal */
            const char *err = mysql_error(db->mysql);
            if (mysql_errno(db->mysql) == 1062)
                warnf("Duplicate articles exist, so the unique index could not be created; run with --remove-duplicates to clean them up");
            else if (err && *err) {
                infof("mysql index add note: %s", err);
            }
        }
        if (db->mysql_insert_article) { mysql_stmt_close(db->mysql_insert_article); db->mysql_insert_article = NULL; }
        if (db->mysql_article_ins) { mysql_stmt_close(db->mysql_article_ins); db->mysql_article_ins = NULL; }
        db->mysql_insert_article = mysql_stmt_init(db->mysql);
        if (!db->mysql_insert_article) fatal(ERR_DB_PREPARE, "mysql_stmt_init failed for article");
        const char *art_sql = "UPDATE `articles` SET `subject`=?, `author`=?, `date`=?, `message_id`=?, `refs`=?, `bytes`=?, `line_count`=? WHERE `group_name`=? AND `artnum`=?";
        if (mysql_stmt_prepare(db->mysql_insert_article, art_sql, (unsigned long)strlen(art_sql))) {
            fatal(ERR_DB_PREPARE, "mysql prepare article-update failed: %s", mysql_error(db->mysql));
        }
        db->mysql_article_ins = mysql_stmt_init(db->mysql);
        if (!db->mysql_article_ins) fatal(ERR_DB_PREPARE, "mysql_stmt_init failed for article-insert");
        const char *art_ins = "INSERT INTO `articles` (`subject`,`author`,`date`,`message_id`,`refs`,`bytes`,`line_count`,`group_name`,`artnum`) VALUES (?,?,?,?,?,?,?,?,?) "
                              "ON DUPLICATE KEY UPDATE subject=VALUES(subject),author=VALUES(author),date=VALUES(date),message_id=VALUES(message_id),refs=VALUES(refs),bytes=VALUES(bytes),line_count=VALUES(line_count)";
        if (mysql_stmt_prepare(db->mysql_article_ins, art_ins, (unsigned long)strlen(art_ins))) {
            fatal(ERR_DB_PREPARE, "mysql prepare article-insert failed: %s", mysql_error(db->mysql));
        }
        /* MySQL group upsert uses quoted table/columns */
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) {
        PGconn *pgc = (PGconn*)db->impl;
        if (!pgc) fatal(ERR_DB_CONNECT, "postgres connection handle is NULL");
        PGresult *r;
        r = PQexec(pgc, "CREATE TABLE IF NOT EXISTS groups (id SERIAL PRIMARY KEY, name TEXT UNIQUE NOT NULL DEFAULT '', article_count BIGINT NOT NULL DEFAULT 0, first BIGINT NOT NULL DEFAULT 0, last BIGINT NOT NULL DEFAULT 0);");
        if (PQresultStatus(r) != PGRES_COMMAND_OK) { char m[256]; snprintf(m, sizeof(m), "%s", PQerrorMessage(pgc)); PQclear(r); fatal(ERR_DB_SCHEMA, "postgres schema error (groups): %s", m); }
        PQclear(r);
        r = PQexec(pgc, "CREATE TABLE IF NOT EXISTS articles (id BIGSERIAL PRIMARY KEY, artnum BIGINT NOT NULL DEFAULT 0, subject TEXT NOT NULL DEFAULT '', author TEXT NOT NULL DEFAULT '', date TEXT NOT NULL DEFAULT '', message_id TEXT NOT NULL DEFAULT '', refs TEXT NOT NULL DEFAULT '', bytes BIGINT NOT NULL DEFAULT 0, line_count INT NOT NULL DEFAULT 0, group_name TEXT NOT NULL DEFAULT '');");
        if (PQresultStatus(r) != PGRES_COMMAND_OK) { char m[256]; snprintf(m, sizeof(m), "%s", PQerrorMessage(pgc)); PQclear(r); fatal(ERR_DB_SCHEMA, "postgres schema error (articles): %s", m); }
        PQclear(r);
        r = PQexec(pgc, "CREATE UNIQUE INDEX IF NOT EXISTS idx_articles_group_artnum ON articles(group_name, artnum);");
        if (PQresultStatus(r) != PGRES_COMMAND_OK) { char m[256]; snprintf(m, sizeof(m), "%s", PQerrorMessage(pgc)); PQclear(r); fatal(ERR_DB_SCHEMA, "postgres schema error (index): %s", m); }
        PQclear(r);
        r = PQexec(pgc, "CREATE INDEX IF NOT EXISTS idx_articles_subject ON articles(subject);"); PQclear(r);
        r = PQexec(pgc, "CREATE INDEX IF NOT EXISTS idx_articles_author ON articles(author);"); PQclear(r);
        r = PQexec(pgc, "CREATE INDEX IF NOT EXISTS idx_articles_message_id ON articles(message_id);"); PQclear(r);
        char settings_sql[320];
        snprintf(settings_sql, sizeof(settings_sql), "CREATE TABLE IF NOT EXISTS \"%s\" (key TEXT PRIMARY KEY NOT NULL DEFAULT '', value TEXT NOT NULL DEFAULT '');", g_settings_table);
        r = PQexec(pgc, settings_sql);
        if (PQresultStatus(r) != PGRES_COMMAND_OK) { char m[256]; snprintf(m, sizeof(m), "%s", PQerrorMessage(pgc)); PQclear(r); fatal(ERR_DB_SCHEMA, "postgres schema error (settings): %s", m); }
        PQclear(r);
    }
#endif
}

/* Insert group info */
void db_insert_group(DB *db, const char *name, long long count, long long first, long long last) {
    if (!name || !*name) return;
    int updated = 0;
    if (db->type == DB_SQLITE && db->sqlite_insert_group) {
        if (sqlite3_bind_int64(db->sqlite_insert_group, 1, count) != SQLITE_OK ||
            sqlite3_bind_int64(db->sqlite_insert_group, 2, first) != SQLITE_OK ||
            sqlite3_bind_int64(db->sqlite_insert_group, 3, last) != SQLITE_OK ||
            sqlite3_bind_text(db->sqlite_insert_group, 4, name, -1, SQLITE_TRANSIENT) != SQLITE_OK) {
            warnf("sqlite bind group-update failed: %s", sqlite3_errmsg(db->sqlite));
            sqlite3_reset(db->sqlite_insert_group); sqlite3_clear_bindings(db->sqlite_insert_group); return;
        }
        if (sqlite3_step(db->sqlite_insert_group) != SQLITE_DONE) {
            warnf("sqlite group update step failed: %s", sqlite3_errmsg(db->sqlite));
        }
        int ch = sqlite3_changes(db->sqlite);
        sqlite3_reset(db->sqlite_insert_group); sqlite3_clear_bindings(db->sqlite_insert_group);
        if (ch > 0) {
            updated = 1;
        } else {
            if (g_upsert && db->sqlite_group_ins) {
                if (sqlite3_bind_text(db->sqlite_group_ins, 1, name, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
                    sqlite3_bind_int64(db->sqlite_group_ins, 2, count) != SQLITE_OK ||
                    sqlite3_bind_int64(db->sqlite_group_ins, 3, first) != SQLITE_OK ||
                    sqlite3_bind_int64(db->sqlite_group_ins, 4, last) != SQLITE_OK) {
                    warnf("sqlite bind group-insert failed: %s", sqlite3_errmsg(db->sqlite));
                    sqlite3_reset(db->sqlite_group_ins); sqlite3_clear_bindings(db->sqlite_group_ins);
                } else {
                    if (sqlite3_step(db->sqlite_group_ins) != SQLITE_DONE) {
                        warnf("sqlite group insert step failed: %s", sqlite3_errmsg(db->sqlite));
                    } else if (sqlite3_changes(db->sqlite) > 0) {
                        updated = 1;
                    }
                    sqlite3_reset(db->sqlite_group_ins); sqlite3_clear_bindings(db->sqlite_group_ins);
                    infof("group inserted: %s", name);
                }
            } else {
                warnf("group not found for update: %s", name);
            }
        }
        if (updated) { g_groups_updated++; g_sql_records_updated++; }
        return;
    }
    if (db->type == DB_MYSQL) {
        char esc_name[512];
        mysql_real_escape_string(db->mysql, esc_name, name, (unsigned long)strlen(name));
        char sql[1024];
        snprintf(sql, sizeof(sql), "UPDATE `groups` SET article_count=%lld, first=%lld, last=%lld WHERE name='%s'", count, first, last, esc_name);
        if (mysql_query(db->mysql, sql)) {
            warnf("mysql group update error: %s", mysql_error(db->mysql));
        }
        my_ulonglong ch = mysql_affected_rows(db->mysql);
        if (ch > 0) {
            updated = 1;
        } else {
            if (g_upsert) {
                snprintf(sql, sizeof(sql), "INSERT INTO `groups` (name,article_count,first,last) VALUES ('%s',%lld,%lld,%lld) ON DUPLICATE KEY UPDATE article_count=VALUES(article_count),first=VALUES(first),last=VALUES(last)", esc_name, count, first, last);
                if (mysql_query(db->mysql, sql)) {
                    warnf("mysql group insert error: %s", mysql_error(db->mysql));
                } else {
                    updated = 1;
                    infof("group inserted: %s", name);
                }
            } else {
                warnf("group not found for update: %s", name);
            }
        }
        if (updated) { g_groups_updated++; g_sql_records_updated++; }
        return;
    }
    #ifdef HAVE_PQ
    if (db->type == DB_POSTGRES) {
        PGconn *pgc = (PGconn*)db->impl; if (!pgc) return;
        const char *pupd[4]; char cbuf[32], fbuf[32], lbuf[32];
        snprintf(cbuf,sizeof(cbuf),"%lld",count); snprintf(fbuf,sizeof(fbuf),"%lld",first); snprintf(lbuf,sizeof(lbuf),"%lld",last);
        pupd[0]=cbuf; pupd[1]=fbuf; pupd[2]=lbuf; pupd[3]=name;
        PGresult *r = PQexecParams(pgc, "UPDATE groups SET article_count=$1, first=$2, last=$3 WHERE name=$4", 4, NULL, pupd, NULL, NULL, 0);
        int ok = (PQresultStatus(r)==PGRES_COMMAND_OK && atoll(PQcmdTuples(r)) > 0); PQclear(r);
        if (ok) updated = 1;
        if (!ok && g_upsert){
            const char *pins[4]; pins[0]=name; pins[1]=cbuf; pins[2]=fbuf; pins[3]=lbuf;
            r = PQexecParams(pgc, "INSERT INTO groups (name, article_count, first, last) VALUES ($1,$2,$3,$4) ON CONFLICT(name) DO UPDATE SET article_count=EXCLUDED.article_count, first=EXCLUDED.first, last=EXCLUDED.last", 4, NULL, pins, NULL, NULL, 0);
            if (PQresultStatus(r)==PGRES_COMMAND_OK && atoll(PQcmdTuples(r)) > 0) updated = 1;
            PQclear(r);
        }
        if (updated) { g_groups_updated++; g_sql_records_updated++; }
        return;
    }
    #endif
}

/* Runs one duplicate-removal statement; returns rows deleted (0 if the table does not exist yet). */
static long long db_delete_rows(DB *db, const char *sqlite_sql, const char *mysql_sql, const char *pg_sql) {
    if (db->type == DB_SQLITE) {
        char *err = NULL;
        if (sqlite3_exec(db->sqlite, sqlite_sql, NULL, NULL, &err) != SQLITE_OK) {
            infof("dedupe skipped: %s", err ? err : "sqlite error");
            sqlite3_free(err);
            return 0;
        }
        return sqlite3_changes(db->sqlite);
    }
    if (db->type == DB_MYSQL) {
        if (mysql_query(db->mysql, mysql_sql)) { infof("dedupe skipped: %s", mysql_error(db->mysql)); return 0; }
        return (long long)mysql_affected_rows(db->mysql);
    }
#ifdef HAVE_PQ
    if (db->type == DB_POSTGRES) {
        PGresult *r = PQexec((PGconn *)db->impl, pg_sql);
        long long n = 0;
        if (PQresultStatus(r) == PGRES_COMMAND_OK) n = atoll(PQcmdTuples(r));
        else infof("dedupe skipped: %s", PQerrorMessage((PGconn *)db->impl));
        PQclear(r);
        return n;
    }
#else
    (void)pg_sql;
#endif
    return 0;
}

/* Removes duplicate article rows, keeping the oldest row (lowest id) of each set:
 *   1. the same article number within a group
 *   2. the same Message-ID within a group (the same post stored under another number)
 * Cross-posts (same Message-ID in different groups) are legitimate and are kept.
 * Must run before db_init_schema() so the unique (group_name, artnum) index can be created. */
static long long db_remove_duplicates(DB *db) {
    long long by_num = db_delete_rows(db,
        "DELETE FROM articles WHERE id NOT IN (SELECT MIN(id) FROM articles GROUP BY group_name, artnum)",
        "DELETE a FROM `articles` a JOIN `articles` b ON a.group_name=b.group_name AND a.artnum=b.artnum AND a.id>b.id",
        "DELETE FROM articles a USING articles b WHERE a.group_name=b.group_name AND a.artnum=b.artnum AND a.id>b.id");
    long long by_msgid = db_delete_rows(db,
        "DELETE FROM articles WHERE message_id<>'' AND id NOT IN "
        "(SELECT MIN(id) FROM articles WHERE message_id<>'' GROUP BY group_name, message_id)",
        "DELETE a FROM `articles` a JOIN `articles` b ON a.group_name=b.group_name AND a.message_id=b.message_id "
        "AND a.id>b.id WHERE a.message_id<>''",
        "DELETE FROM articles a USING articles b WHERE a.group_name=b.group_name AND a.message_id=b.message_id "
        "AND a.id>b.id AND a.message_id<>''");
    fprintf(stdout, "Duplicates removed: %lld with the same article number, %lld with the same Message-ID\n",
            by_num, by_msgid);
    return by_num + by_msgid;
}

static void db_set_setting(DB *db, const char *key, const char *val) {
    if (!key) return;
    if (!val) val = "";
    if (db->type == DB_SQLITE) {
        sqlite3_stmt *st = NULL;
        char sql[320];
        snprintf(sql, sizeof(sql), "INSERT INTO \"%s\" (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", g_settings_table);
        if (sqlite3_prepare_v2(db->sqlite, sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, val, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    } else if (db->type == DB_MYSQL) {
        char ek[256], ev[1024], sql[1536];
        mysql_real_escape_string(db->mysql, ek, key, (unsigned long)strlen(key));
        mysql_real_escape_string(db->mysql, ev, val, (unsigned long)strlen(val));
        snprintf(sql, sizeof(sql), "INSERT INTO `%s` (`key`, `value`) VALUES ('%s', '%s') ON DUPLICATE KEY UPDATE `value`=VALUES(`value`)", g_settings_table, ek, ev);
        mysql_query(db->mysql, sql);
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) {
        PGconn *pgc = (PGconn*)db->impl;
        if (pgc) {
            const char *params[2] = { key, val };
            char sql[320];
            snprintf(sql, sizeof(sql), "INSERT INTO \"%s\" (key, value) VALUES ($1, $2) ON CONFLICT(key) DO UPDATE SET value=EXCLUDED.value", g_settings_table);
            PGresult *r = PQexecParams(pgc, sql, 2, NULL, params, NULL, NULL, 0);
            PQclear(r);
        }
    }
#endif
}

static void db_ensure_group_skeleton(DB *db, const char *name) {
    if (!name || !*name) return;
    if (db->type == DB_SQLITE) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->sqlite, "INSERT OR IGNORE INTO groups (name, article_count, first, last) VALUES (?, 0, 0, 0)", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, name, -1, SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    } else if (db->type == DB_MYSQL) {
        char esc[512], sql[1024];
        mysql_real_escape_string(db->mysql, esc, name, (unsigned long)strlen(name));
        snprintf(sql, sizeof(sql), "INSERT IGNORE INTO `groups` (name, article_count, first, last) VALUES ('%s', 0, 0, 0)", esc);
        mysql_query(db->mysql, sql);
    }
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) {
        PGconn *pgc = (PGconn*)db->impl;
        if (pgc) {
            const char *params[1] = { name };
            PGresult *r = PQexecParams(pgc, "INSERT INTO groups (name, article_count, first, last) VALUES ($1, 0, 0, 0) ON CONFLICT(name) DO NOTHING", 1, NULL, params, NULL, NULL, 0);
            PQclear(r);
        }
    }
#endif
}

static void db_seed_skeleton(DB *db, const char *host, const char *port, int use_ssl, int do_starttls,
                             const char *group, const char *group_list_path,
                             int headers_only, int threads, int retries, long long limit, int progress_width) {
    char buf[64];
    db_set_setting(db, "schema_version", "1");
    db_set_setting(db, "host", host && *host ? host : "localhost");
    db_set_setting(db, "port", port && *port ? port : (use_ssl ? "563" : "119"));
    snprintf(buf, sizeof(buf), "%d", use_ssl ? 1 : 0);
    db_set_setting(db, "ssl", buf);
    snprintf(buf, sizeof(buf), "%d", do_starttls ? 1 : 0);
    db_set_setting(db, "starttls", buf);
    snprintf(buf, sizeof(buf), "%d", headers_only ? 1 : 0);
    db_set_setting(db, "headers_only", buf);
    snprintf(buf, sizeof(buf), "%d", threads);
    db_set_setting(db, "threads", buf);
    snprintf(buf, sizeof(buf), "%d", retries);
    db_set_setting(db, "retries", buf);
    snprintf(buf, sizeof(buf), "%lld", limit);
    db_set_setting(db, "limit", buf);
    snprintf(buf, sizeof(buf), "%d", progress_width);
    db_set_setting(db, "progress_width", buf);
    db_set_setting(db, "progress_mode", progress_mode_name(g_progress_mode));
    db_set_setting(db, "upsert", "1");
    db_set_setting(db, "group", group && *group ? group : "");

    if (group && *group) {
        db_ensure_group_skeleton(db, group);
    }
    if (group_list_path && *group_list_path) {
        FILE *f = fopen(group_list_path, "r");
        if (!f) fatal(ERR_ARGS, "Could not open group list file '%s': %s", group_list_path, strerror(errno));
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            while (*p && isspace((unsigned char)*p)) p++;
            size_t len = strlen(p);
            while (len > 0 && isspace((unsigned char)p[len - 1])) p[--len] = '\0';
            if (*p && *p != '#' && *p != ';') {
                db_ensure_group_skeleton(db, p);
            }
        }
        fclose(f);
    }
}

