static int valid_config(const Config *c, char *error, size_t error_cap) {
    long long port;
    if (strcmp(c->progress_mode, "adaptive") && strcmp(c->progress_mode, "compact") &&
        strcmp(c->progress_mode, "detailed") && strcmp(c->progress_mode, "off")) {
        snprintf(error, error_cap, "Choose adaptive, compact, detailed, or off for progress mode.");
        return 0;
    }
    if (!*c->host || !*c->group || !*c->db_name || !*c->db_type) {
        snprintf(error, error_cap, "Set the NNTP server, group, database engine, and database name first.");
        return 0;
    }
    if (strpbrk(c->host, " \t\r\n") || strpbrk(c->group, " \t\r\n") ||
        (*c->db_host && strpbrk(c->db_host, " \t\r\n"))) {
        snprintf(error, error_cap, "Server, database host, and group names cannot contain whitespace.");
        return 0;
    }
    if (!parse_integer(c->port, 1, 65535, &port)) {
        snprintf(error, error_cap, "NNTP port must be between 1 and 65535.");
        return 0;
    }
    if ((*c->user && !*c->pass) || (!*c->user && *c->pass)) {
        snprintf(error, error_cap, "Enter both NNTP username and password, or leave both blank.");
        return 0;
    }
    if (c->security < 0 || c->security > 2) {
        snprintf(error, error_cap, "Choose a valid security mode.");
        return 0;
    }
    if (strcmp(c->db_type, "sqlite") && strcmp(c->db_type, "mysql") &&
        strcmp(c->db_type, "mariadb") && strcmp(c->db_type, "postgres")) {
        snprintf(error, error_cap, "Choose sqlite, mysql, mariadb, or postgres.");
        return 0;
    }
    if (strcmp(c->db_type, "sqlite") && *c->db_port &&
        !parse_integer(c->db_port, 1, 65535, &port)) {
        snprintf(error, error_cap, "Database port must be between 1 and 65535.");
        return 0;
    }
    return 1;
}

static int valid_database_profile(const Config *c, char *error, size_t error_cap) {
    long long port;
    if (strcmp(c->progress_mode, "adaptive") && strcmp(c->progress_mode, "compact") &&
        strcmp(c->progress_mode, "detailed") && strcmp(c->progress_mode, "off")) {
        snprintf(error, error_cap, "Choose adaptive, compact, detailed, or off for progress mode.");
        return 0;
    }
    if (!*c->db_name || !*c->db_type) {
        snprintf(error, error_cap, "Set the database engine and database name first.");
        return 0;
    }
    if ((*c->user && !*c->pass) || (!*c->user && *c->pass)) {
        snprintf(error, error_cap, "Enter both NNTP username and password, or leave both blank.");
        return 0;
    }
    if (*c->db_host && strpbrk(c->db_host, " \t\r\n")) {
        snprintf(error, error_cap, "Database host cannot contain whitespace.");
        return 0;
    }
    if (strcmp(c->db_type, "sqlite") && strcmp(c->db_type, "mysql") &&
        strcmp(c->db_type, "mariadb") && strcmp(c->db_type, "postgres")) {
        snprintf(error, error_cap, "Choose sqlite, mysql, mariadb, or postgres.");
        return 0;
    }
    if (strcmp(c->db_type, "sqlite") && *c->db_port &&
        !parse_integer(c->db_port, 1, 65535, &port)) {
        snprintf(error, error_cap, "Database port must be between 1 and 65535.");
        return 0;
    }
    return 1;
}

static int discover_backend(const char *argv0, char *backend, size_t cap) {
    const char *slash = strrchr(argv0, '/');
    if (!slash) return copy_value(backend, cap, "nntp2sql");
    size_t prefix = (size_t)(slash - argv0);
    int n = snprintf(backend, cap, "%.*s/nntp2sql", (int)prefix, argv0);
    if (n >= 0 && (size_t)n < cap && access(backend, X_OK) == 0) return 1;
    return copy_value(backend, cap, "nntp2sql");
}

