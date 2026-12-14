static int thread_connect(Conn *tc, WorkerArgs *wa) {
    char line[BUFSZ];
    for (int retry = 0; retry < 25 && !g_stop_requested; ++retry) {
        if (retry > 0) {
            struct timespec ts = {0, 5000000};
            nanosleep(&ts, NULL);
            if (g_stop_requested) break;
        }
        conn_init(tc);
        tc->sock = tcp_connect(wa->host, wa->port);
        if (tc->sock < 0) continue;
        if (wa->use_ssl && !conn_starttls(tc)) { conn_cleanup(tc); continue; }
        if (conn_readline(tc, line, sizeof(line)) > 0) break;
        conn_cleanup(tc);
    }
    if (tc->sock < 0 || g_stop_requested) goto fail;
    if (atoi(line) != 200 && atoi(line) != 201) goto fail;
    if (wa->do_starttls && !wa->use_ssl) {
        if (nntp_starttls(tc) != 382 || !conn_starttls(tc)) goto fail;
    }
    if (wa->user && wa->pass && nntp_auth(tc, wa->user, wa->pass) != 281) goto fail;
    nntp_capabilities(tc);
    if (g_compress && tc->cap_compress && !nntp_compress(tc)) goto fail;
    if (nntp_group(tc, wa->group, NULL, NULL, NULL) != 211) goto fail;
    return 1;
fail:
    conn_cleanup(tc);
    return 0;
}

static void db_begin_bulk(DB *db);
static void db_commit_bulk(DB *db);

static int store_header(WorkerArgs *wa, const char *data, long long number, int overview, int *reached_target) {
    if (reached_target) *reached_target = 0;
    char *subject = NULL, *author = NULL, *date = NULL, *msgid = NULL, *refs = NULL;
    long long bytes = 0;
    int lines = 0;
    if (overview) {
        if (!parse_xover_line(data, &number, &subject, &author, &date, &msgid, &refs, &bytes, &lines)) return 0;
    } else {
        extract_from_headers(data, &subject, &author, &date, &msgid, &refs, &bytes, &lines);
    }
    pthread_mutex_lock(&wa->mutex);
    if (wa->target_articles > 0 && wa->stored >= wa->target_articles) {
        if (reached_target) *reached_target = 1;
        pthread_mutex_unlock(&wa->mutex);
        free(subject); free(author); free(date); free(msgid); free(refs);
        return 1;
    }
    int ok = db_store_article(wa->db, wa->group, number, subject, author, date, msgid, refs, bytes, lines);
    if (ok) {
        wa->stored++;
        update_last_item(wa, number, subject);
        /* Keep writes inside a transaction, but commit periodically so an
         * interrupted run does not hold the entire group in one uncommitted
         * transaction. The caller owns wa->mutex here, so DB access remains
         * serialized while workers continue fetching independently. */
        double now = now_sec();
        if (wa->stored % 1000 == 0 || now - wa->last_commit_time >= 0.25) {
            db_commit_bulk(wa->db);
            db_begin_bulk(wa->db);
            wa->last_commit_time = now;
        }
        if (wa->target_articles > 0) {
            wa->completed = wa->stored;
            if (wa->stored >= wa->target_articles && reached_target) *reached_target = 1;
        }
    } else {
        wa->any_failed = 1;
    }
    if (overview) {
        if (wa->target_articles <= 0) wa->completed += 1;
        render_progress(wa, 0);
    }
    pthread_mutex_unlock(&wa->mutex);
    free(subject); free(author); free(date); free(msgid); free(refs);
    return ok;
}

