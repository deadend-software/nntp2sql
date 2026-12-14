/* CLI parsing and validation */
/* Full reference shown for a bare `nntp2sql`, --help and -h. Generated from structured text so every option and
 * its aliases sit on one line; @PROG@ is replaced with the program name. */
static const char *const HELP_LINES[] = {
    "nntp2sql - download Usenet (NNTP) article headers into a SQL database\n",
    "\n",
    "SYNOPSIS\n",
    "  @PROG@ --host HOST --db-type TYPE --db-name NAME --group GROUP [options]   download headers\n",
    "  @PROG@ --group GROUP --read-article NUMBER [--read-body] [output options]  read one NNTP article\n",
    "  @PROG@ --db-type TYPE --db-name NAME --group GROUP --resume                fetch only what is new\n",
    "  @PROG@ --host HOST --db-type TYPE --db-name NAME --list-groups             store the server's group list\n",
    "  @PROG@ --db-type TYPE --db-name NAME --load-config-db                      show a database's saved settings\n",
    "  @PROG@ --help                                                              show this reference\n",
    "\n",
    "Articles are fetched over NNTP and stored in SQLite, MySQL/MariaDB or PostgreSQL. Re-running is safe:\n",
    "each article is stored once per (group, article number), so fetching a range again updates rows instead\n",
    "of duplicating them. Bulk downloads store only headers; isotope-viewer fetches bodies and files on demand.\n",
    "Text metadata is kept as UTF-8; invalid legacy header bytes are converted to Windows-1252-compatible UTF-8.\n",
    "A single article can also be read directly from NNTP, with an optional body, without a database.\n",
    "\n",
    "NEWS SERVER (NNTP)\n",
    "  --host HOST                 News server to connect to (default: localhost).\n",
    "  --provider NAME             Select documented defaults for easynews or giganews. Easynews uses\n",
    "                              news.easynews.com and a 60-connection ceiling; Giganews uses\n",
    "                              news.giganews.com and a 20-connection ceiling (account-dependent).\n",
    "  --port PORT                 Server port (default: 563 with --ssl, otherwise 119). Easynews and\n",
    "                              Giganews support implicit TLS on 563/443 and plaintext NNTP on\n",
    "                              119/80/23; an explicit port overrides the provider preset.\n",
    "  --ssl                       Encrypt the whole connection with TLS from the start; use port 563 or 443.\n",
    "  --starttls                  Connect in plain text, then upgrade to TLS with the STARTTLS command.\n",
    "  --user USER                 Account name. Must be given together with --pass.\n",
    "  --pass PASS                 Account password. Must be given together with --user.\n",
    "                              After authentication, server CAPABILITIES are detected automatically so\n",
    "                              OVER/XOVER and optional DEFLATE compression are selected safely.\n",
    "\n",
    "DATABASE\n",
    "  --db-type TYPE              Required. sqlite, mysql, mariadb or postgres.\n",
    "  --db-name NAME              Required. Database name; for sqlite, the path of the database file.\n",
    "  --db-host HOST              MySQL/PostgreSQL server host (default: localhost).\n",
    "  --db-port PORT              MySQL/PostgreSQL server port (default: 3306 for MySQL, 5432 for\n",
    "                              PostgreSQL).\n",
    "  --db-user USER              Database user (default: root for MySQL, postgres for PostgreSQL).\n",
    "  --db-pass PASS              Database password (default: empty).\n",
    "\n",
    "WHAT TO DOWNLOAD\n",
    "  --group GROUP               Newsgroup to fetch, e.g. alt.binaries.sounds.lossless.jazz.\n",
    "  --read-article NUMBER       Read one article's full headers directly from NNTP; requires --group.\n",
    "  --read-body                 Also fetch and include its article body (only with --read-article).\n",
    "  --headers-only, --xover     Fetch overview headers using standard OVER when advertised, falling back\n",
    "                              to XOVER (default). Default is 500 articles per request; use --batch-size 1\n",
    "                              for one request per worker at a time.\n",
    "  --no-headers-only, --full-headers\n",
    "                              Fetch each article's full header individually with HEAD.\n",
    "  --limit N                   Fetch only the newest N articles of the group. Default: the whole group.\n",
    "  --articles N, --count N, --max-articles N, -n N\n",
    "                              Like --limit, but keep going until exactly N articles are stored, even\n",
    "                              when some article numbers are missing from the server.\n",
    "  --since MMDDYYYY, --from-date MMDDYYYY\n",
    "                              Start at the first article posted on or after this date, e.g. 10152026 for\n",
    "                              15 Oct 2026 (month, day, 4-digit year; must be a real date). Downloads\n",
    "                              upward from there; with --limit, N articles going forward. Useful on huge\n",
    "                              groups whose oldest articles have expired.\n",
    "  --resume, --continue, --from-last\n",
    "                              Continue where the last run stopped: start at the highest article number\n",
    "                              already stored for the group (that article is fetched again, which is\n",
    "                              harmless). Nothing stored yet: starts normally. If the stored numbers are\n",
    "                              beyond the server's range (a renumbered group) it warns and starts from\n",
    "                              the beginning. With --limit, takes N articles going forward from that\n",
    "                              point; with --since, starts at the later of the two.\n",
    "  --threads N                 Parallel server connections, 1-64 (default: 16). Requests are assigned\n",
    "                              simultaneously to independent workers; provider presets clamp Easynews\n",
    "                              to 60 and Giganews to 20 (your account may allow fewer).\n",
    "  --batch-size N              Headers per XOVER request, 1-500 (default: 500). Use 1 for one\n",
    "                              request per worker at a time; larger ranges are normally faster.\n",
    "  --compress                  After TLS/authentication, request standard NNTP COMPRESS DEFLATE when\n",
    "                              advertised. If unsupported, continue uncompressed. There is no separate\n",
    "                              provider-specific gzip-header command.\n",
    "  --no-compress               Do not request NNTP compression (useful when troubleshooting a server).\n",
    "  --retries N                 Reconnect attempts per failed request, 0-10 (default: 3).\n",
    "  --upsert                    Insert new articles and update existing ones (the default).\n",
    "  --update-only, --no-upsert  Only update articles that are already stored; never insert new ones.\n",
    "\n",
    "GROUP LIST AND MAINTENANCE (each of these does its job and exits)\n",
    "  --list-groups, --all-groups\n",
    "                              Download the server's complete newsgroup list (LIST ACTIVE), store every\n",
    "                              group in the database's groups table, print them, and exit. The article\n",
    "                              count stored is an estimate (high - low + 1) until headers are fetched.\n",
    "  --remove-duplicates, --dedupe\n",
    "                              Delete duplicate articles (same article number, or same Message-ID, within\n",
    "                              a group), keeping the oldest row, then rebuild the unique index.\n",
    "                              Cross-posts in different groups are kept. Run it on databases made by\n",
    "                              older versions.\n",
    "  --export-html               Write the stored articles of a group to an HTML page instead of\n",
    "                              downloading. Needs --export-html-out and --group (or --group-list).\n",
    "  --export-html-out PATH      Output file for --export-html (a directory when exporting a group list).\n",
    "  --group-list FILE           Text file with one group name per line ('#' or ';' start a comment). Used\n",
    "                              by --export-html and --skeleton-db.\n",
    "\n",
    "CREATING A DATABASE\n",
    "  --init-db                   Create the tables and record the server settings. A missing MySQL/MariaDB\n",
    "                              database is created; a SQLite file is created on first use; a PostgreSQL\n",
    "                              database must already exist. Continues with the download if --group is\n",
    "                              given, otherwise exits after initializing.\n",
    "  --create-db                 Create the database and tables, then exit without downloading.\n",
    "  --skeleton-db, --create-skeleton-db, --skeleton\n",
    "                              Create the database, tables, settings and group rows, then exit.\n",
    "\n",
    "SAVED SETTINGS\n",
    "Your options can be saved to a FILE (~/.config/nntp2sql/nntp2sql.conf) and/or into the DATABASE itself,\n",
    "in a table named after it (database news0 -> table news0_settings). The two are independent. Both hold\n",
    "passwords in plain text; the file is created readable only by you.\n",
    "\n",
    "  --save-config               Save this run's server, login, database, threads, retries and other\n",
    "                              options to the file, then exit. Does not touch any database.\n",
    "                              isotope-viewer uses the file as its defaults.\n",
    "  --save-config-db            Save the same options into the database's settings table, then exit. Needs\n",
    "                              --db-type and --db-name; does not write the file. isotope-viewer applies\n",
    "                              them when it opens that database. Give both save options to do both.\n",
    "  --load-config, --read-config\n",
    "                              Read the saved file (or the one named by --conf) and print what it\n",
    "                              contains, passwords hidden. Fails if the file is missing. Applies even\n",
    "                              with --no-config.\n",
    "  --load-config-db, --read-config-db\n",
    "                              Read the settings stored in a database and print what would change. The\n",
    "                              database must be named on the command line with --db-name (e.g. --db-type\n",
    "                              mysql --db-name news0), not just taken from a config file. Applied without\n",
    "                              a prompt unless --confirm-db-defaults is also given. Fails if it has no\n",
    "                              stored settings.\n",
    "                              By themselves the two load options just show the settings and exit. Add\n",
    "                              any option that asks for work (--group, --limit, --since, --resume,\n",
    "                              --list-groups, ...) and they read the settings and then do that work. For\n",
    "                              example: --db-type mysql --db-name news0 --load-config-db --group\n",
    "                              alt.test. Combined with a save option they copy between the two places and\n",
    "                              exit: --load-config-db --save-config (database -> file), --load-config\n",
    "                              --save-config-db (file -> database).\n",
    "  --confirm-db-defaults, --ask-db-defaults\n",
    "                              Before fetching, show the defaults stored in the database (server, login,\n",
    "                              threads, group, ...) that would change this run, with the current value\n",
    "                              beside each (passwords as ********), and ask [y/N] before applying them.\n",
    "                              Without this option stored defaults are applied automatically. Needs a\n",
    "                              terminal; when stdin is not interactive they are skipped instead of\n",
    "                              waiting.\n",
    "  --no-config                 Ignore the saved file for this run.\n",
    "  --conf FILE                 Read options from FILE (key=value lines) instead of the default saved\n",
    "                              file.\n",
    "  --write-conf FILE           Write the current options to FILE and exit.\n",
    "\n",
    "  Precedence: command-line options always win. Below that, server, port, group, threads and similar\n",
    "  settings stored in the database override the config file, while the NNTP login (--user/--pass) from\n",
    "  the config file wins over the one stored in the database. Built-in defaults apply to anything unset.\n",
    "  The saved file is read automatically when it exists (--no-config skips it). Config keys: host port ssl\n",
    "  starttls user pass db_type db_name db_host db_port db_user db_pass group headers_only limit\n",
    "  progress_width progress_mode threads retries. Provider, batch size and compression are command-line options.\n",
    "\n",
    "OUTPUT\n",
    "  --output FILE, --output-file FILE\n",
    "                              Save --read-article output to a file instead of standard output.\n",
    "  --output-format text|json   Select --read-article output format (default: text).\n",
    "  --progress-width N          Preferred progress-bar width, 5-200 (default: 24); adapts to the\n",
    "                              current terminal width and redraws after resize.\n",
    "  --progress-mode MODE        adaptive (default), compact, detailed, or off.\n",
    "  --show-speed                Print average article and byte speeds at the end of each group.\n",
    "  --verbose                   Print informational messages as well as warnings and errors.\n",
    "  --log FILE                  Also append log messages to FILE.\n",
    "  --version                   Print the nntp2sql version and exit.\n",
    "  --help, -h                  Show this reference. Running with no arguments does the same.\n",
    "\n",
    "Ctrl+C requests a clean stop: workers unwind, stored progress is committed, and the process exits with\n",
    "code 130.\n",
    "\n",
    "EXIT CODES\n",
    "  0 success      2 bad arguments      3 bad config file or missing saved settings      130 stopped with Ctrl+C\n",
    "  10-15 network, TLS, NNTP greeting/command or login error      20-22 database connect, schema or statement error\n",
    "  30 runtime error, or a download that finished with failed requests or writes\n",
    "\n",
    "ERROR HANDLING\n",
    "  Argument and configuration errors include the option, file and line where possible and exit 2 or 3.\n",
    "  Network, TLS/authentication and database failures retain the separate exit-code ranges above.\n",
    "  Individual missing or failed article requests are retried and reported; a run with failed requests\n",
    "  or writes exits 30 even when other articles were stored successfully. --log is append-only and a\n",
    "  log-open/write failure is fatal instead of being silently ignored. Ctrl+C commits completed work,\n",
    "  closes connections, and exits 130. Passwords are masked in summaries but saved in plain text.\n",
    "\n",
    "EXAMPLES\n",
    "  Newest 5000 articles of a group into a local SQLite file:\n",
    "    @PROG@ --host news.example.com --ssl --user me --pass secret \\\n",
    "        --db-type sqlite --db-name news.db --init-db --group alt.test --limit 5000 --headers-only\n",
    "\n",
    "  Read article 12345's headers from a server configured in the saved config file:\n",
    "    @PROG@ --group alt.test --read-article 12345\n",
    "\n",
    "  Save the complete article as JSON, including its body:\n",
    "    @PROG@ --db-type sqlite --db-name news.db --load-config-db --group alt.test \\\n",
    "        --read-article 12345 --read-body --output-format json --output article.json\n",
    "\n",
    "  Everything since 15 Oct 2026 into MySQL, then later only what is new:\n",
    "    @PROG@ --host news.example.com --ssl --user me --pass secret \\\n",
    "        --db-type mysql --db-name news0 --db-user root --init-db --group alt.test --since 10152026\n",
    "    @PROG@ --host news.example.com --ssl --user me --pass secret \\\n",
    "        --db-type mysql --db-name news0 --db-user root --group alt.test --resume\n",
    "\n",
    "  Save the settings into the database once, then use them (only the group is named):\n",
    "    @PROG@ --host news.example.com --ssl --user me --pass secret --threads 8 \\\n",
    "        --db-type mysql --db-name news0 --db-user root --save-config-db\n",
    "    @PROG@ --db-type mysql --db-name news0 --db-user root --load-config-db --group alt.test --resume\n",
    "\n",
    "  List every group on the server, remove duplicates, show what a database saved:\n",
    "    @PROG@ --host news.example.com --ssl --user me --pass secret \\\n",
    "        --db-type sqlite --db-name news.db --init-db --list-groups\n",
    "    @PROG@ --db-type mysql --db-name news0 --db-user root --remove-duplicates\n",
    "    @PROG@ --db-type mysql --db-name news0 --db-user root --load-config-db\n",
    "\n",
    "FILES\n",
    "  ~/.config/nntp2sql/nntp2sql.conf\n",
    "                              Saved options (--save-config). $XDG_CONFIG_HOME is honoured.\n",
    "  ~/.config/nntp2sql/viewer.ini\n",
    "                              isotope-viewer's own remembered settings.\n",
    "  <database>_settings         Table inside each database holding its saved options (--save-config-db),\n",
    "                              e.g. news0_settings. A shared table called \"settings\" from older versions\n",
    "                              is copied across on first use.\n",
    "\n",
    "COMPANION PROGRAMS (each has its own icon and man page)\n",
    "  isotope-viewer (" PACKAGE_VERSION ") GTK4 reader for what nntp2sql stored. Headers stream into the list with\n",
    "                              progress and a Stop loading control. Settings have their own window;\n",
    "                              search combines space-separated AND terms, exclusions and filename-only\n",
    "                              file: terms; the optional likely-spam filter is heuristic. Multi-file\n",
    "                              queues download concurrently.\n",
    "                              Text posts are shown as an expandable References-based tree, with replies\n",
    "                              nested beneath their parent and article metadata plus type icons in each row.\n",
    "                              Read article opens a window with the text and any image it carries, from\n",
    "                              which you can reply (NNTP POST, always confirmed first). yEnc files are\n",
    "                              queued and downloaded; a file is saved only when every part is present and\n",
    "                              its sizes and CRC32 check out, so files with missing parts are refused,\n",
    "                              never saved partly.\n",
    "  hydrogen-group-viewer (" PACKAGE_VERSION ") GTK4 list of the groups table (see --list-groups), with filtering and\n",
    "                              sorting.\n",
    "  nntp2sql is " PACKAGE_VERSION ". Both viewers detect nntp2sql databases (news0, news1, ...) on SQLite, MySQL and PostgreSQL\n",
    "  start from the saved settings.\n",
    "\n",
    "KNOWN ISSUES AND LIMITS\n",
    "  - Without --limit, --articles, --since or --resume, a group is read from its OLDEST article number\n",
    "    upward. On large binary groups the oldest articles have usually expired on the server, so the early\n",
    "    run is mostly 'missing'. Use --since, --limit or --resume to start where articles still exist.\n",
    "  - --since finds its start with a binary search on article dates, so it assumes dates rise roughly with\n",
    "    article numbers; a few badly dated posts can move the start slightly. It needs the server's XOVER.\n",
    "  - Article numbers on some servers are sparse; the group's article count is then only an estimate.\n",
    "  - Isotope retains the selected group's headers in memory. Loading very large groups can take time;\n",
    "    progress is streamed and Stop loading cancels the active read. MySQL uses its stored group count as\n",
    "    an estimate rather than running a costly full count before loading.\n",
    "  - Isotope's optional spam filter is heuristic and may hide wanted posts.\n",
    "  - Headers that are not valid UTF-8 are converted assuming Windows-1252, which is right for most old\n",
    "    newsreaders but can mis-render other legacy encodings.\n",
    "  - --save-config and --save-config-db keep the NNTP and database passwords in plain text.\n",
    "  - --init-db cannot create a PostgreSQL database; create it first. PostgreSQL is the least exercised\n",
    "    backend. --write-conf and --save-config exit before connecting to anything.\n",
    "  - Only headers are downloaded, never article bodies; use isotope-viewer to read bodies and fetch\n",
    "    files.\n",
    "\n",
    "See also: nntp2sql(1), isotope-viewer(1), hydrogen-group-viewer(1).\n",
    NULL
};
static void print_full_help(const char *prog) {
    for (const char *const *line = HELP_LINES; *line; ++line) {
        const char *p = *line, *at;
        while ((at = strstr(p, "@PROG@"))) { fwrite(p, 1, (size_t)(at - p), stdout); fputs(prog, stdout); p = at + 6; }
        fputs(p, stdout);
    }
}

