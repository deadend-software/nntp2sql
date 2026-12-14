static int light_background(void) {
    if (g_theme == THEME_LIGHT) return 1;
    if (g_theme == THEME_DARK) return 0;
    const char *env = getenv("COLORFGBG");
    const char *background = env ? strrchr(env, ';') : NULL;
    background = background ? background + 1 : env;
    if (background && *background) {
        char *end = NULL;
        long value = strtol(background, &end, 10);
        if (end != background && !*end) return value >= 7;
    }
    return 0;
}

static void initialize_colors(void) {
    if (!g_use_colors || !has_colors() || start_color() == ERR) return;
    (void)use_default_colors();
    short primary = light_background() ? COLOR_BLUE : COLOR_CYAN;
    short selected_fg = light_background() ? COLOR_WHITE : COLOR_BLACK;
    short selected_bg = light_background() ? COLOR_BLUE : COLOR_CYAN;
    if (init_pair(1, primary, -1) == ERR ||
        init_pair(2, COLOR_GREEN, -1) == ERR ||
        init_pair(3, selected_fg, selected_bg) == ERR ||
        init_pair(4, COLOR_RED, -1) == ERR) return;
    g_has_colors = 1;
}

static void style_on(int pair, int bold) {
    if (g_has_colors) attron(COLOR_PAIR(pair));
    if (bold) attron(A_BOLD);
    if (!g_has_colors && pair == 3) attron(A_REVERSE);
}

static void style_off(int pair, int bold) {
    if (g_has_colors) attroff(COLOR_PAIR(pair));
    if (bold) attroff(A_BOLD);
    if (!g_has_colors && pair == 3) attroff(A_REVERSE);
}

static void config_field_value(const Config *c, int field, char *out, size_t cap) {
    switch (field) {
        case FIELD_HOST: snprintf(out, cap, "%s", *c->host ? c->host : "(not set)"); break;
        case FIELD_PORT: snprintf(out, cap, "%s", c->port); break;
        case FIELD_SECURITY:
            snprintf(out, cap, "%s", c->security == 1 ? "Implicit TLS" :
                     (c->security == 2 ? "STARTTLS" : "Plain NNTP"));
            break;
        case FIELD_NNTP_USER: snprintf(out, cap, "%s", *c->user ? c->user : "(not set)"); break;
        case FIELD_NNTP_PASS: snprintf(out, cap, "%s", *c->pass ? "********" : "(not set)"); break;
        case FIELD_DB_TYPE: snprintf(out, cap, "%s", c->db_type); break;
        case FIELD_DB_NAME: snprintf(out, cap, "%s", c->db_name); break;
        case FIELD_DB_HOST: snprintf(out, cap, "%s", *c->db_host ? c->db_host : "(local/default)"); break;
        case FIELD_DB_PORT: snprintf(out, cap, "%s", *c->db_port ? c->db_port : "(default)"); break;
        case FIELD_DB_USER: snprintf(out, cap, "%s", *c->db_user ? c->db_user : "(default)"); break;
        case FIELD_DB_PASS: snprintf(out, cap, "%s", *c->db_pass ? "********" : "(not set)"); break;
        case FIELD_GROUP: snprintf(out, cap, "%s", *c->group ? c->group : "(not set)"); break;
        case FIELD_MODE: snprintf(out, cap, "%s", c->headers_only ? "Overview (OVER/XOVER)" : "HEAD per article"); break;
        case FIELD_LIMIT: if (c->limit) snprintf(out, cap, "%lld", c->limit); else snprintf(out, cap, "All articles"); break;
        case FIELD_THREADS: snprintf(out, cap, "%d", c->threads); break;
        case FIELD_RETRIES: snprintf(out, cap, "%d", c->retries); break;
        case FIELD_PROGRESS_WIDTH: snprintf(out, cap, "%d", c->progress_width); break;
        case FIELD_PROGRESS_MODE: snprintf(out, cap, "%s", c->progress_mode); break;
    }
}

