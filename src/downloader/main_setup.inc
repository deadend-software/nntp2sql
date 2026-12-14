    if (log_path && !log_open(log_path))
        fatal(ERR_CONFIG, "Could not open log file '%s': %s", log_path, strerror(errno));
    infof("Starting nntp2sql");

    /* Reading stored settings is always about one named database, never one picked up from a config file. */
    if (load_config_db && !args_has_option(argc, argv, "--db-name"))
        usage_and_exit(argv[0], ERR_ARGS, "--load-config-db needs a database: name it with --db-name "
                                          "(for example --db-type mysql --db-name news0)");

    /* Default per-user config: loaded automatically if present (CLI options still win), and the
     * target of --save-config. isotope-viewer reads the same file for its defaults. */
    /* Read-only: only --load-config/--load-config-db were requested (no save, no work). */
    int load_read_only = (load_config || load_config_db) && !args_request_work(argc, argv) &&
                         !save_config && !save_config_db && !write_conf_path;
    char *default_conf = default_conf_path();
    if (load_config && !conf_path) {
        if (!default_conf) fatal(ERR_CONFIG, "--load-config needs HOME or XDG_CONFIG_HOME to be set");
        if (access(default_conf, R_OK) != 0)
            fatal(ERR_CONFIG, "--load-config: no saved config at '%s' (create it with --save-config)", default_conf);
        conf_path = default_conf; /* an explicit read applies even with --no-config */
    } else if (!conf_path && !no_config && default_conf && access(default_conf, R_OK) == 0) conf_path = default_conf;
    if (save_config) {
        if (!default_conf) fatal(ERR_CONFIG, "--save-config needs HOME or XDG_CONFIG_HOME to be set");
        make_parent_dirs(default_conf);
        if (!write_conf_path) write_conf_path = default_conf;
    }

    /* load configuration file early (values from CLI override) */
    if (conf_path) {
        load_conf(argv[0], conf_path, &host, &port, &use_ssl, &do_starttls,
                  &user, &pass, &db_type_s, &db_name, &db_host,
                  &db_port, &db_user, &db_pass, &group,
                  &headers_only, &limit, &progress_width, &g_progress_mode,
                  &threads, &retries,
                  has_cli_ssl, has_cli_starttls, has_cli_headers_only,
                  has_cli_limit, has_cli_progress_width, has_cli_progress_mode,
                  has_cli_threads, has_cli_retries);
        if (load_config) print_conf_summary(conf_path);
        /* A read-only request does nothing else: no database, no server, no download. */
        if (load_config && !load_config_db && load_read_only) {
            log_close();
            return ERR_OK;
        }
        if (!opt_export_group && group) opt_export_group = group;
    }

    /* Validate combined flags and entered strings */
    if (use_ssl && do_starttls) {
        usage_and_exit(argv[0], ERR_ARGS, "cannot specify both --ssl and --starttls");
    }
    if ((user && !pass) || (!user && pass)) {
        usage_and_exit(argv[0], ERR_ARGS, "both --user and --pass must be provided for authentication");
    }
    if (host && (!*host || has_whitespace_or_ctrl(host))) {
        usage_and_exit(argv[0], ERR_ARGS, "invalid --host value");
    }
    if (db_host && (!*db_host || has_whitespace_or_ctrl(db_host))) {
        usage_and_exit(argv[0], ERR_ARGS, "invalid --db-host value");
    }
    if (group && (!*group || has_whitespace_or_ctrl(group))) {
        usage_and_exit(argv[0], ERR_ARGS, "invalid --group value");
    }
    if (!read_article_requested && (include_article_body || article_output_path || output_format_set))
        usage_and_exit(argv[0], ERR_ARGS, "--read-body, --output and --output-format require --read-article");
    if (read_article_requested &&
        (list_groups || remove_duplicates || init_db || create_db_exit || skeleton_db || opt_export_html ||
         opt_export_group_list || save_config || save_config_db || write_conf_path || resume || since_epoch ||
         has_cli_limit || has_cli_headers_only)) {
        usage_and_exit(argv[0], ERR_ARGS, "--read-article cannot be combined with download, database, or config-write options");
    }
    if (opt_export_html) {
        if (!opt_export_out || !*opt_export_out) {
            usage_and_exit(argv[0], ERR_ARGS, "--export-html requires --export-html-out PATH");
        }
        if (!opt_export_group && !opt_export_group_list) {
            usage_and_exit(argv[0], ERR_ARGS, "--export-html requires --group or --group-list");
        }
    }

    /* Apply defaults for skeleton-db if db_type or db_name were not provided */
    if (skeleton_db) {
        if (!db_type_s) db_type_s = "sqlite";
        if (!db_name) {
            db_name = (strcmp(db_type_s, "sqlite") == 0) ? "nntp2sql.db" : "nntp2sql";
        }
    }

    int provider_max_connections = 64;
    if (provider) {
        if (strcasecmp(provider, "easynews") == 0) {
            if (!host) host = "news.easynews.com";
            provider_max_connections = 60;
        } else {
            if (!host) host = "news.giganews.com";
            provider_max_connections = 20; /* official documentation says 10 or 20 by account */
        }
        if (!has_cli_ssl && !has_cli_starttls) {
            /* An explicit provider port is authoritative: 563/443 are
             * implicit TLS ports; 119/80/23 are plaintext NNTP ports. */
            int selected_port = has_cli_port ? atoi(port) : 563;
            use_ssl = selected_port == 563 || selected_port == 443;
        }
    }
    if (!host) host = "localhost"; /* default NNTP host */
    if (!port) port = use_ssl ? "563" : "119";
    if (use_ssl && (atoi(port) == 119 || atoi(port) == 80 || atoi(port) == 23))
        usage_and_exit(argv[0], ERR_ARGS,
                       "--ssl cannot use plaintext NNTP port; use port 563 or 443 for implicit TLS, "
                       "or remove --ssl for port 119/80/23");
    if (provider && threads > provider_max_connections) threads = provider_max_connections;

    if (read_article_requested && !load_config_db) {
        if (!group || !*group)
            usage_and_exit(argv[0], ERR_ARGS, "--read-article requires --group GROUPNAME (or a saved group setting)");
        return read_article_from_server(host, port, use_ssl, do_starttls, user, pass, group,
                                        read_article_number, include_article_body, article_output_path,
                                        strcmp(article_output_format, "json") == 0);
    }

    /* If only writing config file and no DB init requested, save and exit */
    if (write_conf_path && !init_db && !create_db_exit && !skeleton_db && !save_config_db && !load_config_db) {
        if (!write_conf(write_conf_path, host, port, use_ssl, do_starttls,
                        user, pass, db_type_s, db_name, db_host, db_port, db_user, db_pass,
                        group, headers_only, limit, progress_width, g_progress_mode, threads, retries)) {
            fatal(ERR_CONFIG, "Failed to write configuration file '%s': %s", write_conf_path, strerror(errno));
        }
        fprintf(stdout, "Configuration written to %s\n", write_conf_path);
        log_close();
        return ERR_OK;
    }

    if (!db_type_s || !*db_type_s) {
        usage_and_exit(argv[0], ERR_ARGS, "missing required option --db-type {sqlite|mariadb|mysql|postgres}");
    }
    if (!db_name || !*db_name) {
        usage_and_exit(argv[0], ERR_ARGS, "missing required option --db-name DBNAME");
    }

    DB db = {0};
    if (strcmp(db_type_s, "sqlite") == 0) db.type = DB_SQLITE;
    else if (strcmp(db_type_s, "mariadb") == 0 || strcmp(db_type_s, "mysql") == 0) db.type = DB_MYSQL;
    else if (strcmp(db_type_s, "postgres") == 0 || strcmp(db_type_s, "pgsql") == 0) db.type = DB_POSTGRES;
    else {
        char msg[256];
        snprintf(msg, sizeof(msg), "invalid --db-type '%s' (expected sqlite, mariadb, mysql, or postgres)", db_type_s);
        usage_and_exit(argv[0], ERR_ARGS, msg);
    }
    set_settings_table(db_name, db.type == DB_SQLITE); /* e.g. news0 -> news0_settings */

    if (db.type == DB_MYSQL) {
        for (const char *p = db_name; *p; ++p) {
            if (*p == '`' || (unsigned char)*p < 0x20) {
                usage_and_exit(argv[0], ERR_ARGS, "invalid character in --db-name for MySQL/MariaDB");
            }
        }
    }

    infof("Config: host=%s port=%s ssl=%d starttls=%d db=%s type=%s group=%s",
          host, port, use_ssl, do_starttls, db_name, db_type_s, group ? group : "(none)");

    /* Open DB (optionally create database) */
    if (db.type == DB_SQLITE) {
        int open_result = read_article_requested
            ? sqlite3_open_v2(db_name, &db.sqlite, SQLITE_OPEN_READONLY, NULL)
            : sqlite3_open(db_name, &db.sqlite);
        if (open_result != SQLITE_OK) {
            fatal(ERR_DB_CONNECT, "sqlite open failed for '%s': %s", db_name, db.sqlite ? sqlite3_errmsg(db.sqlite) : "out of memory");
        }
    } else if (db.type == DB_MYSQL) {
        const char *mh = db_host ? db_host : "localhost";
        unsigned int mp = db_port ? (unsigned int)parse_checked_int(argv[0], "--db-port", db_port, 1, 65535, ERR_ARGS) : 3306;
        const char *mu = db_user ? db_user : "root";
        const char *mpass = db_pass ? db_pass : "";
        if (init_db) {
            MYSQL *tmp = mysql_init(NULL);
            if (!tmp) fatal(ERR_DB_CONNECT, "mysql_init failed (init phase)");
            if (!mysql_real_connect(tmp, mh, mu, mpass, NULL, mp, NULL, 0)) {
                char err_buf[512];
                snprintf(err_buf, sizeof(err_buf), "%s", mysql_error(tmp));
                mysql_close(tmp);
                fatal(ERR_DB_CONNECT, "mysql server connect failed: %s", err_buf);
            }
            char q[512];
            snprintf(q, sizeof(q), "CREATE DATABASE IF NOT EXISTS `%s` CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;", db_name);
            if (mysql_query(tmp, q)) {
                char err_buf[512];
                snprintf(err_buf, sizeof(err_buf), "%s", mysql_error(tmp));
                mysql_close(tmp);
                fatal(ERR_DB_SCHEMA, "mysql create database failed for '%s': %s", db_name, err_buf);
            }
            mysql_close(tmp);
        }
        db.mysql = mysql_init(NULL);
        if (!db.mysql) fatal(ERR_DB_CONNECT, "mysql_init failed");
        if (!mysql_real_connect(db.mysql, mh, mu, mpass, db_name, mp, NULL, CLIENT_FOUND_ROWS)) {
            fatal(ERR_DB_CONNECT, "mysql connect failed: %s", mysql_error(db.mysql));
        }
        if (mysql_set_character_set(db.mysql, "utf8mb4") != 0)
            fatal(ERR_DB_CONNECT, "mysql UTF-8 character set setup failed: %s", mysql_error(db.mysql));
    }