static void usage_and_exit(const char *prog, AppError code, const char *detail) {
    if (code == ERR_OK) {
        print_full_help(prog);
    } else {
        fprintf(stderr, "Usage: %s --host HOST --db-type {sqlite|mariadb|mysql|postgres} --db-name NAME --group GROUP [options]\n"
                        "Run '%s --help' for a description of every option.\n", prog, prog);
        fprintf(stderr, "Error (code %d): %s\n", code, describe_error(code));
        if (detail && *detail) fprintf(stderr, "Details: %s\n", detail);
    }
    log_close();
    exit(code);
}

static const char *require_arg(const char *prog, int argc, char **argv, int *idx, const char *opt, int allow_empty) {
    if (*idx + 1 >= argc) {
        char msg[256];
        snprintf(msg, sizeof(msg), "option '%s' requires a value", opt);
        usage_and_exit(prog, ERR_ARGS, msg);
    }
    const char *val = argv[++(*idx)];
    if (!allow_empty && (!val || val[0] == '\0')) {
        char msg[256];
        snprintf(msg, sizeof(msg), "option '%s' cannot be empty", opt);
        usage_and_exit(prog, ERR_ARGS, msg);
    }
    if (!allow_empty && val[0] == '-' && val[1] == '-' && val[2] != '\0') {
        char msg[256];
        snprintf(msg, sizeof(msg), "option '%s' requires a value (got flag '%s')", opt, val);
        usage_and_exit(prog, ERR_ARGS, msg);
    }
    return val;
}