static void draw_screen(const Config *c, const char *config_path, const char *status,
                       int selected, int *scroll) {
    int rows, cols;
    getmaxyx(stdscr, rows, cols);
    erase();
    if (rows < 8 || cols < 40) {
        style_on(1, 1);
        mvaddnstr(0, 0, "TETRA - resize terminal to at least 40x8", cols);
        style_off(1, 1);
        mvaddnstr(rows > 1 ? rows - 2 : 0, 0, "q quit | Ctrl+C quit", cols);
        refresh();
        return;
    }

    style_on(1, 1);
    mvaddnstr(0, 2, "TETRA  //  NNTP2SQL CONTROL DECK", cols - 4);
    style_off(1, 1);
    mvhline(1, 0, ACS_HLINE, cols);
    mvaddnstr(2, 2, "Configure, save, and launch your header downloads.", cols - 4);

    int list_top = 4;
    int list_bottom = rows - 5;
    int visible = list_bottom - list_top + 1;
    if (visible < 1) visible = 1;
    if (selected < *scroll) *scroll = selected;
    if (selected >= *scroll + visible) *scroll = selected - visible + 1;
    int label_width = cols >= 90 ? 28 : 23;
    for (int i = *scroll; i < FIELD_COUNT && i < *scroll + visible; ++i) {
        int y = list_top + i - *scroll;
        char value[PATH_MAX + 32];
        config_field_value(c, i, value, sizeof(value));
        if (i == selected) {
            style_on(3, 1);
            mvhline(y, 1, ' ', cols - 2);
            mvaddnstr(y, 2, field_names[i], label_width);
            mvaddnstr(y, label_width + 3, value, cols - label_width - 5);
            style_off(3, 1);
        } else {
            style_on(1, 0);
            mvaddnstr(y, 2, field_names[i], label_width);
            style_off(1, 0);
            mvaddnstr(y, label_width + 3, value, cols - label_width - 5);
        }
    }

    mvhline(rows - 4, 0, ACS_HLINE, cols);
    style_on(4, 0);
    mvaddnstr(rows - 3, 2, status ? status : "", cols - 4);
    style_off(4, 0);
    style_on(2, 1);
    mvaddnstr(rows - 2, 2, "Enter select/edit  F2 file  F3 load  F4 DB  F5 run  F10 quit", cols - 4);
    style_off(2, 1);
    mvaddnstr(rows - 1, 2, config_path, cols - 4);
    refresh();
}

static int edit_text(const char *label, char *target, size_t cap, int secret) {
    char *value = calloc(cap, 1);
    if (!value) return 0;
    snprintf(value, cap, "%s", target);
    size_t length = strlen(value), cursor = length;
    int accepted = 0;
    keypad(stdscr, TRUE);
    curs_set(1);
    for (;;) {
        int rows, cols;
        getmaxyx(stdscr, rows, cols);
        if (rows < 3 || cols < 8) break;
        int y = rows - 3;
        move(y, 0);
        clrtoeol();
        style_on(1, 1);
        mvaddnstr(y, 1, label, cols - 2);
        style_off(1, 1);
        int start = (int)strlen(label) + 3;
        int available = cols - start - 1;
        if (available < 1) available = 1;
        size_t offset = cursor >= (size_t)available ? cursor - (size_t)available + 1 : 0;
        for (size_t i = offset; i < length && i < offset + (size_t)available; ++i)
            mvaddch(y, start + (int)(i - offset), secret ? '*' : (unsigned char)value[i]);
        int cursor_x = start + (int)(cursor - offset);
        if (cursor_x >= cols) cursor_x = cols - 1;
        move(y, cursor_x);
        refresh();

        int ch = getch();
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
            snprintf(target, cap, "%s", value);
            accepted = 1;
            break;
        }
        if (ch == 27) break;
        if (ch == KEY_LEFT && cursor > 0) cursor--;
        else if (ch == KEY_RIGHT && cursor < length) cursor++;
        else if (ch == KEY_HOME) cursor = 0;
        else if (ch == KEY_END) cursor = length;
        else if ((ch == KEY_BACKSPACE || ch == 127 || ch == 8) && cursor > 0) {
            memmove(value + cursor - 1, value + cursor, length - cursor + 1);
            cursor--;
            length--;
        } else if (ch == KEY_DC && cursor < length) {
            memmove(value + cursor, value + cursor + 1, length - cursor);
            length--;
        } else if (ch >= 32 && ch <= 255 && length + 1 < cap) {
            memmove(value + cursor + 1, value + cursor, length - cursor + 1);
            value[cursor++] = (char)ch;
            length++;
        }
        if (g_stop) break;
    }
    curs_set(0);
    free(value);
    return accepted;
}