static void *header_worker(void *arg) {
    WorkerArgs *wa = arg;
    if (wa->db->type == DB_MYSQL && mysql_thread_init() != 0) {
        warnf("MySQL worker initialization failed");
        return NULL;
    }
    pthread_mutex_lock(&wa->mutex);
    wa->active_threads++;
    render_progress(wa, 0);
    pthread_mutex_unlock(&wa->mutex);

    Conn tc; conn_init(&tc);
    long long prev_bytes = 0;
    WorkNode *job;
    while (!g_stop_requested && (job = queue_pop(wa))) {
        long long end = wa->headers_only ? job->first : job->last;
        for (long long number = job->first; !g_stop_requested; ++number) {
            if (wa->target_articles > 0) {
                pthread_mutex_lock(&wa->mutex);
                int done = (wa->stored >= wa->target_articles);
                pthread_mutex_unlock(&wa->mutex);
                if (done) break;
            }
            char *data = NULL;
            int missing = 0;
            for (int attempt = 0; attempt <= wa->retries && !g_stop_requested; ++attempt) {
                if (tc.sock < 0) {
                    prev_bytes = 0;
                    if (!thread_connect(&tc, wa)) continue;
                }
                data = wa->headers_only ? nntp_xover(&tc, job->first, job->last) : nntp_head(&tc, number);
                missing = tc.last_code == 423 || (!wa->headers_only && tc.last_code == 430);
                if (data || missing || g_stop_requested) break;
                /* Retry on a fresh, authenticated connection, never a partial response. */
                conn_cleanup(&tc);
                prev_bytes = 0;
            }
            long long delta_bytes = tc.bytes_read >= prev_bytes ? (tc.bytes_read - prev_bytes) : tc.bytes_read;
            prev_bytes = tc.bytes_read;

            if (missing) {
                pthread_mutex_lock(&wa->mutex);
                long long span = wa->headers_only ? (job->last - job->first + 1) : 1;
                if (wa->target_articles <= 0) {
                    wa->missing += span;
                    wa->completed += span;
                } else if (!wa->headers_only) {
                    wa->missing += 1;
                }
                wa->bytes_downloaded += delta_bytes;
                snprintf(wa->last_item, sizeof(wa->last_item), "%s #%lld (missing)",
                         wa->headers_only ? "Hdr" : "Art", number);
                render_progress(wa, 0);
                pthread_mutex_unlock(&wa->mutex);
            } else if (!data && g_stop_requested) {
                job->failed = 1;
                pthread_mutex_lock(&wa->mutex);
                wa->bytes_downloaded += delta_bytes;
                render_progress(wa, 0);
                pthread_mutex_unlock(&wa->mutex);
                break;
            } else if (!data) {
                job->failed = 1;
                warnf("Download failed for %s #%lld-%lld", wa->group, number, wa->headers_only ? job->last : number);
                pthread_mutex_lock(&wa->mutex);
                wa->any_failed = 1;
                if (wa->target_articles <= 0) {
                    wa->completed += wa->headers_only ? (job->last - job->first + 1) : 1;
                }
                wa->bytes_downloaded += delta_bytes;
                render_progress(wa, 0);
                pthread_mutex_unlock(&wa->mutex);
            } else if (wa->headers_only) {
                /* Validate the entire batch before writing any rows. Empty columns
                 * are significant; retries must not silently shift XOVER fields. */
                long long span = job->last - job->first + 1;
                unsigned char *seen = calloc((size_t)(span > 0 ? span : 1), 1);
                if (!seen) fatal(ERR_RUNTIME, "Out of memory allocating overview bitmap");
                long long rows = 0;
                int valid = 1;
                char *copy = strdup(data), *save = NULL;
                if (!copy) fatal(ERR_RUNTIME, "Out of memory parsing overview");
                for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                    char *tail = NULL;
                    errno = 0;
                    long long id = strtoll(line, &tail, 10);
                    int tabs = 0;
                    for (const char *p = line; *p; ++p) if (*p == '\t') tabs++;
                    if (errno == ERANGE || !tail || *tail != '\t' || tabs < 7 || id < job->first || id > job->last || seen[id - job->first]) {
                        valid = 0;
                        break;
                    }
                    seen[id - job->first] = 1;
                    rows++;
                }
                free(copy);
                free(seen);
                if (!valid) {
                    job->failed = 1;
                    pthread_mutex_lock(&wa->mutex);
                    wa->any_failed = 1;
                    if (!g_stop_requested && wa->target_articles <= 0) wa->completed += span;
                    wa->bytes_downloaded += delta_bytes;
                    render_progress(wa, 0);
                    pthread_mutex_unlock(&wa->mutex);
                } else {
                    save = NULL;
                    for (char *line = strtok_r(data, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                        int reached = 0;
                        if (!store_header(wa, line, 0, 1, &reached)) job->failed = 1;
                        if (reached) break;
                    }
                    pthread_mutex_lock(&wa->mutex);
                    if (!g_stop_requested) {
                        if (wa->target_articles <= 0) {
                            wa->completed += (span - rows);
                        }
                    } else {
                        job->failed = 1;
                    }
                    wa->bytes_downloaded += delta_bytes;
                    render_progress(wa, 0);
                    pthread_mutex_unlock(&wa->mutex);
                }
            } else {
                int reached = 0;
                if (!store_header(wa, data, number, 0, &reached)) job->failed = 1;
                pthread_mutex_lock(&wa->mutex);
                if (wa->target_articles <= 0) wa->completed += 1;
                wa->bytes_downloaded += delta_bytes;
                render_progress(wa, 0);
                pthread_mutex_unlock(&wa->mutex);
                if (reached) {
                    free(data);
                    break;
                }
            }
            free(data);
            if (number == end || g_stop_requested) break;
        }
    }
    conn_cleanup(&tc);
    pthread_mutex_lock(&wa->mutex);
    if (wa->active_threads > 0) wa->active_threads--;
    pthread_mutex_unlock(&wa->mutex);
    if (wa->db->type == DB_MYSQL) mysql_thread_end();
    return NULL;
}