static int parse_checked_int(const char *prog, const char *opt_name, const char *val, int min_v, int max_v, AppError err_code) {
    if (!val || !*val) {
        char msg[256];
        snprintf(msg, sizeof(msg), "invalid empty integer for %s (expected %d..%d)", opt_name, min_v, max_v);
        if (err_code == ERR_CONFIG) fatal(ERR_CONFIG, "%s", msg);
        usage_and_exit(prog, err_code, msg);
    }
    errno = 0;
    char *end = NULL;
    long v = strtol(val, &end, 10);
    if (errno == ERANGE || !end || *end != '\0' || v < min_v || v > max_v) {
        char msg[256];
        snprintf(msg, sizeof(msg), "invalid value '%s' for %s (expected integer in range %d..%d)", val, opt_name, min_v, max_v);
        if (err_code == ERR_CONFIG) fatal(ERR_CONFIG, "%s", msg);
        usage_and_exit(prog, err_code, msg);
    }
    return (int)v;
}

static long long parse_checked_ll(const char *prog, const char *opt_name, const char *val, long long min_v, long long max_v, AppError err_code) {
    if (!val || !*val) {
        char msg[256];
        snprintf(msg, sizeof(msg), "invalid empty integer for %s (expected %lld..%lld)", opt_name, min_v, max_v);
        if (err_code == ERR_CONFIG) fatal(ERR_CONFIG, "%s", msg);
        usage_and_exit(prog, err_code, msg);
    }
    errno = 0;
    char *end = NULL;
    long long v = strtoll(val, &end, 10);
    if (errno == ERANGE || !end || *end != '\0' || v < min_v || v > max_v) {
        char msg[256];
        snprintf(msg, sizeof(msg), "invalid value '%s' for %s (expected integer in range %lld..%lld)", val, opt_name, min_v, max_v);
        if (err_code == ERR_CONFIG) fatal(ERR_CONFIG, "%s", msg);
        usage_and_exit(prog, err_code, msg);
    }
    return v;
}