static int edit_number(const char *label, long long current, long long min, long long max,
                       long long *result, char *status) {
    char text[64];
    snprintf(text, sizeof(text), "%lld", current);
    if (!edit_text(label, text, sizeof(text), 0)) return 0;
    if (!parse_integer(text, min, max, result)) {
        set_status(status, "Enter a whole number from %lld to %lld.", min, max);
        return 0;
    }
    return 1;
}

static int select_option(const char *label, const char *const *options, int count, int current) {
    int selected = current, first = 0;
    for (;;) {
        int rows, cols;
        getmaxyx(stdscr, rows, cols);
        if (rows < 6 || cols < 12) return -1;
        int visible = rows - 5;
        if (visible > count) visible = count;
        if (visible < 1) visible = 1;
        if (selected < first) first = selected;
        if (selected >= first + visible) first = selected - visible + 1;
        int height = visible + 4;
        int width = cols - 2;
        int y = (rows - height) / 2;
        int x = 1;

        erase();
        mvhline(y, x, ACS_HLINE, width);
        mvhline(y + height - 1, x, ACS_HLINE, width);
        mvvline(y + 1, x, ACS_VLINE, height - 2);
        mvvline(y + 1, x + width - 1, ACS_VLINE, height - 2);
        mvaddch(y, x, ACS_ULCORNER);
        mvaddch(y, x + width - 1, ACS_URCORNER);
        mvaddch(y + height - 1, x, ACS_LLCORNER);
        mvaddch(y + height - 1, x + width - 1, ACS_LRCORNER);
        style_on(1, 1);
        mvaddnstr(y + 1, x + 2, label, width - 4);
        style_off(1, 1);
        for (int i = first; i < first + visible; ++i) {
            int row = y + 2 + i - first;
            if (i == selected) {
                style_on(3, 1);
                mvhline(row, x + 1, ' ', width - 2);
                mvaddnstr(row, x + 2, options[i], width - 4);
                style_off(3, 1);
            } else {
                mvaddnstr(row, x + 2, options[i], width - 4);
            }
        }
        mvaddnstr(y + height - 2, x + 2, "Up/Down choose  Enter select  Esc cancel", width - 4);
        refresh();

        int key = getch();
        if (key == KEY_RESIZE) continue;
        if (key == KEY_UP || key == KEY_LEFT) selected = (selected + count - 1) % count;
        else if (key == KEY_DOWN || key == KEY_RIGHT) selected = (selected + 1) % count;
        else if (key == '\n' || key == '\r' || key == KEY_ENTER) return selected;
        else if (key == 27) return -1;
        if (g_stop) return -1;
    }
}

static void cycle_security(Config *c, int direction) {
    int old = c->security;
    c->security = (c->security + direction + 3) % 3;
    if ((!strcmp(c->port, "119") || !strcmp(c->port, "563")) && c->security != old)
        snprintf(c->port, sizeof(c->port), "%s", c->security == 1 ? "563" : "119");
}

static void cycle_database(Config *c, int direction) {
    static const char *const engines[] = {"sqlite", "mysql", "mariadb", "postgres"};
    int index = 0;
    while (index < 3 && strcmp(c->db_type, engines[index]) != 0) index++;
    index = (index + direction + 4) % 4;
    snprintf(c->db_type, sizeof(c->db_type), "%s", engines[index]);
}

static int cycle_field(Config *c, int field, int direction) {
    if (field == FIELD_SECURITY) {
        cycle_security(c, direction);
        return 1;
    }
    if (field == FIELD_DB_TYPE) {
        cycle_database(c, direction);
        return 1;
    }
    if (field == FIELD_MODE) {
        c->headers_only = !c->headers_only;
        return 1;
    }
    if (field == FIELD_PROGRESS_MODE) {
        static const char *const modes[] = {"adaptive", "compact", "detailed", "off"};
        int index = 0;
        while (index < 3 && strcmp(c->progress_mode, modes[index]) != 0) index++;
        index = (index + direction + 4) % 4;
        snprintf(c->progress_mode, sizeof(c->progress_mode), "%s", modes[index]);
        return 1;
    }
    return 0;
}

