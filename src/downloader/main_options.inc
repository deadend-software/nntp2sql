int main(int argc, char **argv) {
    /* Keep terminal and configuration text in the user's locale, including UTF-8 locales. */
    (void)setlocale(LC_ALL, "");
    if (argc == 2 && !strcmp(argv[1], "--version")) {
#ifdef PACKAGE_VERSION
        printf("nntp2sql %s\n", PACKAGE_VERSION);
#else
        puts("nntp2sql " PACKAGE_VERSION);
#endif
        return 0;
    }
    if (argc == 1) usage_and_exit(argv[0], ERR_OK, NULL); /* no options: show the full reference */
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_stop_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
#ifdef SIGWINCH
    struct sigaction resize_sa = sa;
    resize_sa.sa_handler = handle_resize_signal;
    sigaction(SIGWINCH, &resize_sa, NULL);
#endif
    const char *host = NULL, *port = NULL, *user = NULL, *pass = NULL;
    const char *provider = NULL;
    int use_ssl = 0, do_starttls = 0;
    const char *db_type_s = NULL, *db_name = NULL, *db_host = NULL, *db_user = NULL, *db_pass = NULL, *db_port = NULL;
    const char *group = NULL;
    long long read_article_number = 0;
    int read_article_requested = 0, include_article_body = 0, output_format_set = 0;
    const char *article_output_path = NULL, *article_output_format = "text";
    int headers_only = 1;
    long long limit = 0;
    int resume = 0; /* --resume: start at the last article already stored for the group */
    long long since_epoch = 0; /* --since: start at first article posted on/after this UTC time */
    int exact_article_target = 0; /* set when --articles / --count / -n is used */
    int progress_width = 24; /* default bar width */
    g_progress_mode = PROGRESS_ADAPTIVE;
    int show_speed = 0;
    int init_db = 0; /* create database if needed */
    int list_groups = 0; /* --list-groups: download, store and show every newsgroup, then exit */
    int remove_duplicates = 0; /* --remove-duplicates: dedupe articles, rebuild indexes, exit */
    int create_db_exit = 0; /* if --create-db used: create DB + schema then exit */
    int skeleton_db = 0; /* if --skeleton-db used: create skeleton DB with all defaults then exit */
    const char *conf_path = NULL; /* load settings */
    const char *write_conf_path = NULL; /* save settings */
    int confirm_db_defaults = 0; /* --confirm-db-defaults: ask before applying defaults stored in the database */
    int load_config = 0, load_config_db = 0; /* --load-config (file), --load-config-db (database): explicit reads */
    int save_config = 0, save_config_db = 0, no_config = 0; /* --save-config (file), --save-config-db (database), --no-config */
    int threads = 16; /* high-throughput multithreaded worker pool for both HEAD and XOVER */
    int batch_size = 500; /* large persistent OVER/XOVER ranges are normally fastest */
    int retries = 3; /* reconnect attempts for HEAD and XOVER */
    const char *log_path = NULL; /* optional log file */
    /* Track which flags were explicitly set on the CLI */
    int has_cli_host = 0, has_cli_port = 0, has_cli_ssl = 0, has_cli_starttls = 0;
    int has_cli_group = 0, has_cli_headers_only = 0, has_cli_limit = 0;
    int has_cli_progress_width = 0, has_cli_progress_mode = 0, has_cli_threads = 0, has_cli_retries = 0;
    /* HTML export options */
    int opt_export_html = 0; const char *opt_export_group = NULL; const char *opt_export_group_list = NULL; const char *opt_export_out = NULL;
    int i = 1;
    while (i < argc) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage_and_exit(argv[0], ERR_OK, NULL);
        }
        else if (strcmp(argv[i], "--version") == 0) {
#ifdef PACKAGE_VERSION
            printf("nntp2sql %s\n", PACKAGE_VERSION);
#else
            puts("nntp2sql " PACKAGE_VERSION);
#endif
            return 0;
        }
        else if (strcmp(argv[i], "--host") == 0) {
            host = require_arg(argv[0], argc, argv, &i, "--host", 0);
            has_cli_host = 1;
        }
        else if (strcmp(argv[i], "--provider") == 0) {
            provider = require_arg(argv[0], argc, argv, &i, "--provider", 0);
            if (strcasecmp(provider, "easynews") != 0 && strcasecmp(provider, "giganews") != 0)
                usage_and_exit(argv[0], ERR_ARGS, "--provider must be easynews or giganews");
        }
        else if (strcmp(argv[i], "--port") == 0) {
            port = require_arg(argv[0], argc, argv, &i, "--port", 0);
            parse_checked_int(argv[0], "--port", port, 1, 65535, ERR_ARGS);
            has_cli_port = 1;
        }
        else if (strcmp(argv[i], "--ssl") == 0) { use_ssl = 1; has_cli_ssl = 1; }
        else if (strcmp(argv[i], "--starttls") == 0) { do_starttls = 1; has_cli_starttls = 1; }
        else if (strcmp(argv[i], "--compress") == 0) { g_compress = 1; }
        else if (strcmp(argv[i], "--no-compress") == 0) { g_compress = 0; }
        else if (strcmp(argv[i], "--show-speed") == 0) { show_speed = 1; }
        else if (strcmp(argv[i], "--user") == 0) {
            user = require_arg(argv[0], argc, argv, &i, "--user", 0);
        }
        else if (strcmp(argv[i], "--pass") == 0) {
            pass = require_arg(argv[0], argc, argv, &i, "--pass", 1);
        }
        else if (strcmp(argv[i], "--db-type") == 0) {
            db_type_s = require_arg(argv[0], argc, argv, &i, "--db-type", 0);
        }
        else if (strcmp(argv[i], "--db-name") == 0) {
            db_name = require_arg(argv[0], argc, argv, &i, "--db-name", 0);
        }
        else if (strcmp(argv[i], "--db-host") == 0) {
            db_host = require_arg(argv[0], argc, argv, &i, "--db-host", 0);
        }
        else if (strcmp(argv[i], "--db-port") == 0) {
            db_port = require_arg(argv[0], argc, argv, &i, "--db-port", 0);
            parse_checked_int(argv[0], "--db-port", db_port, 1, 65535, ERR_ARGS);
        }
        else if (strcmp(argv[i], "--db-user") == 0) {
            db_user = require_arg(argv[0], argc, argv, &i, "--db-user", 0);
        }
        else if (strcmp(argv[i], "--db-pass") == 0) {
            db_pass = require_arg(argv[0], argc, argv, &i, "--db-pass", 1);
        }
        else if (strcmp(argv[i], "--group") == 0) {
            group = require_arg(argv[0], argc, argv, &i, "--group", 0);
            opt_export_group = group;
            has_cli_group = 1;
        }
        else if (strcmp(argv[i], "--read-article") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--read-article", 0);
            read_article_number = parse_checked_ll(argv[0], "--read-article", v, 1, LLONG_MAX, ERR_ARGS);
            read_article_requested = 1;
            g_read_article_mode = 1;
        }
        else if (strcmp(argv[i], "--read-body") == 0) { include_article_body = 1; }
        else if (strcmp(argv[i], "--output") == 0 || strcmp(argv[i], "--output-file") == 0) {
            article_output_path = require_arg(argv[0], argc, argv, &i, argv[i], 0);
        }
        else if (strcmp(argv[i], "--output-format") == 0) {
            article_output_format = require_arg(argv[0], argc, argv, &i, "--output-format", 0);
            if (strcmp(article_output_format, "text") != 0 && strcmp(article_output_format, "json") != 0)
                usage_and_exit(argv[0], ERR_ARGS, "--output-format must be text or json");
            output_format_set = 1;
        }
        else if (strcmp(argv[i], "--headers-only") == 0 || strcmp(argv[i], "--xover") == 0) {
            headers_only = 1;
            has_cli_headers_only = 1;
        }
        else if (strcmp(argv[i], "--no-headers-only") == 0 || strcmp(argv[i], "--full-headers") == 0) {
            headers_only = 0;
            has_cli_headers_only = 1;
        }
        else if (strcmp(argv[i], "--limit") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--limit", 0);
            limit = parse_checked_ll(argv[0], "--limit", v, 1, LLONG_MAX, ERR_ARGS);
            has_cli_limit = 1;
        }
        else if (strcmp(argv[i], "--articles") == 0 || strcmp(argv[i], "--count") == 0 ||
                 strcmp(argv[i], "--max-articles") == 0 || strcmp(argv[i], "-n") == 0) {
            const char *opt = argv[i];
            const char *v = require_arg(argv[0], argc, argv, &i, opt, 0);
            limit = parse_checked_ll(argv[0], opt, v, 1, LLONG_MAX, ERR_ARGS);
            exact_article_target = 1;
            has_cli_limit = 1;
        }
        else if (strcmp(argv[i], "--resume") == 0 || strcmp(argv[i], "--continue") == 0 || strcmp(argv[i], "--from-last") == 0) { resume = 1; }
        else if (strcmp(argv[i], "--since") == 0 || strcmp(argv[i], "--from-date") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--since", 0);
            since_epoch = parse_since_date(v);
            if (since_epoch < 0) usage_and_exit(argv[0], ERR_ARGS, "--since expects a real date as MMDDYYYY (e.g. 02221999)");
        }
        else if (strcmp(argv[i], "--progress-width") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--progress-width", 0);
            progress_width = parse_checked_int(argv[0], "--progress-width", v, 5, 200, ERR_ARGS);
            has_cli_progress_width = 1;
        }
        else if (strcmp(argv[i], "--progress-mode") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--progress-mode", 0);
            if (!progress_mode_parse(v, &g_progress_mode))
                usage_and_exit(argv[0], ERR_ARGS, "--progress-mode must be adaptive, compact, detailed, or off");
            has_cli_progress_mode = 1;
        }
        else if (strcmp(argv[i], "--remove-duplicates") == 0 || strcmp(argv[i], "--dedupe") == 0) { remove_duplicates = 1; }
        else if (strcmp(argv[i], "--list-groups") == 0 || strcmp(argv[i], "--all-groups") == 0) { list_groups = 1; }
        else if (strcmp(argv[i], "--init-db") == 0) { init_db = 1; }
        else if (strcmp(argv[i], "--create-db") == 0) { init_db = 1; create_db_exit = 1; }
        else if (strcmp(argv[i], "--skeleton-db") == 0 || strcmp(argv[i], "--create-skeleton-db") == 0 || strcmp(argv[i], "--skeleton") == 0) {
            init_db = 1;
            create_db_exit = 1;
            skeleton_db = 1;
        }
        else if (strcmp(argv[i], "--conf") == 0) {
            conf_path = require_arg(argv[0], argc, argv, &i, "--conf", 0);
        }
        else if (strcmp(argv[i], "--save-config") == 0) { save_config = 1; }
        else if (strcmp(argv[i], "--save-config-db") == 0) { save_config_db = 1; }
        else if (strcmp(argv[i], "--confirm-db-defaults") == 0 || strcmp(argv[i], "--ask-db-defaults") == 0) { confirm_db_defaults = 1; }
        else if (strcmp(argv[i], "--load-config") == 0 || strcmp(argv[i], "--read-config") == 0) { load_config = 1; }
        else if (strcmp(argv[i], "--load-config-db") == 0 || strcmp(argv[i], "--read-config-db") == 0) { load_config_db = 1; }
        else if (strcmp(argv[i], "--no-config") == 0) { no_config = 1; }
        else if (strcmp(argv[i], "--write-conf") == 0) {
            write_conf_path = require_arg(argv[0], argc, argv, &i, "--write-conf", 0);
        }
        else if (strcmp(argv[i], "--log") == 0) {
            log_path = require_arg(argv[0], argc, argv, &i, "--log", 0);
        }
        else if (strcmp(argv[i], "--verbose") == 0) { g_verbose = 1; }
        else if (strcmp(argv[i], "--threads") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--threads", 0);
            threads = parse_checked_int(argv[0], "--threads", v, 1, 64, ERR_ARGS);
            has_cli_threads = 1;
        }
        else if (strcmp(argv[i], "--batch-size") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--batch-size", 0);
            batch_size = parse_checked_int(argv[0], "--batch-size", v, 1, 500, ERR_ARGS);
        }
        else if (strcmp(argv[i], "--retries") == 0) {
            const char *v = require_arg(argv[0], argc, argv, &i, "--retries", 0);
            retries = parse_checked_int(argv[0], "--retries", v, 0, 10, ERR_ARGS);
            has_cli_retries = 1;
        }
        else if (strcmp(argv[i], "--upsert") == 0) { g_upsert = 1; }
        else if (strcmp(argv[i], "--update-only") == 0 || strcmp(argv[i], "--no-upsert") == 0) { g_upsert = 0; }
        else if (strcmp(argv[i], "--export-html") == 0) { opt_export_html = 1; }
        else if (strcmp(argv[i], "--export-html-out") == 0) {
            opt_export_out = require_arg(argv[0], argc, argv, &i, "--export-html-out", 0);
        }
        else if (strcmp(argv[i], "--group-list") == 0) {
            opt_export_group_list = require_arg(argv[0], argc, argv, &i, "--group-list", 0);
        }
        else {
            char msg[256];
            snprintf(msg, sizeof(msg), "unknown option '%s'", argv[i]);
            usage_and_exit(argv[0], ERR_ARGS, msg);
        }
        i++;
    }