static int has_whitespace_or_ctrl(const char *s) {
    if (!s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p <= 0x20 || *p == 0x7f) return 1;
    }
    return 0;
}

/* Simple key=value config file loader */
static void trim(char *s) {
    char *p = s; while (*p && isspace((unsigned char)*p)) p++; if (p!=s) memmove(s,p,strlen(p)+1);
    size_t n = strlen(s); while (n && isspace((unsigned char)s[n-1])) s[--n] = '\0';
}

static int load_conf(const char *prog, const char *path,
                     const char **host, const char **port, int *use_ssl, int *do_starttls,
                     const char **user, const char **pass,
                     const char **db_type_s, const char **db_name, const char **db_host,
                     const char **db_port, const char **db_user, const char **db_pass,
                     const char **group, int *headers_only, long long *limit, int *progress_width,
                     ProgressMode *progress_mode,
                     int *threads, int *retries,
                     int has_cli_ssl, int has_cli_starttls, int has_cli_headers_only,
                     int has_cli_limit, int has_cli_progress_width, int has_cli_progress_mode,
                     int has_cli_threads, int has_cli_retries) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fatal(ERR_CONFIG, "Could not open configuration file '%s': %s", path, strerror(errno));
    }
    char line[1024];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        trim(line);
        if (!*line || *line=='#' || *line==';') continue;
        char *eq = strchr(line,'=');
        if (!eq) {
            fclose(f);
            fatal(ERR_CONFIG, "Malformed configuration line %d in '%s' (missing '=')", lineno, path);
        }
        *eq='\0'; char *key=line; char *val=eq+1; trim(key); trim(val);
        if (!*key) {
            fclose(f);
            fatal(ERR_CONFIG, "Empty key on line %d in '%s'", lineno, path);
        }
        if (strcasecmp(key,"host")==0) { if (!*host) *host = strdup(val); }
        else if (strcasecmp(key,"port")==0) {
            parse_checked_int(prog, "config port", val, 1, 65535, ERR_CONFIG);
            if (!*port) *port = strdup(val);
        }
        else if (strcasecmp(key,"ssl")==0) {
            int v = parse_checked_int(prog, "config ssl", val, 0, 1, ERR_CONFIG);
            if (!has_cli_ssl) *use_ssl = v;
        }
        else if (strcasecmp(key,"starttls")==0) {
            int v = parse_checked_int(prog, "config starttls", val, 0, 1, ERR_CONFIG);
            if (!has_cli_starttls) *do_starttls = v;
        }
        else if (strcasecmp(key,"user")==0) { if (!*user && *val) *user = strdup(val); }
        else if (strcasecmp(key,"pass")==0) { if (!*pass) *pass = strdup(val); }
        else if (strcasecmp(key,"db_type")==0 || strcasecmp(key,"db-type")==0) { if (!*db_type_s) *db_type_s = strdup(val); }
        else if (strcasecmp(key,"db_name")==0 || strcasecmp(key,"db-name")==0) { if (!*db_name) *db_name = strdup(val); }
        else if (strcasecmp(key,"db_host")==0 || strcasecmp(key,"db-host")==0) { if (!*db_host) *db_host = strdup(val); }
        else if (strcasecmp(key,"db_port")==0 || strcasecmp(key,"db-port")==0) {
            parse_checked_int(prog, "config db_port", val, 1, 65535, ERR_CONFIG);
            if (!*db_port) *db_port = strdup(val);
        }
        else if (strcasecmp(key,"db_user")==0 || strcasecmp(key,"db-user")==0) { if (!*db_user) *db_user = strdup(val); }
        else if (strcasecmp(key,"db_pass")==0 || strcasecmp(key,"db-pass")==0) { if (!*db_pass) *db_pass = strdup(val); }
        else if (strcasecmp(key,"group")==0) { if (!*group && *val) *group = strdup(val); }
        else if (strcasecmp(key,"headers_only")==0 || strcasecmp(key,"headers-only")==0) {
            int v = parse_checked_int(prog, "config headers_only", val, 0, 1, ERR_CONFIG);
            if (!has_cli_headers_only) *headers_only = v;
        }
        else if (strcasecmp(key,"limit")==0 || strcasecmp(key,"articles")==0 || strcasecmp(key,"count")==0) {
            long long v = parse_checked_ll(prog, "config limit", val, 0, LLONG_MAX, ERR_CONFIG);
            if (!has_cli_limit) *limit = v;
        }
        else if (strcasecmp(key,"progress_width")==0 || strcasecmp(key,"progress-width")==0) {
            int v = parse_checked_int(prog, "config progress_width", val, 5, 200, ERR_CONFIG);
            if (!has_cli_progress_width) *progress_width = v;
        }
        else if (strcasecmp(key,"progress_mode")==0 || strcasecmp(key,"progress-mode")==0) {
            ProgressMode mode;
            if (!progress_mode_parse(val, &mode))
                fatal(ERR_CONFIG, "Invalid progress_mode '%s' in '%s' (expected adaptive, compact, detailed, or off)", val, path);
            if (!has_cli_progress_mode) *progress_mode = mode;
        }
        else if (strcasecmp(key,"threads")==0) {
            int v = parse_checked_int(prog, "config threads", val, 1, 64, ERR_CONFIG);
            if (!has_cli_threads) *threads = v;
        }
        else if (strcasecmp(key,"retries")==0) {
            int v = parse_checked_int(prog, "config retries", val, 0, 10, ERR_CONFIG);
            if (!has_cli_retries) *retries = v;
        }
        else {
            fclose(f);
            fatal(ERR_CONFIG, "Unknown configuration key '%s' on line %d in '%s'", key, lineno, path);
        }
    }
    fclose(f);
    return 1;
}