static int edit_field(Config *c, int field, char *status) {
    char number_status[STATUS_CAP] = "";
    long long value;
    switch (field) {
        case FIELD_HOST: return edit_text(field_names[field], c->host, sizeof(c->host), 0);
        case FIELD_PORT: return edit_text(field_names[field], c->port, sizeof(c->port), 0);
        case FIELD_SECURITY: {
            static const char *const options[] = {"Plain NNTP", "Implicit TLS", "STARTTLS"};
            int selection = select_option(field_names[field], options, 3, c->security);
            if (selection < 0) return 0;
            int old = c->security;
            c->security = selection;
            if (old != selection && (!strcmp(c->port, "119") || !strcmp(c->port, "563")))
                snprintf(c->port, sizeof(c->port), "%s", selection == 1 ? "563" : "119");
            return 1;
        }
        case FIELD_NNTP_USER: return edit_text(field_names[field], c->user, sizeof(c->user), 0);
        case FIELD_NNTP_PASS: return edit_text(field_names[field], c->pass, sizeof(c->pass), 1);
        case FIELD_DB_TYPE: {
            static const char *const options[] = {"sqlite", "mysql", "mariadb", "postgres"};
            int current = 0;
            while (current < 3 && strcmp(c->db_type, options[current])) current++;
            int selection = select_option(field_names[field], options, 4, current);
            if (selection < 0) return 0;
            snprintf(c->db_type, sizeof(c->db_type), "%s", options[selection]);
            return 1;
        }
        case FIELD_DB_NAME: return edit_text(field_names[field], c->db_name, sizeof(c->db_name), 0);
        case FIELD_DB_HOST: return edit_text(field_names[field], c->db_host, sizeof(c->db_host), 0);
        case FIELD_DB_PORT: return edit_text(field_names[field], c->db_port, sizeof(c->db_port), 0);
        case FIELD_DB_USER: return edit_text(field_names[field], c->db_user, sizeof(c->db_user), 0);
        case FIELD_DB_PASS: return edit_text(field_names[field], c->db_pass, sizeof(c->db_pass), 1);
        case FIELD_GROUP: return edit_text(field_names[field], c->group, sizeof(c->group), 0);
        case FIELD_MODE: {
            static const char *const options[] = {"Overview (OVER/XOVER)", "HEAD per article"};
            int selection = select_option(field_names[field], options, 2, c->headers_only ? 0 : 1);
            if (selection < 0) return 0;
            c->headers_only = selection == 0;
            return 1;
        }
        case FIELD_LIMIT:
            if (!edit_number(field_names[field], c->limit, 0, LLONG_MAX, &value, number_status)) {
                if (*number_status) set_status(status, "%s", number_status);
                return 0;
            }
            c->limit = value;
            return 1;
        case FIELD_THREADS:
            if (!edit_number(field_names[field], c->threads, 1, 64, &value, number_status)) {
                if (*number_status) set_status(status, "%s", number_status);
                return 0;
            }
            c->threads = (int)value;
            return 1;
        case FIELD_RETRIES:
            if (!edit_number(field_names[field], c->retries, 0, 10, &value, number_status)) {
                if (*number_status) set_status(status, "%s", number_status);
                return 0;
            }
            c->retries = (int)value;
            return 1;
        case FIELD_PROGRESS_WIDTH:
            if (!edit_number(field_names[field], c->progress_width, 5, 200, &value, number_status)) {
                if (*number_status) set_status(status, "%s", number_status);
                return 0;
            }
            c->progress_width = (int)value;
            return 1;
        case FIELD_PROGRESS_MODE: {
            static const char *const options[] = {"adaptive", "compact", "detailed", "off"};
            int current = 0;
            while (current < 3 && strcmp(c->progress_mode, options[current]) != 0) current++;
            int selection = select_option(field_names[field], options, 4, current);
            if (selection < 0) return 0;
            snprintf(c->progress_mode, sizeof(c->progress_mode), "%s", options[selection]);
            return 1;
        }
    }
    return 0;
}

