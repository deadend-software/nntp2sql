static void read_request_free(gpointer data) {
    ReadRequest *r = data;
    settings_clear(&r->settings);
    g_free(r->subject); g_free(r->author); g_free(r->date); g_free(r->group); g_free(r->message); g_free(r->refs); g_free(r);
}
static void read_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source;
    ReadRequest *r = data; GError *error = NULL; NewsConnection n = {0}; gsize len = 0;
    char *raw = NULL;
    if (news_connect(&n, &r->settings, cancel, &error)) raw = news_fetch_article_raw(&n, &r->article, 16u * 1024 * 1024, &len, &error);
    if (n.stream) { news_command(&n, "QUIT", NULL); news_close(&n); }
    if (!raw) { g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Could not read the article")); return; }
    ArticleContent *content = article_parse(raw, len);
    g_free(raw);
    g_task_return_pointer(task, content, article_content_free);
}
static void read_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source; (void)data;
    ReadRequest *r = g_task_get_task_data(G_TASK(result)); App *app = r->app;
    GError *error = NULL;
    ArticleContent *c = g_task_propagate_pointer(G_TASK(result), &error);
    if (!c) {
        status(app, error ? error->message : "Article reading was cancelled.");
        if (app->read_status) gtk_label_set_text(GTK_LABEL(app->read_status), error ? error->message : "Article reading was cancelled.");
        char *shown = g_strdup_printf("Could not read the article:\n%s", error ? error->message : "Article reading was cancelled.");
        if (app->details) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->details)), shown, -1); g_free(shown);
        g_clear_error(&error);
        set_reading(app, FALSE); g_clear_object(&app->read_cancel);
        if (app->closing && !app->download_busy && !app->busy &&
            !app->manager_building && !app->manager_build_tasks) g_main_loop_quit(app->loop);
        return;
    }
    GdkTexture *texture = NULL; GError *image_error = NULL;
    if (c->image) {
        texture = gdk_texture_new_from_bytes(c->image, &image_error);
        if (!texture) { article_note(c, "[the attached image could not be displayed: %s]", image_error->message); g_clear_error(&image_error); }
    }
    ArticleMeta meta = {c->subject ? c->subject : r->subject, c->from ? c->from : r->author, c->date ? c->date : r->date,
                        c->newsgroups ? c->newsgroups : r->group, c->message_id ? c->message_id : r->message,
                        c->references ? c->references : r->refs};
    open_article_window(app, &meta, c->text, c->note, texture, texture ? c->image : NULL, c->image_name, TRUE, r->group);
    const char *message = texture ? "Opened the article and its image in a new window." : "Opened the article in a new window.";
    status(app, message);
    if (app->read_status) gtk_label_set_text(GTK_LABEL(app->read_status), message);
    if (texture) g_object_unref(texture);
    article_content_free(c);
    set_reading(app, FALSE); g_clear_object(&app->read_cancel);
    if (app->closing && !app->download_busy && !app->busy &&
        !app->manager_building && !app->manager_build_tasks) g_main_loop_quit(app->loop);
}
static void start_read_window(App *app) {
    if (app->busy || app->reading || app->manager_build_tasks || app->queue_marking) return;
    ViewerRow *row = first_selected_row(app, NULL);
    if (!row) { status(app, "Select an article first."); return; }
    NewsArticle *a = row->article;
    if (!a && row->file) { /* a file row: read its first part */
        a = g_tree_lookup(row->file->parts, GUINT_TO_POINTER(1U));
        if (!a) { GTreeNode *node = g_tree_node_first(row->file->parts); a = node ? g_tree_node_value(node) : NULL; }
    }
    if (!a) { g_object_unref(row); status(app, "Select an article (or switch to Articles or Text articles) first."); return; }
    if (!*entry_text(app->host)) { g_object_unref(row); status(app, "Enter the NNTP server (and login) first."); return; }
    ReadRequest *r = g_new0(ReadRequest, 1);
    r->app = app;
    r->subject = g_strdup(a->subject); r->author = g_strdup(a->author); r->date = g_strdup(a->date);
    r->group = g_strdup(a->group); r->message = g_strdup(a->message); r->refs = g_strdup(a->refs ? a->refs : "");
    r->article.number = a->number; r->article.group = r->group; r->article.message = r->message;
    r->settings.host = g_strdup(entry_text(app->host));
    r->settings.user = g_strdup(entry_text(app->user)); r->settings.password = g_strdup(entry_text(app->password));
    r->settings.directory = g_strdup("."); r->settings.timeout = 20;
    r->settings.port = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->port));
    r->settings.security = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->security));
    g_object_unref(row);
    save_preferences(app);
    status(app, "Opening the article…");
    if (app->read_status) gtk_label_set_text(GTK_LABEL(app->read_status), "Reading article…");
    g_clear_object(&app->read_cancel); app->read_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, app->read_cancel, read_finished, app);
    g_task_set_task_data(task, r, read_request_free);
    set_reading(app, TRUE);
    g_task_run_in_thread(task, read_worker); g_object_unref(task);
}
static void read_window_clicked(GtkButton *button, gpointer data) { (void)button; start_read_window(data); }