/* Default per-user config file shared with isotope-viewer: $XDG_CONFIG_HOME or ~/.config. */
static char *default_conf_path(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char buf[PATH_MAX];
    if (xdg && *xdg) snprintf(buf, sizeof(buf), "%s/nntp2sql/nntp2sql.conf", xdg);
    else if (home && *home) snprintf(buf, sizeof(buf), "%s/.config/nntp2sql/nntp2sql.conf", home);
    else return NULL;
    return strdup(buf);
}

static void make_parent_dirs(const char *path) {
    char *copy = strdup(path);
    if (!copy) return;
    for (char *p = copy + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        (void)mkdir(copy, 0700);
        *p = '/';
    }
    free(copy);
}

/* True when argv asks for real work (a group, limits, --since, --list-groups, ...) rather than only naming
 * the connection, the config, or output options. A bare --load-config/--load-config-db shows settings and
 * stops; combined with work it reads the settings and then does that work. */
/* True if the exact option appears on the command line itself (not merely supplied by a config file). */
static int args_has_option(int argc, char **argv, const char *option) {
    for (int i = 1; i < argc; ++i) if (strcmp(argv[i], option) == 0) return 1;
    return 0;
}

static int args_request_work(int argc, char **argv) {
    static const char *neutral[] = {
        "--host", "--provider", "--port", "--ssl", "--starttls", "--user", "--pass", "--db-type", "--db-name", "--db-host",
        "--db-port", "--db-user", "--db-pass", "--conf", "--no-config", "--load-config", "--read-config",
        "--load-config-db", "--read-config-db", "--confirm-db-defaults", "--ask-db-defaults", "--progress-width",
        "--progress-mode",
        "--batch-size", "--compress", "--no-compress", "--verbose", "--log", "--help", "-h",
        "--read-body", "--output", "--output-file", "--output-format", NULL};
    for (int i = 1; i < argc; ++i) {
        if (argv[i][0] != '-' || !argv[i][1]) continue; /* a value, not an option */
        int known = 0;
        for (int k = 0; neutral[k]; ++k) if (strcmp(argv[i], neutral[k]) == 0) { known = 1; break; }
        if (!known) return 1;
    }
    return 0;
}