#ifdef HAVE_PQ
    else if (db.type == DB_POSTGRES) {
        /* Connect via libpq */
        char conninfo[512];
        snprintf(conninfo, sizeof(conninfo), "host=%s port=%s dbname=%s user=%s password=%s",
                 db_host?db_host:"localhost",
                 db_port?db_port:"5432",
                 db_name?db_name:"postgres",
                 db_user?db_user:"postgres",
                 db_pass?db_pass:"");
        PGconn *pgc = PQconnectdb(conninfo);
        if (PQstatus(pgc) != CONNECTION_OK) fatal(ERR_DB_CONNECT, "postgres connect failed: %s", PQerrorMessage(pgc));
        if (PQsetClientEncoding(pgc, "UTF8") != 0)
            fatal(ERR_DB_CONNECT, "postgres UTF-8 client encoding setup failed: %s", PQerrorMessage(pgc));
        db.impl = pgc;
    }
#else
    else if (db.type == DB_POSTGRES) {
        fatal(ERR_DB_CONNECT, "PostgreSQL support was not compiled into this build");
    }
#endif

    if (remove_duplicates) {
        db_remove_duplicates(&db);
        db_init_schema(&db); /* creates the unique (group_name, artnum) index now that duplicates are gone */
        db_close(&db);
        log_close();
        return ERR_OK;
    }

    if (!read_article_requested) {
        db_init_schema(&db);
        db_migrate_legacy_settings(&db);
    }

    if (init_db || create_db_exit || skeleton_db) {
        db_seed_skeleton(&db, host, port, use_ssl, do_starttls, group, opt_export_group_list,
                         headers_only, threads, retries, limit, progress_width);
    } else if (!save_config_db || load_config_db) {
        /* Load any stored defaults from the database if not overridden on CLI/conf; with
         * --confirm-db-defaults, show them and ask first. */
        if (confirm_db_defaults || load_config_db)
            db_load_defaults_confirmed(&db, db_name, confirm_db_defaults,
                                       !load_config_db ? 0 : load_read_only ? 2 : 1, &host, &port, &use_ssl, &do_starttls, &user, &pass, &group,
                                       &headers_only, &threads, &retries, &limit, &progress_width, &g_progress_mode,
                                       has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls,
                                       has_cli_group, has_cli_headers_only, has_cli_threads,
                                       has_cli_retries, has_cli_limit, has_cli_progress_width, has_cli_progress_mode);
        else
            db_load_skeleton_defaults(&db, &host, &port, &use_ssl, &do_starttls, &user, &pass, &group,
                                      &headers_only, &threads, &retries, &limit, &progress_width, &g_progress_mode,
                                      has_cli_host, has_cli_port, has_cli_ssl, has_cli_starttls,
                                      has_cli_group, has_cli_headers_only, has_cli_threads,
                                      has_cli_retries, has_cli_limit, has_cli_progress_width, has_cli_progress_mode);
        if (!opt_export_group && group) opt_export_group = group;
    }

    if (load_config_db && load_read_only) {
        db_close(&db); /* read-only request: report what the database holds, then stop */
        log_close();
        return ERR_OK;
    }
    if (read_article_requested) {
        if (!group || !*group) {
            db_close(&db);
            usage_and_exit(argv[0], ERR_ARGS, "--read-article requires --group GROUPNAME (or a saved group setting)");
        }
        int result = read_article_from_server(host, port, use_ssl, do_starttls, user, pass, group,
                                              read_article_number, include_article_body, article_output_path,
                                              strcmp(article_output_format, "json") == 0);
        db_close(&db);
        log_close();
        return result;
    }
    if (save_config_db) {
        db_save_config(&db, host, port, use_ssl, do_starttls, user, pass, group, headers_only,
                       threads, retries, limit, progress_width, g_progress_mode);
        fprintf(stdout, "Configuration stored in table '%s' of database '%s' (%s)\n", g_settings_table, db_name, db_type_s);
        if (!write_conf_path) { /* database only: no config file was requested */
            db_close(&db);
            log_close();
            return ERR_OK;
        }
    }
    if (write_conf_path) {
        if (!write_conf(write_conf_path, host, port, use_ssl, do_starttls,
                        user, pass, db_type_s, db_name, db_host, db_port, db_user, db_pass,
                        group, headers_only, limit, progress_width, g_progress_mode, threads, retries)) {
            db_close(&db);
            fatal(ERR_CONFIG, "Failed to write configuration file '%s': %s", write_conf_path, strerror(errno));
        }
        fprintf(stdout, "Configuration written to %s\n", write_conf_path);
        db_close(&db);
        log_close();
        return ERR_OK; /* exit after saving */
    }

    if (skeleton_db) {
        fprintf(stdout, "Skeleton database created for '%s' (%s)\n", db_name, db_type_s);
        db_close(&db);
        log_close();
        return ERR_OK;
    }

    if (list_groups) {
        list_all_groups(&db, host, port, use_ssl, do_starttls, user, pass);
        db_close(&db);
        log_close();
        return ERR_OK;
    }

    if (create_db_exit) {
        fprintf(stdout, "Database and schema created for '%s' (%s)\n", db_name, db_type_s);
        db_close(&db);
        log_close();
        return ERR_OK; /* exit without NNTP ingest */
    }

    /* If --init-db was passed without --group and without --export-html, finish after initializing DB */
    if (init_db && !group && !opt_export_group_list && !opt_export_html) {
        fprintf(stdout, "Database initialized for '%s' (%s)\n", db_name, db_type_s);
        db_close(&db);
        log_close();
        return ERR_OK;
    }

    /* If export-only requested, skip NNTP connection */
    if (opt_export_html) {
        if (opt_export_group) {
            int rcx = export_group_to_html(&db, opt_export_group, opt_export_out);
            if (rcx != 0) fatal(ERR_RUNTIME, "HTML export failed (%d)", rcx);
            db_close(&db); log_close(); return ERR_OK;
        } else if (opt_export_group_list) {
            int rcx = export_groups_from_file(&db, opt_export_group_list, opt_export_out);
            if (rcx != 0) fatal(ERR_RUNTIME, "HTML export list failed (%d)", rcx);
            db_close(&db); log_close(); return ERR_OK;
        }
    }

    if ((!group || !*group) && (!opt_export_group_list || !*opt_export_group_list)) {
        db_close(&db);
        usage_and_exit(argv[0], ERR_ARGS, "missing required option --group GROUPNAME");
    }

