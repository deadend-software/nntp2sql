    /* Build list of groups to download (supports --group and/or --group-list) */
    char **groups_to_fetch = NULL;
    size_t group_count = 0, group_cap = 0;
    if (group && *group) {
        group_cap = 4;
        groups_to_fetch = calloc(group_cap, sizeof(char *));
        if (!groups_to_fetch) fatal(ERR_RUNTIME, "Out of memory allocating group list");
        groups_to_fetch[group_count++] = strdup(group);
    }
    if (opt_export_group_list && *opt_export_group_list) {
        FILE *gf = fopen(opt_export_group_list, "r");
        if (!gf) {
            db_close(&db);
            fatal(ERR_ARGS, "Could not open group list file '%s': %s", opt_export_group_list, strerror(errno));
        }
        char gline[512];
        while (fgets(gline, sizeof(gline), gf)) {
            char *p = gline;
            while (*p && isspace((unsigned char)*p)) p++;
            size_t glen = strlen(p);
            while (glen > 0 && isspace((unsigned char)p[glen - 1])) p[--glen] = '\0';
            if (!*p || *p == '#' || *p == ';') continue;
            if (group_count == group_cap) {
                group_cap = group_cap ? group_cap * 2 : 8;
                char **grown = realloc(groups_to_fetch, group_cap * sizeof(char *));
                if (!grown) fatal(ERR_RUNTIME, "Out of memory growing group list");
                groups_to_fetch = grown;
            }
            groups_to_fetch[group_count++] = strdup(p);
        }
        fclose(gf);
    }
    if (group_count == 0) {
        free(groups_to_fetch);
        db_close(&db);
        usage_and_exit(argv[0], ERR_ARGS, "no valid groups specified in --group or --group-list");
    }

    /* sanitize progress width */
    if (progress_width < 5) progress_width = 5;
    if (progress_width > 200) progress_width = 200;

    int any_download_failed = 0;
    long long total_missing_all = 0;

    for (size_t gi = 0; gi < group_count; ++gi) {
        const char *cur_group = groups_to_fetch[gi];
        if (g_stop_requested) {
            for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
            free(groups_to_fetch);
            report_interrupt_and_exit(&db, NULL, total_missing_all);
        }

        /* NNTP connection */
        Conn c;
        conn_init(&c);
        c.sock = tcp_connect(host, port);
        if (g_stop_requested) {
            for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
            free(groups_to_fetch);
            report_interrupt_and_exit(&db, &c, total_missing_all);
        }
        if (c.sock < 0) fatal(ERR_NET_CONNECT, "Unable to connect to %s:%s", host, port);

        /* SSL on connect? */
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
            if (g_stop_requested) {
                for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
                free(groups_to_fetch);
                report_interrupt_and_exit(&db, &c, total_missing_all);
            }
            fatal(ERR_NNTP_GREETING, "No greeting from server");
        }
        int greet = atoi(line);
        if (greet >= 400) fatal(ERR_NNTP_GREETING, "Server error: %s", line);

        /* optionally STARTTLS */
        if (do_starttls && !use_ssl) {
            int rc = nntp_starttls(&c);
            if (g_stop_requested) {
                for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
                free(groups_to_fetch);
                report_interrupt_and_exit(&db, &c, total_missing_all);
            }
            if (rc < 200 || rc >= 300) fatal(ERR_TLS, "STARTTLS failed: %d", rc);
            if (!conn_starttls(&c)) fatal(ERR_TLS, "TLS handshake failed");
        }

        /* AUTH if provided */
        if (user && pass) {
            int rc = nntp_auth(&c, user, pass);
            if (g_stop_requested) {
                for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
                free(groups_to_fetch);
                report_interrupt_and_exit(&db, &c, total_missing_all);
            }
            if (rc >= 400) fatal(ERR_AUTH, "AUTH failed: %d", rc);
        }

        /* select group and update SQL immediately */
        long long count = 0, first = 0, last = 0;
        int rc = nntp_group(&c, cur_group, &count, &first, &last);
        if (g_stop_requested) {
            for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
            free(groups_to_fetch);
            report_interrupt_and_exit(&db, &c, total_missing_all);
        }
        if (rc < 200 || rc >= 300) fatal(ERR_NNTP_CMD, "GROUP failed: %d", rc);
        db_insert_group(&db, cur_group, count, first, last);
        if (g_stop_requested) {
            for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
            free(groups_to_fetch);
            report_interrupt_and_exit(&db, &c, total_missing_all);
        }

        if (count == 0 || last < first || last < 1) {
            warnf("Group has no articles.");
            conn_cleanup(&c);
            continue;
        }
        if (first < 1) first = 1;

        long long fetch_first = first, fetch_last = last;
        /* --resume: continue from the highest article number already stored for this group. */
        long long resume_from = 0;
        if (resume) {
            resume_from = db_max_artnum(&db, cur_group);
            if (resume_from > last) {
                warnf("--resume: stored articles for %s go up to #%lld but the server's range ends at #%lld "
                      "(renumbered?); starting from the beginning of the range.", cur_group, resume_from, last);
                resume_from = 0;
            } else if (resume_from <= 0) {
                infof("--resume: no articles stored for %s yet; starting normally.", cur_group);
                resume_from = 0;
            } else {
                fprintf(stdout, "Resuming %s at article #%lld (last stored), server range #%lld..#%lld%s\n", cur_group,
                        resume_from, first, last, resume_from == last ? " - already up to date" : "");
                if (resume_from < first) resume_from = first; /* expired on the server: start at the oldest left */
            }
        }
        int forward_mode = since_epoch > 0 || resume_from > 0; /* going upward from a start point, not newest-first */
        if (since_epoch > 0) {
            fetch_first = find_first_article_since(&c, first, last, since_epoch);
            if (g_stop_requested) {
                for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
                free(groups_to_fetch);
                report_interrupt_and_exit(&db, &c, total_missing_all);
            }
            if (fetch_first > last) {
                warnf("No articles in %s were posted on or after the --since date.", cur_group);
                conn_cleanup(&c);
                continue;
            }
            if (resume_from > fetch_first) fetch_first = resume_from; /* the later of --since and --resume */
            infof("--since: starting at article %lld of %lld..%lld", fetch_first, first, last);
            /* With --since, --limit caps how many articles are taken going forward from the date. */
            if (limit > 0 && limit < fetch_last - fetch_first + 1) fetch_last = fetch_first + limit - 1;
        } else if (resume_from > 0) {
            fetch_first = resume_from;
            /* With --resume, --limit caps how many articles are taken going forward from that point. */
            if (limit > 0 && limit < fetch_last - fetch_first + 1) fetch_last = fetch_first + limit - 1;
        } else if (limit > 0) {
            if (limit < (last - first + 1)) {
                fetch_first = last - limit + 1;
                if (fetch_first < first) fetch_first = first;
            }
        }

        /* Release the discovery connection before starting the worker pool. */
        conn_cleanup(&c);
        if (fetch_first < 1 || fetch_last < fetch_first)
            fatal(ERR_NNTP_CMD, "Invalid article range");
        long long total = fetch_last - fetch_first + 1;
        int group_threads = threads;
        if ((long long)group_threads > total) group_threads = (int)total;
        if (group_threads < 1) group_threads = 1;
        WorkQueue queue = {0};
        queue.batch_size = headers_only ? batch_size : (total + group_threads - 1) / group_threads;
        long long max_batch = headers_only ? batch_size : (total > 2000 ? 32 : 4);
        if (queue.batch_size > max_batch) queue.batch_size = max_batch;
        if (queue.batch_size < 1) queue.batch_size = 1;
        queue.group_first = forward_mode ? fetch_first : first;
        queue.next_backfill_last = fetch_first - 1;
        if (pthread_mutex_init(&queue.mutex, NULL) != 0) fatal(ERR_RUNTIME, "Queue mutex initialization failed");
        queue.fwd_next = fetch_first; queue.fwd_last = fetch_last;
        queue_expand_forward(&queue);
        WorkerArgs wa = {0};
        wa.db = &db; wa.group = cur_group; wa.host = host; wa.port = port;
        wa.user = user; wa.pass = pass; wa.use_ssl = use_ssl; wa.do_starttls = do_starttls;
        wa.headers_only = headers_only; wa.retries = retries; wa.progress_width = progress_width;
        wa.progress_mode = g_progress_mode;
        wa.total_threads = group_threads; wa.start_time = now_sec(); wa.last_commit_time = wa.start_time;
        if (!forward_mode && limit > 0 && (exact_article_target || limit >= 100)) {
            long long group_span = last - first + 1;
            wa.target_articles = (limit < group_span) ? limit : total;
            wa.total = wa.target_articles;
        } else {
            wa.target_articles = 0;
            wa.total = total;
        }
        wa.queue = &queue;
        snprintf(wa.last_item, sizeof(wa.last_item), "Connecting (%lld..%lld)...", fetch_first, fetch_last);
        if (pthread_mutex_init(&wa.mutex, NULL) != 0) fatal(ERR_RUNTIME, "Worker mutex initialization failed");
        pthread_mutex_lock(&wa.mutex);
        render_progress(&wa, 0);
        pthread_mutex_unlock(&wa.mutex);
        /* Persistent workers fetch concurrently; serialize only the SQL writes
         * inside a transaction for much lower commit overhead. */
        db_begin_bulk(&db);
        pthread_t tids[64];
        int started = 0;
        for (int t = 0; t < group_threads; ++t) {
            int error = pthread_create(&tids[started], NULL, header_worker, &wa);
            if (error) warnf("Worker creation failed: %s; continuing with available workers", strerror(error));
            else started++;
        }
        if (started > 0) {
            pthread_mutex_lock(&wa.mutex);
            wa.total_threads = started;
            pthread_mutex_unlock(&wa.mutex);
        }
        /* A resource-limited host can still complete the queue synchronously. */
        if (!started) {
            wa.total_threads = 1;
            header_worker(&wa);
        }
        for (int t = 0; t < started; ++t) {
            int error = pthread_join(tids[t], NULL);
            if (error) fatal(ERR_RUNTIME, "Worker join failed: %s", strerror(error));
        }
        db_commit_bulk(&db);
        total_missing_all += wa.missing;
        int download_failed = wa.any_failed || queue.head != NULL || queue_any_tree_failed(&queue);
        pthread_mutex_lock(&wa.mutex);
        if (!download_failed && !g_stop_requested && wa.target_articles > 0) {
            if (wa.stored < wa.total) {
                wa.total = wa.stored > 0 ? wa.stored : 1;
            }
            wa.completed = wa.total;
        }
        if (g_stop_requested) {
            snprintf(wa.last_item, sizeof(wa.last_item), "Interrupted (Ctrl+C)");
        } else {
            snprintf(wa.last_item, sizeof(wa.last_item), "%s", download_failed ? "Incomplete" : "Complete");
        }
        render_progress(&wa, 1);
        pthread_mutex_unlock(&wa.mutex);

        queue_free_all(&queue);
        pthread_mutex_destroy(&queue.mutex);
        pthread_mutex_destroy(&wa.mutex);

        if (g_stop_requested) {
            if (show_speed) progress_print_speed_summary(wa.completed, wa.bytes_downloaded, wa.start_time, wa.headers_only);
            for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
            free(groups_to_fetch);
            report_interrupt_and_exit(&db, NULL, total_missing_all);
        }

        fprintf(stdout, "\nDownload %s: %lld stored, %lld missing (%lld SQL records updated)\n",
                download_failed ? "incomplete" : "complete", wa.stored, wa.missing, (long long)g_sql_records_updated);
        if (show_speed)
            progress_print_speed_summary(wa.completed, wa.bytes_downloaded, wa.start_time, wa.headers_only);
        fflush(stdout);
        if (download_failed) any_download_failed = 1;
    }

    for (size_t k = 0; k < group_count; ++k) free(groups_to_fetch[k]);
    free(groups_to_fetch);

    db_close(&db);
    log_close();
    return any_download_failed ? ERR_RUNTIME : ERR_OK;