/* Prints the settings read from a config file, hiding passwords. */
static void print_conf_summary(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    printf("Read settings from %s:\n", path);
    char line[1024];
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        line[strcspn(line, "\r\n")] = '\0';
        if (!*line || *line == '#' || !eq) continue;
        *eq = '\0';
        int secret = strcmp(line, "pass") == 0 || strcmp(line, "db_pass") == 0;
        printf("  %-16s %s\n", line, secret && eq[1] ? "********" : eq + 1);
        n++;
    }
    fclose(f);
    printf("%d settings read.\n", n);
}

static int write_conf(const char *path,
                      const char *host, const char *port, int use_ssl, int do_starttls,
                      const char *user, const char *pass,
                      const char *db_type_s, const char *db_name, const char *db_host,
                      const char *db_port, const char *db_user, const char *db_pass,
                      const char *group, int headers_only, long long limit, int progress_width,
                      ProgressMode progress_mode, int threads, int retries) {
    /* The file holds passwords: create it private (0600) and tighten an existing one too. */
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) { if (fd >= 0) close(fd); warnf("Could not write conf: %s", path); return 0; }
    (void)fchmod(fd, 0600);
    fprintf(f,"# nntp2sql configuration\n");
    if (host) fprintf(f,"host=%s\n", host);
    if (port) fprintf(f,"port=%s\n", port);
    fprintf(f,"ssl=%d\n", use_ssl);
    fprintf(f,"starttls=%d\n", do_starttls);
    if (user) fprintf(f,"user=%s\n", user);
    if (pass) fprintf(f,"pass=%s\n", pass);
    if (db_type_s) fprintf(f,"db_type=%s\n", db_type_s);
    if (db_name) fprintf(f,"db_name=%s\n", db_name);
    if (db_host) fprintf(f,"db_host=%s\n", db_host);
    if (db_port) fprintf(f,"db_port=%s\n", db_port);
    if (db_user) fprintf(f,"db_user=%s\n", db_user);
    if (db_pass) fprintf(f,"db_pass=%s\n", db_pass);
    if (group) fprintf(f,"group=%s\n", group);
    fprintf(f,"headers_only=%d\n", headers_only);
    fprintf(f,"limit=%lld\n", limit);
    fprintf(f,"progress_width=%d\n", progress_width);
    fprintf(f,"progress_mode=%s\n", progress_mode_name(progress_mode));
    fprintf(f,"threads=%d\n", threads);
    fprintf(f,"retries=%d\n", retries);
    int failed = ferror(f);
    int saved_errno = failed && errno ? errno : 0;
    if (fclose(f) != 0) {
        failed = 1;
        if (!saved_errno && errno) saved_errno = errno;
    }
    if (failed) errno = saved_errno ? saved_errno : EIO;
    return !failed;
}

