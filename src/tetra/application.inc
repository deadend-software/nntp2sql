static void print_help(void) {
    puts("tetra - ncurses frontend for nntp2sql");
    puts("Usage: tetra [--config FILE] [--backend PATH] [--no-color|--color] [--theme auto|dark|light]");
    puts("Colors are disabled by default; use --color to enable the selected palette.");
    puts("Keys: arrows/jk move, Enter edit, F2/s save, F3/l load, F4 DB save, F5/r run, F10/q quit.");
    puts("Progress mode: adaptive, compact, detailed, or off; profiles use nntp2sql's key=value format and mode 0600.");
}

int main(int argc, char **argv) {
#ifdef PACKAGE_VERSION
    const char *version = PACKAGE_VERSION;
#else
    const char *version = "0.78beta";
#endif
    const char *config_arg = NULL;
    const char *backend_arg = NULL;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            print_help();
            return 0;
        }
        if (!strcmp(argv[i], "--version")) {
            printf("tetra %s\n", version);
            return 0;
        }
        if (!strcmp(argv[i], "--no-color")) {
            g_use_colors = 0;
            continue;
        }
        if (!strcmp(argv[i], "--color")) {
            g_use_colors = 1;
            continue;
        }
        if (!strcmp(argv[i], "--config") || !strcmp(argv[i], "--backend") ||
            !strcmp(argv[i], "--theme")) {
            const char *option = argv[i];
            if (i + 1 >= argc || argv[i + 1][0] == '-') {
                fprintf(stderr, "tetra: %s requires a value\n", option);
                return 2;
            }
            const char *value = argv[++i];
            if (!strcmp(option, "--config")) config_arg = value;
            else if (!strcmp(option, "--backend")) backend_arg = value;
            else {
                const char *theme = value;
                if (!strcmp(theme, "auto")) g_theme = THEME_AUTO;
                else if (!strcmp(theme, "dark")) g_theme = THEME_DARK;
                else if (!strcmp(theme, "light")) g_theme = THEME_LIGHT;
                else {
                    fprintf(stderr, "tetra: --theme must be auto, dark, or light\n");
                    return 2;
                }
            }
        } else {
            fprintf(stderr, "tetra: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }

    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "tetra: an interactive terminal is required\n");
        return 2;
    }
    char *default_path = config_arg ? NULL : default_config_path();
    const char *config_path = config_arg ? config_arg : default_path;
    if (!config_path || !*config_path || strlen(config_path) >= PATH_MAX) {
        fprintf(stderr, "tetra: cannot determine a valid config path; set HOME or use --config\n");
        free(default_path);
        return 2;
    }
    char backend[PATH_MAX];
    if (backend_arg) {
        if (!*backend_arg || !copy_value(backend, sizeof(backend), backend_arg)) {
            fprintf(stderr, "tetra: backend path must be non-empty and shorter than %d bytes\n",
                    PATH_MAX);
            free(default_path);
            return 2;
        }
    } else if (!discover_backend(argv[0], backend, sizeof(backend))) {
        fprintf(stderr, "tetra: backend path is too long\n");
        free(default_path);
        return 2;
    }

    Config config;
    config_defaults(&config);
    char status[STATUS_CAP] = "New profile. Enter settings, then press F2 to save.";
    char error[STATUS_CAP] = "";
    if (access(config_path, F_OK) == 0) {
        if (load_config(config_path, &config, error, sizeof(error)))
            set_status(status, "Loaded nntp2sql profile. Passwords are hidden and saved privately.");
        else
            set_status(status, "%s", error);
    }

    setlocale(LC_ALL, "");
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    initialize_colors();

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_handler;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);

    int selected = 0, scroll = 0, dirty = 0, discard_armed = 0, done = 0;
    while (!done && !g_stop) {
        draw_screen(&config, config_path, status, selected, &scroll);
        int key = getch();
        if (key != KEY_F(10) && key != 'q' && key != 'Q') discard_armed = 0;
        if (key == KEY_RESIZE) {
            clear();
            continue;
        }
        if (key == KEY_UP || key == 'k') {
            if (selected > 0) selected--;
        } else if (key == KEY_DOWN || key == 'j') {
            if (selected + 1 < FIELD_COUNT) selected++;
        } else if (key == KEY_LEFT || key == KEY_RIGHT) {
            int direction = key == KEY_RIGHT ? 1 : -1;
            if (cycle_field(&config, selected, direction)) {
                dirty = 1;
                set_status(status, "%s changed.", field_names[selected]);
            }
        } else if (key == '\n' || key == '\r' || key == KEY_ENTER) {
            status[0] = '\0';
            if (edit_field(&config, selected, status)) {
                dirty = 1;
                if (!*status) set_status(status, "%s updated.", field_names[selected]);
            }
        } else if (key == KEY_F(2) || key == 's' || key == 'S') {
            if (save_profile_via_backend(backend, config_path, &config, status)) {
                dirty = 0;
            }
        } else if (key == KEY_F(3) || key == 'l' || key == 'L') {
            if (load_config(config_path, &config, error, sizeof(error))) {
                dirty = 0;
                set_status(status, "Loaded profile: %s", config_path);
            } else set_status(status, "%s", error);
        } else if (key == KEY_F(4)) {
            (void)save_database_profile(backend, config_path, &config, status);
        } else if (key == KEY_F(5) || key == 'r' || key == 'R') {
            int profile_saved = 0;
            (void)run_backend(backend, config_path, &config, status, &profile_saved);
            if (profile_saved) dirty = 0;
        } else if (key == KEY_F(10) || key == 'q' || key == 'Q') {
            if (dirty && !discard_armed) {
                discard_armed = 1;
                set_status(status, "Unsaved edits: press q again to discard, or s to save.");
            }
            else done = 1;
        }
    }
    (void)dirty;
    endwin();
    free(default_path);
    return g_stop ? 128 + (int)g_stop_signal : 0;
}