static int execute_backend(const char *backend, char *const *child_argv, char *status) {
    if (access(backend, X_OK) != 0 && strchr(backend, '/')) {
        set_status(status, "Cannot execute %s: %s", backend, strerror(errno));
        return 0;
    }

    fflush(NULL);
    endwin();
    struct sigaction ignore_action, default_action, old_action;
    memset(&ignore_action, 0, sizeof(ignore_action));
    ignore_action.sa_handler = SIG_IGN;
    sigemptyset(&ignore_action.sa_mask);
    sigaction(SIGINT, &ignore_action, &old_action);

    pid_t pid = fork();
    if (pid == 0) {
        memset(&default_action, 0, sizeof(default_action));
        default_action.sa_handler = SIG_DFL;
        sigemptyset(&default_action.sa_mask);
        sigaction(SIGINT, &default_action, NULL);
        if (strchr(backend, '/')) execv(backend, child_argv);
        else execvp(backend, child_argv);
        dprintf(STDERR_FILENO, "tetra: cannot start nntp2sql: %s\n", strerror(errno));
        _exit(127);
    }
    int wait_status = 0;
    if (pid < 0) {
        set_status(status, "Cannot start nntp2sql: %s", strerror(errno));
    } else {
        pid_t waited;
        do {
            waited = waitpid(pid, &wait_status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited < 0) set_status(status, "Cannot wait for nntp2sql: %s", strerror(errno));
        else if (WIFEXITED(wait_status)) {
            set_status(status, "nntp2sql exited with status %d.", WEXITSTATUS(wait_status));
            if (WEXITSTATUS(wait_status) == 128 + SIGINT) {
                g_stop = 1;
                g_stop_signal = SIGINT;
            }
        } else if (WIFSIGNALED(wait_status)) {
            set_status(status, "nntp2sql stopped by signal %d.", WTERMSIG(wait_status));
            if (WTERMSIG(wait_status) == SIGINT) {
                g_stop = 1;
                g_stop_signal = SIGINT;
            }
        }
    }
    sigaction(SIGINT, &old_action, NULL);
    reset_prog_mode();
    clear();
    refresh();
    return pid >= 0 && WIFEXITED(wait_status) && WEXITSTATUS(wait_status) == 0;
}

static int create_staged_config(const char *config_path, const Config *c,
                                char *temporary, size_t temporary_cap,
                                char *error, size_t error_cap) {
    int n = snprintf(temporary, temporary_cap, "%s.tetra.XXXXXX", config_path);
    if (n < 0 || (size_t)n >= temporary_cap) {
        snprintf(error, error_cap, "Config path is too long to stage safely.");
        return 0;
    }
    int fd = mkstemp(temporary);
    if (fd < 0) {
        snprintf(error, error_cap, "Cannot stage config: %s", strerror(errno));
        return 0;
    }
    int ok = close(fd) == 0;
    if (!ok) {
        snprintf(error, error_cap, "Cannot close staged config: %s", strerror(errno));
        unlink(temporary);
        return 0;
    }
    if (!save_config(temporary, c, error, error_cap)) {
        unlink(temporary);
        return 0;
    }
    return 1;
}

static int save_profile_via_backend(const char *backend, const char *config_path,
                                    const Config *c, char *status) {
    char error[STATUS_CAP] = "";
    char temporary[PATH_MAX];
    if (!make_parent_directories(config_path) ||
        !create_staged_config(config_path, c, temporary, sizeof(temporary), error, sizeof(error))) {
        if (!*error) snprintf(error, sizeof(error), "Cannot create config directory: %s", strerror(errno));
        set_status(status, "%s", error);
        return 0;
    }
    char *child_argv[] = {
        (char *)backend, "--no-config", "--conf", temporary, "--write-conf", (char *)config_path, NULL
    };
    int saved = execute_backend(backend, child_argv, status);
    unlink(temporary);
    if (saved) set_status(status, "Saved profile using nntp2sql (private mode 0600).");
    return saved;
}

static int confirm_database_save(void) {
    static const char *const warning[] = {
        "NNTP username/password are stored in",
        "plain text. Other database users may",
        "be able to read those credentials.",
        "Encrypted storage is planned for a",
        "future version."
    };
    int rows, cols;
    getmaxyx(stdscr, rows, cols);
    erase();
    style_on(4, 1);
    mvaddnstr(0, 2, "SECURITY WARNING", cols - 4);
    style_off(4, 1);
    for (size_t i = 0; i < sizeof(warning) / sizeof(warning[0]); ++i)
        if ((int)i + 2 < rows - 1) mvaddnstr((int)i + 2, 2, warning[i], cols - 4);
    style_on(2, 1);
    mvaddnstr(rows - 1, 2, "Save to database? [y/N]", cols - 4);
    style_off(2, 1);
    refresh();
    int key = getch();
    return key == 'y' || key == 'Y';
}

static int save_database_profile(const char *backend, const char *config_path,
                                 const Config *c, char *status) {
    char error[STATUS_CAP] = "";
    if (!valid_database_profile(c, error, sizeof(error))) {
        set_status(status, "%s", error);
        return 0;
    }
    if (!confirm_database_save()) {
        set_status(status, "Database save cancelled.");
        return 0;
    }
    char temporary[PATH_MAX];
    if (!make_parent_directories(config_path) ||
        !create_staged_config(config_path, c, temporary, sizeof(temporary), error, sizeof(error))) {
        if (!*error) snprintf(error, sizeof(error), "Cannot create config directory: %s", strerror(errno));
        set_status(status, "%s", error);
        return 0;
    }
    char *child_argv[] = {(char *)backend, "--no-config", "--conf", temporary, "--save-config-db", NULL};
    int saved = execute_backend(backend, child_argv, status);
    unlink(temporary);
    if (saved) set_status(status, "Saved settings to the database. Credentials are stored in plain text.");
    return saved;
}

static int run_backend(const char *backend, const char *config_path, const Config *c,
                       char *status, int *profile_saved) {
    *profile_saved = 0;
    char error[STATUS_CAP] = "";
    if (!valid_config(c, error, sizeof(error))) {
        set_status(status, "%s", error);
        return 0;
    }
    if (!save_profile_via_backend(backend, config_path, c, status)) return 0;
    *profile_saved = 1;
    char *child_argv[] = {
        (char *)backend, "--no-config", "--conf", (char *)config_path, "--show-speed", NULL
    };
    return execute_backend(backend, child_argv, status);
}