static void report_interrupt_and_exit(DB *db, Conn *c, long long missing) {
    if (!g_stop_requested) return;
    fprintf(stdout, "\nDownload interrupted (Ctrl+C): %lld SQL records updated (%lld articles/headers stored, %lld group records updated, %lld missing)\n",
            (long long)g_sql_records_updated, (long long)g_articles_updated, (long long)g_groups_updated, missing);
    fflush(stdout);
    if (c) conn_cleanup(c);
    if (db) db_close(db);
    log_close();
    exit(128 + (g_stop_signal ? (int)g_stop_signal : SIGINT));
}

/* Wraps bulk group inserts in one transaction; per-row commits on 100k+ groups are very slow. */
static void db_begin_bulk(DB *db) {
    if (db->type == DB_SQLITE) sqlite3_exec(db->sqlite, "BEGIN", NULL, NULL, NULL);
    else if (db->type == DB_MYSQL) (void)mysql_query(db->mysql, "START TRANSACTION");
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) PQclear(PQexec((PGconn *)db->impl, "BEGIN"));
#endif
}
static void db_commit_bulk(DB *db) {
    if (db->type == DB_SQLITE) sqlite3_exec(db->sqlite, "COMMIT", NULL, NULL, NULL);
    else if (db->type == DB_MYSQL) (void)mysql_query(db->mysql, "COMMIT");
#ifdef HAVE_PQ
    else if (db->type == DB_POSTGRES) PQclear(PQexec((PGconn *)db->impl, "COMMIT"));
#endif
}

