static void cancel_clicked(GtkButton *button, gpointer data) {
    (void)button; App *app = data;
    if (app->download_cancel && app->download_busy) g_cancellable_cancel(app->download_cancel);
}
static void folder_selected(GObject *source, GAsyncResult *result, gpointer data) {
    App *app = data; GError *error = NULL;
    GFile *file = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, &error);
    if (file) {
        char *path = g_file_get_path(file);
        if (path) {
            if (g_object_get_data(source, "download")) start_transfer(app, path, FALSE, NULL);
            else { gtk_editable_set_text(GTK_EDITABLE(app->directory), path); save_preferences(app); }
        } else status(app, "Choose a local filesystem folder.");
        g_free(path); g_object_unref(file);
    }
    g_clear_error(&error);
}
static void choose_folder(GtkButton *button, gpointer data) {
    App *app = data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gboolean download = GTK_WIDGET(button) == app->download_to;
    gtk_file_dialog_set_title(dialog, download ? "Download file to folder" : "Default download folder");
    g_object_set_data(G_OBJECT(dialog), "download", GINT_TO_POINTER(download));
    if (*entry_text(app->directory)) {
        GFile *folder = g_file_new_for_path(entry_text(app->directory));
        gtk_file_dialog_set_initial_folder(dialog, folder); g_object_unref(folder);
    }
    gtk_file_dialog_select_folder(dialog, app->window, NULL, folder_selected, app); g_object_unref(dialog);
}
static void sqlite_file_selected(GObject *source, GAsyncResult *result, gpointer data) {
    App *app = data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (file) {
        char *path = g_file_get_path(file);
        if (path && *path) {
            gtk_editable_set_text(GTK_EDITABLE(app->connection), path);
            if (app->db_path) gtk_editable_set_text(GTK_EDITABLE(app->db_path), path);
            g_free(app->conn_by_type[0]);
            app->conn_by_type[0] = g_strdup(path);
            save_preferences(app);
        } else {
            status(app, "Choose a local SQLite database file.");
        }
        g_free(path);
        g_object_unref(file);
    } else if (error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        status(app, error->message);
    }
    g_clear_error(&error);
}
static void choose_sqlite_file(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Select SQLite database");
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "SQLite databases");
    gtk_file_filter_add_pattern(filter, "*.db");
    gtk_file_filter_add_pattern(filter, "*.sqlite");
    gtk_file_filter_add_pattern(filter, "*.sqlite3");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    g_object_unref(filters);
    g_object_unref(filter);
    gtk_file_dialog_open(dialog, app->settings_window, NULL, sqlite_file_selected, app);
    g_object_unref(dialog);
}
static gboolean close_window(GtkWindow *window, gpointer data) {
    (void)window; App *app = data;
    save_preferences(app);
    if (app->queue_mark_source) {
        g_source_remove(app->queue_mark_source);
        app->queue_mark_source = 0;
        g_clear_pointer(&app->queue_mark_selection, gtk_bitset_unref);
        app->queue_marking = FALSE;
    }
    if (app->manager_build_cancel) g_cancellable_cancel(app->manager_build_cancel);
    if (app->manager_append_source) {
        g_source_remove(app->manager_append_source);
        app->manager_append_source = 0;
        g_clear_pointer(&app->manager_build_files, g_ptr_array_unref);
        g_clear_pointer(&app->manager_build_catalogs, g_ptr_array_unref);
        app->manager_building = FALSE;
    }
    if (app->busy || app->download_busy || app->reading || app->manager_building || app->manager_build_tasks) {
        app->closing = TRUE;
        if (app->cancel) g_cancellable_cancel(app->cancel);
        if (app->download_cancel) g_cancellable_cancel(app->download_cancel);
        if (app->read_cancel) g_cancellable_cancel(app->read_cancel);
        status(app, "Cancelling active work before closing…");
    } else g_main_loop_quit(app->loop);
    return TRUE;
}
static gboolean settings_close_request(GtkWindow *window, gpointer data) {
    App *app = data;
    save_preferences(app);
    gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
    return TRUE;
}
static void show_settings(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    gtk_window_present(app->settings_window);
}
static GtkWidget *icon_action_button(const char *icon, const char *label) {
    GtkWidget *button = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *image = gtk_image_new_from_icon_name(icon);
    gtk_box_append(GTK_BOX(box), image);
    gtk_box_append(GTK_BOX(box), gtk_label_new(label));
    gtk_button_set_child(GTK_BUTTON(button), box);
    gtk_widget_set_tooltip_text(button, label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}
static GtkWidget *text_entry(const char *placeholder) {
    GtkWidget *entry = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(entry), placeholder);
    return entry;
}
static void settings_field(GtkWidget *grid, const char *label, GtkWidget *widget,
                           int column, int row, int width) {
    GtkWidget *text = gtk_label_new(label); gtk_label_set_xalign(GTK_LABEL(text), 0);
    gtk_widget_set_hexpand(text, TRUE);
    gtk_grid_attach(GTK_GRID(grid), text, column, row, width, 1);
    gtk_grid_attach(GTK_GRID(grid), widget, column, row + 1, width, 1);
    gtk_widget_set_hexpand(widget, TRUE);
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        g_print("isotope-viewer %s\n", ISOTOPE_VERSION);
        return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        g_print("Usage: isotope-viewer [--db-type sqlite|mysql|postgres [CONNECTION]]\n"
                "       isotope-viewer --version\n");
        return 0;
    }
    if (argc != 1 && ((argc != 3 && argc != 4) || strcmp(argv[1], "--db-type"))) {
        g_printerr("Usage: isotope-viewer [--db-type sqlite|mysql|postgres [CONNECTION]]\n"
                   "       isotope-viewer --help | --version\n"); return 2;
    }
    mysql_library_init(0, NULL, NULL);
    app_icon_prepare("isotope-viewer", "Isotope");
    gtk_init();
    app_icon_setup(argv[0], "isotope-viewer");
    App app = {0}; app.loop = g_main_loop_new(NULL, FALSE);
    g_mutex_init(&app.queue_mutex);
    app.queue_count_files = g_hash_table_new(g_direct_hash, g_direct_equal);
    app.visible_rows = g_hash_table_new(g_direct_hash, g_direct_equal);
    app.stream_file_positions = g_hash_table_new(g_direct_hash, g_direct_equal);
    app.conn_by_type[0] = g_strdup(catalog_default_connection("sqlite"));
    app.conn_by_type[1] = g_strdup(catalog_default_connection("mysql"));
    app.conn_by_type[2] = g_strdup(catalog_default_connection("postgres"));
    app.preferences = g_build_filename(g_get_user_config_dir(), "nntp2sql", "viewer.ini", NULL);
    app.window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(app.window, "Isotope \u2014 Articles & Files");
    gtk_window_set_default_size(app.window, 1180, 850);
    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), gtk_label_new("Isotope"));
    gtk_window_set_titlebar(app.window, header);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16); gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 16); gtk_widget_set_margin_bottom(box, 16);
    gtk_window_set_child(app.window, box);
    GtkWidget *settings_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(settings_box, 18); gtk_widget_set_margin_end(settings_box, 18);
    gtk_widget_set_margin_top(settings_box, 18); gtk_widget_set_margin_bottom(settings_box, 18);
    GtkWidget *dbrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *dbtypes[] = {"SQLite", "MySQL / MariaDB", "PostgreSQL", NULL};
    app.dbtype = gtk_drop_down_new_from_strings(dbtypes);
    const char *initial_dbs[] = {"", NULL};
    app.db_list = gtk_string_list_new(initial_dbs);
    GtkExpression *db_expr = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string");
    app.db_dropdown = gtk_drop_down_new(G_LIST_MODEL(g_object_ref(app.db_list)), db_expr);
    gtk_drop_down_set_enable_search(GTK_DROP_DOWN(app.db_dropdown), TRUE);
    app.detect_dbs = icon_action_button("system-search-symbolic", "Detect databases");
    app.connection = text_entry(catalog_default_placeholder("sqlite"));
    gtk_editable_set_text(GTK_EDITABLE(app.connection), app.conn_by_type[0]);
    app.sqlite_browse = icon_action_button("document-open-symbolic", "Choose SQLite file");
    app.connect = icon_action_button("network-connect-symbolic", "Connect / open database");
    app.load = icon_action_button("document-open-symbolic", "Open / reload database");
    app.settings_button = icon_action_button("preferences-system-symbolic", "Settings");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app.detect_dbs);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app.load);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app.settings_button);
    gtk_box_append(GTK_BOX(dbrow), app.dbtype);
    gtk_box_append(GTK_BOX(dbrow), gtk_label_new("Database"));
    gtk_box_append(GTK_BOX(dbrow), app.db_dropdown);
    gtk_box_append(GTK_BOX(settings_box), gtk_label_new("Database connection"));
    gtk_box_append(GTK_BOX(settings_box), dbrow);
    app.db_fields = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(app.db_fields), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    GtkWidget *sqlite_page = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.db_path = text_entry("SQLite database file (.db, .sqlite, or .sqlite3)");
    gtk_widget_set_hexpand(app.db_path, TRUE);
    gtk_box_append(GTK_BOX(sqlite_page), gtk_label_new("File"));
    gtk_box_append(GTK_BOX(sqlite_page), app.db_path);
    gtk_box_append(GTK_BOX(sqlite_page), app.sqlite_browse);
    gtk_stack_add_titled(GTK_STACK(app.db_fields), sqlite_page, "sqlite", "SQLite");
    GtkWidget *server_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(server_grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(server_grid), 6);
    app.db_host = text_entry("127.0.0.1");
    app.db_port = gtk_spin_button_new_with_range(1, 65535, 1);
    app.db_name = text_entry("nntp2sql");
    app.db_user = text_entry("Database username");
    app.db_password = gtk_password_entry_new();
    settings_field(server_grid, "Host", app.db_host, 0, 0, 2);
    settings_field(server_grid, "Port", app.db_port, 2, 0, 1);
    settings_field(server_grid, "Database", app.db_name, 3, 0, 2);
    settings_field(server_grid, "Username", app.db_user, 0, 2, 2);
    settings_field(server_grid, "Password", app.db_password, 2, 2, 2);
    gtk_stack_add_titled(GTK_STACK(app.db_fields), server_grid, "server", "Server");
    gtk_box_append(GTK_BOX(settings_box), app.db_fields);
    gtk_box_append(GTK_BOX(settings_box), app.connect);
    gtk_widget_set_visible(app.connection, FALSE);
    gtk_box_append(GTK_BOX(settings_box), app.connection);
    GtkWidget *settings = gtk_grid_new(); gtk_grid_set_column_spacing(GTK_GRID(settings), 12); gtk_grid_set_row_spacing(GTK_GRID(settings), 6);
    app.host = text_entry("news.example.com"); app.user = text_entry("Optional username");
    gtk_editable_set_width_chars(GTK_EDITABLE(app.host), 48);
    gtk_editable_set_width_chars(GTK_EDITABLE(app.user), 24);
    app.password = gtk_password_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(app.password), 24);
    app.port = gtk_spin_button_new_with_range(1, 65535, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(app.port), 563);
    app.workers = gtk_spin_button_new_with_range(1, 64, 1); gtk_spin_button_set_value(GTK_SPIN_BUTTON(app.workers), 4);
    const char *security[] = {"TLS (certificate verified)", "STARTTLS (certificate verified)", "Plaintext", NULL};
    app.security = gtk_drop_down_new_from_strings(security);
    settings_field(settings, "NNTP server", app.host, 0, 0, 4);
    settings_field(settings, "Username", app.user, 0, 2, 2);
    settings_field(settings, "Password", app.password, 2, 2, 2);
    settings_field(settings, "Port", app.port, 0, 4, 1);
    settings_field(settings, "Connection", app.security, 1, 4, 2);
    settings_field(settings, "Workers", app.workers, 3, 4, 1);
    gtk_box_append(GTK_BOX(settings_box), gtk_label_new("NNTP server"));
    gtk_box_append(GTK_BOX(settings_box), settings);
    GtkWidget *folderrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.directory = text_entry("Default download folder"); gtk_widget_set_hexpand(app.directory, TRUE);
    const char *downloads = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    char *folder = downloads ? g_build_filename(downloads, "nntp2sql", NULL) : g_build_filename(g_get_home_dir(), "Downloads", "nntp2sql", NULL);
    gtk_editable_set_text(GTK_EDITABLE(app.directory), folder); g_free(folder);
    app.browse = gtk_button_new_with_label("Set default folder\u2026");
    gtk_box_append(GTK_BOX(folderrow), gtk_label_new("Save to")); gtk_box_append(GTK_BOX(folderrow), app.directory); gtk_box_append(GTK_BOX(folderrow), app.browse);
    gtk_box_append(GTK_BOX(settings_box), gtk_label_new("Download folder"));
    gtk_box_append(GTK_BOX(settings_box), folderrow);
    app.settings_window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(app.settings_window, "Isotope Settings");
    gtk_window_set_default_size(app.settings_window, 820, 420);
    gtk_window_set_transient_for(app.settings_window, app.window);
    gtk_window_set_child(app.settings_window, settings_box);
    g_signal_connect(app.settings_window, "close-request", G_CALLBACK(settings_close_request), &app);
    GtkWidget *filterrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *modes[] = {"Files", "Articles", "Text articles", NULL}; app.mode = gtk_drop_down_new_from_strings(modes);
    const char *initial_groups[] = {"Select a group to load\u2026", "All groups (loads everything)", NULL};
    app.group_list = gtk_string_list_new(initial_groups);
    GtkExpression *group_expr = gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string");
    app.group_dropdown = gtk_drop_down_new(G_LIST_MODEL(g_object_ref(app.group_list)), group_expr);
    gtk_drop_down_set_enable_search(GTK_DROP_DOWN(app.group_dropdown), TRUE);
    const char *sort_modes[] = {
        "Default order", "Subject header (A–Z)", "Subject header (Z–A)",
        "From / poster header (A–Z)", "From / poster header (Z–A)",
        "Date header (newest)", "Date header (oldest)", "Article # (newest)", "Article # (oldest)",
        "Size (largest)", "Size (smallest)", "Newsgroups header (A–Z)", "Newsgroups header (Z–A)",
        "Message-ID header (A–Z)", "Message-ID header (Z–A)",
        "References header (A–Z)", "References header (Z–A)", NULL
    };
    app.sort = gtk_drop_down_new_from_strings(sort_modes);
    gtk_widget_set_tooltip_text(app.sort,
        "Sort by Subject/name, From/poster, Date, Newsgroups, Message-ID, References, article number, or file size");
    block_scroll_changes(app.mode); block_scroll_changes(app.group_dropdown);
    block_scroll_changes(app.dbtype); block_scroll_changes(app.db_dropdown); block_scroll_changes(app.security);
    block_scroll_changes(app.sort);
    app.search = text_entry("Search terms: martin -spam file:.zip -file:.zip");
    gtk_widget_set_hexpand(app.search, TRUE);
    gtk_widget_set_tooltip_text(app.search,
        "Space-separated terms are ANDed. Prefix a term with - to exclude it. "
        "Use file:TERM to search filenames only; for example, file:.zip martin -file:bad");
    gtk_widget_set_tooltip_text(app.mode, "Files: yEnc files assembled from parts\nArticles: every article shown as an expandable RFC References thread\nText articles: text posts shown as an expandable RFC References thread; selecting one shows its body");
    gtk_box_append(GTK_BOX(filterrow), app.mode);
    gtk_box_append(GTK_BOX(filterrow), gtk_label_new("Group"));
    gtk_box_append(GTK_BOX(filterrow), app.group_dropdown);
    gtk_box_append(GTK_BOX(filterrow), gtk_label_new("Sort"));
    gtk_box_append(GTK_BOX(filterrow), app.sort);
    app.hide_incomplete = gtk_check_button_new_with_label("Hide incomplete files");
    gtk_widget_set_tooltip_text(app.hide_incomplete, "Hide files (and their articles) that are missing part headers or are ambiguous");
    app.hide_spam = gtk_check_button_new_with_label("Hide likely spam");
    gtk_widget_set_tooltip_text(app.hide_spam,
        "Hide headers matching common spam phrases. This is a conservative header-only heuristic and may hide wanted posts.");
    app.hide_text = gtk_check_button_new_with_label("Hide text articles");
    gtk_widget_set_tooltip_text(app.hide_text, "In Articles mode, hide text posts and show only yEnc/binary articles");
    gtk_box_append(GTK_BOX(filterrow), app.hide_text);
    gtk_box_append(GTK_BOX(filterrow), app.hide_incomplete);
    gtk_box_append(GTK_BOX(filterrow), app.hide_spam);
    gtk_box_append(GTK_BOX(filterrow), app.search); gtk_box_append(GTK_BOX(box), filterrow);
    app.store = g_list_store_new(VIEWER_TYPE_ROW);
    app.tree_model = gtk_tree_list_model_new(G_LIST_MODEL(g_object_ref(app.store)), FALSE, FALSE,
                                             viewer_tree_children, &app, NULL);
    app.selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(app.tree_model)));
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(row_setup), &app); g_signal_connect(factory, "bind", G_CALLBACK(row_bind), &app);
    g_signal_connect(factory, "unbind", G_CALLBACK(row_unbind), &app);
    app.list_widget = gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(app.selection)), factory);
    g_signal_connect(app.list_widget, "activate", G_CALLBACK(row_activated), &app);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), app.list_widget);
    gtk_widget_set_vexpand(scroll, TRUE); gtk_widget_set_size_request(scroll, -1, 220);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.queue_selected = gtk_button_new_with_label("Queue selected");
    app.check_all = gtk_button_new_with_label("Check all shown");
    app.clear_queue = gtk_button_new_with_label("Clear queue");
    app.download = gtk_button_new_with_label("Download file / queue");
    app.download_to = gtk_button_new_with_label("Download to\u2026");
    app.view_image = gtk_button_new_with_label("View image");
    app.auto_text = gtk_check_button_new_with_label("Auto-load text articles");
    app.save_images = gtk_check_button_new_with_label("Save viewed images");
    gtk_widget_set_tooltip_text(app.auto_text, "Fetch and show a text article's body as soon as you select it in Articles mode");
    gtk_widget_set_tooltip_text(app.save_images, "Also keep a copy of each viewed image in the Save to folder");
    app.read = gtk_button_new_with_label("Read article");
    gtk_box_append(GTK_BOX(actions), app.queue_selected);
    gtk_box_append(GTK_BOX(actions), app.check_all);
    gtk_box_append(GTK_BOX(actions), app.clear_queue);
    gtk_box_append(GTK_BOX(actions), app.download); gtk_box_append(GTK_BOX(actions), app.download_to);
    gtk_box_append(GTK_BOX(actions), app.read); gtk_box_append(GTK_BOX(actions), app.view_image);
    gtk_box_append(GTK_BOX(actions), app.auto_text); gtk_box_append(GTK_BOX(actions), app.save_images);
    gtk_box_append(GTK_BOX(box), actions);
    app.progress_bar = gtk_progress_bar_new(); app.progress_label = gtk_label_new("");
    app.read_status = gtk_label_new("");
    app.summary = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(app.summary), 0);
    app.database_progress_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(app.database_progress_label), 0);
    app.database_progress_bar = gtk_progress_bar_new();
    gtk_box_append(GTK_BOX(box), app.summary);
    GtkWidget *database_progress_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_hexpand(app.database_progress_label, TRUE);
    app.stop_load = gtk_button_new_with_label("Stop loading");
    gtk_widget_set_sensitive(app.stop_load, FALSE);
    gtk_box_append(GTK_BOX(database_progress_row), app.database_progress_label);
    gtk_box_append(GTK_BOX(database_progress_row), app.stop_load);
    gtk_box_append(GTK_BOX(box), database_progress_row);
    gtk_box_append(GTK_BOX(box), app.database_progress_bar);
    build_download_manager(&app, box);
    load_preferences(&app);
    if (apply_nntp2sql_config(&app)) status(&app, "Defaults loaded from your nntp2sql config (~/.config/nntp2sql/nntp2sql.conf).");
    gtk_widget_set_visible(app.sqlite_browse, app.current_dbtype == 0);
    const char *init_type = backend_type_name(app.current_dbtype);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.connection), catalog_default_placeholder(init_type));
    gtk_editable_set_text(GTK_EDITABLE(app.connection),
        (app.conn_by_type[app.current_dbtype] && *app.conn_by_type[app.current_dbtype]) ?
        app.conn_by_type[app.current_dbtype] : catalog_default_connection(init_type));
    database_fields_from_connection(&app);
    g_signal_connect(app.dbtype, "notify::selected", G_CALLBACK(dbtype_changed), &app);
    g_signal_connect(app.db_dropdown, "notify::selected", G_CALLBACK(db_dropdown_changed), &app);
    g_signal_connect(app.detect_dbs, "clicked", G_CALLBACK(detect_dbs_clicked), &app);
    g_signal_connect(app.load, "clicked", G_CALLBACK(start_load), &app);
    g_signal_connect(app.connect, "clicked", G_CALLBACK(start_load), &app);
    g_signal_connect(app.stop_load, "clicked", G_CALLBACK(stop_load_clicked), &app);
    g_signal_connect(app.settings_button, "clicked", G_CALLBACK(show_settings), &app);
    g_signal_connect(app.sqlite_browse, "clicked", G_CALLBACK(choose_sqlite_file), &app);
    g_signal_connect(app.search, "changed", G_CALLBACK(search_changed), &app);
    g_signal_connect(app.mode, "notify::selected", G_CALLBACK(mode_changed), &app);
    g_signal_connect(app.sort, "notify::selected", G_CALLBACK(sort_changed), &app);
    g_signal_connect(app.hide_incomplete, "toggled", G_CALLBACK(hide_incomplete_toggled), &app);
    g_signal_connect(app.hide_text, "toggled", G_CALLBACK(hide_incomplete_toggled), &app);
    g_signal_connect(app.hide_spam, "toggled", G_CALLBACK(hide_incomplete_toggled), &app);
    g_signal_connect(app.group_dropdown, "notify::selected", G_CALLBACK(group_changed), &app);
    g_signal_connect(app.selection, "selection-changed", G_CALLBACK(selection_changed), &app);
    g_signal_connect(app.queue_selected, "clicked", G_CALLBACK(queue_selected_clicked), &app);
    g_signal_connect(app.check_all, "clicked", G_CALLBACK(check_all_clicked), &app);
    g_signal_connect(app.clear_queue, "clicked", G_CALLBACK(clear_queue_clicked), &app);
    g_signal_connect(app.download, "clicked", G_CALLBACK(download_clicked), &app);
    g_signal_connect(app.download_to, "clicked", G_CALLBACK(choose_folder), &app);
    g_signal_connect(app.browse, "clicked", G_CALLBACK(choose_folder), &app);
    g_signal_connect(app.read, "clicked", G_CALLBACK(read_window_clicked), &app);
    g_signal_connect(app.view_image, "clicked", G_CALLBACK(view_image_clicked), &app);
    g_signal_connect(app.window, "close-request", G_CALLBACK(close_window), &app);
    set_busy(&app, FALSE);
    set_download_busy(&app, FALSE);
    set_reading(&app, FALSE);
    if (argc >= 3) {
        guint type = !strcmp(argv[2], "sqlite") ? 0 : (!strcmp(argv[2], "mysql") || !strcmp(argv[2], "mariadb")) ? 1 : 2;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(app.dbtype), type);
        const char *cli_conn = (argc == 4 && argv[3] && *argv[3]) ? argv[3] : catalog_default_connection(backend_type_name(type));
        gtk_editable_set_text(GTK_EDITABLE(app.connection), cli_conn);
        database_fields_from_connection(&app);
        start_discover_dbs(&app, FALSE);
        start_load(NULL, &app);
    } else {
        start_discover_dbs(&app, TRUE);
    }
    guint timer = g_timeout_add(200, tick, &app);
    gtk_window_present(app.window); g_main_loop_run(app.loop);
    g_source_remove(timer); gtk_window_destroy(app.settings_window); gtk_window_destroy(app.window);
    for (int i = 0; i < 3; ++i) g_free(app.conn_by_type[i]);
    g_clear_pointer(&app.queue_mark_selection, gtk_bitset_unref);
    g_hash_table_unref(app.visible_rows);
    g_hash_table_unref(app.queue_count_files);
    g_clear_object(&app.manager_build_cancel);
    g_clear_pointer(&app.manager_build_files, g_ptr_array_unref);
    g_clear_pointer(&app.manager_build_catalogs, g_ptr_array_unref);
    g_hash_table_unref(app.manager_visible_rows);
    g_clear_object(&app.manager_selection); g_clear_object(&app.manager_store);
    g_object_unref(app.db_list); g_object_unref(app.group_list); g_object_unref(app.selection);
    g_object_unref(app.tree_model); g_object_unref(app.store);
    catalog_free(app.catalog); catalog_free(app.pending_download_catalog);
    if (app.all_groups) g_ptr_array_unref(app.all_groups);
    g_hash_table_unref(app.stream_file_positions); g_free(app.loaded_group); g_free(app.post_from);
    g_mutex_clear(&app.queue_mutex);
    g_clear_object(&app.cancel); g_clear_object(&app.download_cancel); g_clear_object(&app.read_cancel);
    g_free(app.preferences); g_free(app.config_db); g_main_loop_unref(app.loop);
    mysql_library_end();
    return 0;
}