/* View image: reuses an already-saved copy, otherwise downloads the selected file (verified by the
 * normal yEnc/CRC path) into a private staging folder and opens it in the image viewer. */
static void start_image_view(App *app) {
    if (app->busy || app->download_busy || app->manager_build_tasks || app->queue_marking) return;
    ViewerRow *row = first_selected_row(app, NULL);
    if (!row) { status(app, "Select an image file first."); return; }
    NewsFile *file = row->file ? row->file : row->article ? row->article->file : NULL;
    g_object_unref(row);
    if (!file) { status(app, "Select a yEnc image file (not a text article)."); return; }
    if (file->saved_path && g_file_test(file->saved_path, G_FILE_TEST_IS_REGULAR)) {
        char *err = show_image(app, file->saved_path, NULL, NULL);
        status(app, err ? err : "Opened saved image."); g_free(err);
        return;
    }
    if (!looks_like_image(file->title)) { status(app, "This file does not look like an image (jpg, png, gif, webp, bmp, tiff…)."); return; }
    if (!file_has_headers(file)) { status(app, "This file has missing or conflicting part headers. Import the missing headers first."); return; }
    if (!*entry_text(app->host)) { status(app, "Enter the NNTP server first."); return; }
    GError *error = NULL;
    char *temp = g_dir_make_tmp("isotope-image-XXXXXX", &error);
    if (!temp) { status(app, error->message); g_clear_error(&error); return; }
    DownloadRequest *r = g_new0(DownloadRequest, 1);
    r->app = app; r->files = g_ptr_array_new(); g_ptr_array_add(r->files, file);
    r->started = g_get_monotonic_time(); r->view_image = TRUE; r->temp_dir = temp;
    r->save_copy = gtk_check_button_get_active(GTK_CHECK_BUTTON(app->save_images));
    r->save_dir = g_canonicalize_filename(entry_text(app->directory), NULL);
    g_mutex_init(&r->progress.mutex);
    r->progress.files_total = 1;
    r->settings.host = g_strdup(entry_text(app->host));
    r->settings.user = g_strdup(entry_text(app->user)); r->settings.password = g_strdup(entry_text(app->password));
    r->settings.directory = g_strdup(temp);
    r->settings.port = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->port));
    r->settings.workers = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->workers));
    r->settings.security = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->security));
    r->settings.retries = 2; r->settings.timeout = 20;
    save_preferences(app);
    r->catalog_owner = catalog_ref(app->catalog);
    g_clear_object(&app->download_cancel); app->download_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, app->download_cancel, transfer_finished, app);
    g_task_set_check_cancellable(task, FALSE);
    g_task_set_task_data(task, r, request_free);
    app->active = r; set_download_busy(app, TRUE); status(app, "Downloading image…");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), 0);
    g_task_run_in_thread(task, transfer_worker); g_object_unref(task);
}
static void view_image_clicked(GtkButton *button, gpointer data) { (void)button; start_image_view(data); }