/* --list-groups: downloads the server's full newsgroup list (LIST ACTIVE, falling back to LIST),
 * stores every group in the groups table, and prints them. The server gives only the low/high
 * article numbers, so the stored article_count is the estimate high-low+1 until headers are fetched. */
static void list_all_groups(DB *db, const char *host, const char *port, int use_ssl, int do_starttls,
                            const char *user, const char *pass) {
    Conn c;
    conn_init(&c);
    c.sock = tcp_connect(host, port);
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
    if (conn_readline(&c, line, sizeof(line)) <= 0) fatal(ERR_NNTP_GREETING, "No greeting from server");
    if (atoi(line) >= 400) fatal(ERR_NNTP_GREETING, "Server error: %s", line);
    if (do_starttls && !use_ssl) {
        int rc = nntp_starttls(&c);
        if (rc < 200 || rc >= 300) fatal(ERR_TLS, "STARTTLS failed: %d", rc);
        if (!conn_starttls(&c)) fatal(ERR_TLS, "TLS handshake failed");
    }
    if (user && pass) {
        int rc = nntp_auth(&c, user, pass);
        if (rc >= 400) fatal(ERR_AUTH, "AUTH failed: %d", rc);
    }

    char *list = NULL;
    const char *cmds[] = {"LIST ACTIVE", "LIST"};
    for (int i = 0; i < 2 && !list && !g_stop_requested; ++i) {
        infof("Requesting newsgroup list (%s)...", cmds[i]);
        fprintf(stderr, "Downloading group list...\n");
        if (conn_sendf(&c, "%s", cmds[i]) <= 0 || conn_readline(&c, line, sizeof(line)) <= 0)
            fatal(ERR_NNTP_CMD, "%s failed: no response", cmds[i]);
        if (atoi(line) == 215) list = conn_read_multiline(&c);
        else infof("%s rejected: %s", cmds[i], line);
    }
    if (g_stop_requested) { conn_cleanup(&c); report_interrupt_and_exit(db, NULL, 0); }
    if (!list) fatal(ERR_NNTP_CMD, "Server did not provide a newsgroup list");

    long long stored = 0;
    db_begin_bulk(db);
    char *save = NULL;
    for (char *l = strtok_r(list, "\n", &save); l && !g_stop_requested; l = strtok_r(NULL, "\n", &save)) {
        char name[512], status[32] = "";
        long long high = 0, low = 0;
        size_t n = strlen(l);
        while (n && (l[n-1] == '\r' || l[n-1] == ' ')) l[--n] = '\0';
        if (sscanf(l, "%511s %lld %lld %31s", name, &high, &low, status) < 3) continue;
        long long count = (high >= low && high > 0) ? high - low + 1 : 0;
        db_insert_group(db, name, count, low, high);
        printf("%-60s %14lld %14lld  %s\n", name, low, high, status);
        stored++;
    }
    db_commit_bulk(db);
    free(list);
    conn_cleanup(&c);
    printf("\n%lld newsgroups downloaded and stored in the database\n", stored);
    fflush(stdout);
    if (g_stop_requested) report_interrupt_and_exit(db, NULL, 0);
}

