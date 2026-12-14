static void request_free(gpointer data) {
    DownloadRequest *r = data;
    if (r->files) g_ptr_array_unref(r->files);
    catalog_free(r->catalog_owner);
    g_clear_pointer(&r->rate_samples, g_array_unref);
    if (r->temp_dir) g_rmdir(r->temp_dir);
    g_free(r->temp_dir); g_free(r->save_dir);
    settings_clear(&r->settings); g_mutex_clear(&r->progress.mutex); g_free(r);
}
static void transfer_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source;
    DownloadRequest *r = data; GError *error = NULL; char *output = NULL;
    if (r->files && r->files->len > 0)
        output = download_queued_files(r->files, &r->settings, &r->progress, cancel, &error);
    else yenc_error(&error, "The download manager received an empty file queue");
    if (output) g_task_return_pointer(task, output, g_free);
    else g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Download failed"));
}
/* ---- built-in image viewer ---- */
typedef struct {
    GtkWindow *window;
    GtkWidget *picture, *info;
    GdkTexture *texture;
    GBytes *bytes;
    char *name;
    double zoom;
    gboolean fit;
} ImageViewer;

static void image_viewer_apply(ImageViewer *v) {
    int w = gdk_texture_get_width(v->texture), h = gdk_texture_get_height(v->texture);
    if (v->fit) {
        gtk_picture_set_can_shrink(GTK_PICTURE(v->picture), TRUE);
        gtk_widget_set_size_request(v->picture, -1, -1);
    } else {
        gtk_picture_set_can_shrink(GTK_PICTURE(v->picture), FALSE);
        gtk_widget_set_size_request(v->picture, (int)(w * v->zoom), (int)(h * v->zoom));
    }
    char *text = g_strdup_printf("%s — %d × %d px — %s", v->name, w, h,
                                 v->fit ? "fit to window" : "zoom");
    if (!v->fit) { char *z = g_strdup_printf("%s %d%%", text, (int)(v->zoom * 100 + 0.5)); g_free(text); text = z; }
    gtk_label_set_text(GTK_LABEL(v->info), text);
    g_free(text);
}
static void image_zoom(ImageViewer *v, double factor) {
    if (v->fit) { v->fit = FALSE; v->zoom = 1.0; }
    v->zoom = CLAMP(v->zoom * factor, 0.05, 16.0);
    image_viewer_apply(v);
}
static void image_zoom_in(GtkButton *b, gpointer d) { (void)b; image_zoom(d, 1.25); }
static void image_zoom_out(GtkButton *b, gpointer d) { (void)b; image_zoom(d, 0.8); }
static void image_zoom_actual(GtkButton *b, gpointer d) { (void)b; ImageViewer *v = d; v->fit = FALSE; v->zoom = 1.0; image_viewer_apply(v); }
static void image_zoom_fit(GtkButton *b, gpointer d) { (void)b; ImageViewer *v = d; v->fit = TRUE; image_viewer_apply(v); }
static void image_save_done(GObject *source, GAsyncResult *result, gpointer data) {
    ImageViewer *v = data; GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (file) {
        gsize len = 0; const void *bytes = g_bytes_get_data(v->bytes, &len);
        if (g_file_replace_contents(file, bytes, len, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL, &error)) {
            char *path = g_file_get_path(file), *msg = g_strdup_printf("Saved %s", path ? path : v->name);
            gtk_label_set_text(GTK_LABEL(v->info), msg); g_free(msg); g_free(path);
        } else gtk_label_set_text(GTK_LABEL(v->info), error->message);
        g_object_unref(file);
    }
    g_clear_error(&error);
}
static void image_save_clicked(GtkButton *b, gpointer d) {
    (void)b; ImageViewer *v = d;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Save image");
    gtk_file_dialog_set_initial_name(dialog, v->name);
    gtk_file_dialog_save(dialog, v->window, NULL, image_save_done, v);
    g_object_unref(dialog);
}
static void image_viewer_destroy(GtkWidget *w, gpointer d) {
    (void)w; ImageViewer *v = d;
    g_object_unref(v->texture); g_bytes_unref(v->bytes); g_free(v->name); g_free(v);
}
/* The image toolbar (zoom, fit, save) and scrolled picture, for embedding in any window. */
static GtkWidget *image_pane_new(GtkWindow *window, GdkTexture *texture, GBytes *bytes, const char *name) {
    ImageViewer *v = g_new0(ImageViewer, 1);
    v->texture = g_object_ref(texture); v->bytes = g_bytes_ref(bytes); v->name = g_strdup(name); v->fit = TRUE; v->zoom = 1.0;
    v->window = window;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(bar, 8); gtk_widget_set_margin_end(bar, 8); gtk_widget_set_margin_top(bar, 8);
    struct { const char *label; GCallback cb; } buttons[] = {
        {"Zoom in", G_CALLBACK(image_zoom_in)}, {"Zoom out", G_CALLBACK(image_zoom_out)},
        {"100%", G_CALLBACK(image_zoom_actual)}, {"Fit", G_CALLBACK(image_zoom_fit)}, {"Save image…", G_CALLBACK(image_save_clicked)}};
    for (guint i = 0; i < G_N_ELEMENTS(buttons); ++i) {
        GtkWidget *button = gtk_button_new_with_label(buttons[i].label);
        g_signal_connect(button, "clicked", buttons[i].cb, v);
        gtk_box_append(GTK_BOX(bar), button);
    }
    v->info = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(v->info), 0); gtk_widget_set_hexpand(v->info, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->info), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_margin_start(v->info, 8);
    gtk_box_append(GTK_BOX(bar), v->info);
    v->picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_widget_set_hexpand(v->picture, TRUE); gtk_widget_set_vexpand(v->picture, TRUE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), v->picture);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(box), bar); gtk_box_append(GTK_BOX(box), scroll);
    g_signal_connect(window, "destroy", G_CALLBACK(image_viewer_destroy), v);
    image_viewer_apply(v);
    return box;
}

/* ---- article window: contents, image, reply ---- */
typedef struct {
    const char *subject, *from, *date, *groups, *message_id, *references;
} ArticleMeta;

typedef struct {
    App *app;
    GtkWindow *window;
    char *subject, *from, *date, *groups, *message_id, *references, *text, *browsed_group;
} ArticleWindow;

typedef struct {
    App *app;
    GtkWindow *window;
    GtkWidget *from, *groups, *subject, *body, *status, *post;
    char *references;
} ReplyWindow;

static void reply_window_destroy(GtkWidget *w, gpointer d) { (void)w; ReplyWindow *rw = d; g_free(rw->references); g_free(rw); }

typedef struct { /* one POST in flight; the widgets are weak because the window may be closed meanwhile */
    TransferSettings settings;
    char *headers, *body;
    GtkWidget *status, *post;
} PostRequest;
static void post_request_free(gpointer data) {
    PostRequest *r = data;
    if (r->status) g_object_remove_weak_pointer(G_OBJECT(r->status), (gpointer *)&r->status);
    if (r->post) g_object_remove_weak_pointer(G_OBJECT(r->post), (gpointer *)&r->post);
    settings_clear(&r->settings); g_free(r->headers); g_free(r->body); g_free(r);
}
static void post_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source; (void)cancel;
    PostRequest *r = data; GError *error = NULL; NewsConnection n = {0};
    gboolean ok = news_connect(&n, &r->settings, NULL, &error) && news_post(&n, r->headers, r->body, &error);
    if (n.stream) { news_command(&n, "QUIT", NULL); news_close(&n); }
    if (ok) g_task_return_boolean(task, TRUE);
    else g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Posting failed"));
}
static void post_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source; (void)data;
    PostRequest *r = g_task_get_task_data(G_TASK(result));
    GError *error = NULL;
    gboolean ok = g_task_propagate_boolean(G_TASK(result), &error);
    if (r->status) gtk_label_set_text(GTK_LABEL(r->status), ok ? "Posted. The server accepted your reply." : error->message);
    if (r->post) gtk_widget_set_sensitive(r->post, !ok); /* never allow an accidental second post of the same reply */
    g_clear_error(&error);
}
static void reply_post_confirmed(GObject *source, GAsyncResult *result, gpointer data) {
    ReplyWindow *rw = data; GError *error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
    g_clear_error(&error);
    if (choice != 1) { gtk_label_set_text(GTK_LABEL(rw->status), "Not posted."); return; }
    App *app = rw->app;
    char *problem = NULL;
    GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(rw->body));
    GtkTextIter s, e; gtk_text_buffer_get_bounds(tb, &s, &e);
    char *body = gtk_text_buffer_get_text(tb, &s, &e, FALSE);
    char *headers = article_build_headers(entry_text(rw->from), entry_text(rw->groups), entry_text(rw->subject), rw->references, &problem);
    if (!headers) { gtk_label_set_text(GTK_LABEL(rw->status), problem); g_free(problem); g_free(body); return; }
    PostRequest *r = g_new0(PostRequest, 1);
    r->headers = headers; r->body = body;
    r->settings.host = g_strdup(entry_text(app->host));
    r->settings.user = g_strdup(entry_text(app->user)); r->settings.password = g_strdup(entry_text(app->password));
    r->settings.directory = g_strdup("."); r->settings.timeout = 20;
    r->settings.port = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->port));
    r->settings.security = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->security));
    r->status = rw->status; r->post = rw->post;
    g_object_add_weak_pointer(G_OBJECT(r->status), (gpointer *)&r->status);
    g_object_add_weak_pointer(G_OBJECT(r->post), (gpointer *)&r->post);
    g_free(app->post_from); app->post_from = g_strdup(entry_text(rw->from)); save_preferences(app); /* remember the From line */
    gtk_widget_set_sensitive(rw->post, FALSE);
    gtk_label_set_text(GTK_LABEL(rw->status), "Posting\u2026");
    GTask *task = g_task_new(NULL, NULL, post_finished, NULL);
    g_task_set_task_data(task, r, post_request_free);
    g_task_run_in_thread(task, post_worker); g_object_unref(task);
}
static void reply_post_clicked(GtkButton *button, gpointer data) {
    (void)button; ReplyWindow *rw = data;
    if (!*entry_text(rw->app->host)) { gtk_label_set_text(GTK_LABEL(rw->status), "Enter the NNTP server (and login) in the main window first."); return; }
    char *problem = NULL;
    char *check = article_build_headers(entry_text(rw->from), entry_text(rw->groups), entry_text(rw->subject), rw->references, &problem);
    if (!check) { gtk_label_set_text(GTK_LABEL(rw->status), problem); g_free(problem); return; }
    g_free(check);
    GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(rw->body));
    if (gtk_text_buffer_get_char_count(tb) == 0) { gtk_label_set_text(GTK_LABEL(rw->status), "The reply is empty."); return; }
    /* Posting is public and cannot be undone: always ask first. */
    char *message = g_strdup_printf("Post this reply to %s?", entry_text(rw->groups));
    char *detail = g_strdup_printf("It will be sent through %s and become public. It cannot be taken back.", entry_text(rw->app->host));
    GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", message);
    gtk_alert_dialog_set_detail(dialog, detail);
    const char *labels[] = {"Cancel", "Post", NULL};
    gtk_alert_dialog_set_buttons(dialog, labels); gtk_alert_dialog_set_cancel_button(dialog, 0); gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog, rw->window, NULL, reply_post_confirmed, rw);
    g_object_unref(dialog); g_free(message); g_free(detail);
}
static void reply_cancel_clicked(GtkButton *button, gpointer data) { (void)button; gtk_window_close(((ReplyWindow *)data)->window); }

static GtkWidget *labeled_entry(GtkWidget *grid, int row, const char *label, const char *text) {
    GtkWidget *l = gtk_label_new(label), *entry = gtk_entry_new();
    gtk_label_set_xalign(GTK_LABEL(l), 1); gtk_widget_set_hexpand(entry, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(entry), text ? text : "");
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1); gtk_grid_attach(GTK_GRID(grid), entry, 1, row, 1, 1);
    return entry;
}
static void open_reply_window(ArticleWindow *aw) {
    ReplyWindow *rw = g_new0(ReplyWindow, 1);
    rw->app = aw->app;
    rw->references = article_reply_references(aw->references, aw->message_id);
    rw->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(rw->window, "Reply");
    gtk_window_set_transient_for(rw->window, aw->window);
    gtk_window_set_default_size(rw->window, 720, 560);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12); gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    GtkWidget *grid = gtk_grid_new(); gtk_grid_set_column_spacing(GTK_GRID(grid), 8); gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    rw->from = labeled_entry(grid, 0, "From", aw->app->post_from);
    gtk_entry_set_placeholder_text(GTK_ENTRY(rw->from), "Your Name <you@example.com>");
    /* Default to the group being browsed; the original may be cross-posted to several. */
    char *first_group = NULL;
    if (aw->browsed_group && *aw->browsed_group) first_group = g_strdup(aw->browsed_group);
    else if (aw->groups) { char **parts = g_strsplit(aw->groups, ",", 2); first_group = g_strdup(g_strstrip(parts[0] ? parts[0] : "")); g_strfreev(parts); }
    rw->groups = labeled_entry(grid, 1, "Newsgroups", first_group); g_free(first_group);
    char *subject = article_reply_subject(aw->subject);
    rw->subject = labeled_entry(grid, 2, "Subject", subject); g_free(subject);
    gtk_box_append(GTK_BOX(box), grid);
    rw->body = gtk_text_view_new();
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(rw->body), TRUE); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(rw->body), GTK_WRAP_WORD_CHAR);
    char *quoted = article_reply_body(aw->from, aw->date, aw->text);
    GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(rw->body));
    gtk_text_buffer_set_text(tb, quoted, -1); g_free(quoted);
    GtkTextIter end; gtk_text_buffer_get_end_iter(tb, &end); gtk_text_buffer_place_cursor(tb, &end);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), rw->body);
    gtk_widget_set_vexpand(scroll, TRUE); gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    rw->status = gtk_label_new("Write your reply below the quoted text, then press Post.");
    gtk_label_set_xalign(GTK_LABEL(rw->status), 0); gtk_widget_set_hexpand(rw->status, TRUE); gtk_label_set_ellipsize(GTK_LABEL(rw->status), PANGO_ELLIPSIZE_END);
    rw->post = gtk_button_new_with_label("Post"); GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(rw->post, "suggested-action");
    g_signal_connect(rw->post, "clicked", G_CALLBACK(reply_post_clicked), rw);
    g_signal_connect(cancel, "clicked", G_CALLBACK(reply_cancel_clicked), rw);
    gtk_box_append(GTK_BOX(bar), rw->status); gtk_box_append(GTK_BOX(bar), cancel); gtk_box_append(GTK_BOX(bar), rw->post);
    gtk_box_append(GTK_BOX(box), bar);
    gtk_window_set_child(rw->window, box);
    g_signal_connect(rw->window, "destroy", G_CALLBACK(reply_window_destroy), rw);
    gtk_window_present(rw->window);
    gtk_widget_grab_focus(rw->body);
}
static void article_reply_clicked(GtkButton *button, gpointer data) { (void)button; open_reply_window(data); }
static void article_close_clicked(GtkButton *button, gpointer data) { (void)button; gtk_window_close(((ArticleWindow *)data)->window); }
static void article_window_destroy(GtkWidget *w, gpointer d) {
    (void)w; ArticleWindow *aw = d;
    g_free(aw->subject); g_free(aw->from); g_free(aw->date); g_free(aw->groups); g_free(aw->message_id);
    g_free(aw->references); g_free(aw->text); g_free(aw->browsed_group); g_free(aw);
}
static GtkWidget *meta_label(const char *label, const char *value, GtkWidget *grid, int row) {
    GtkWidget *k = gtk_label_new(label), *v = gtk_label_new(value && *value ? value : "\u2014");
    gtk_widget_add_css_class(k, "dim-label"); gtk_label_set_xalign(GTK_LABEL(k), 1); gtk_label_set_xalign(GTK_LABEL(v), 0);
    /* One ellipsized line each: wrapping labels report a huge minimum height at narrow widths. */
    gtk_label_set_selectable(GTK_LABEL(v), TRUE); gtk_label_set_ellipsize(GTK_LABEL(v), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(v), 90); gtk_label_set_width_chars(GTK_LABEL(v), 20);
    gtk_widget_set_hexpand(v, TRUE); gtk_grid_attach(GTK_GRID(grid), k, 0, row, 1, 1); gtk_grid_attach(GTK_GRID(grid), v, 1, row, 1, 1);
    return v;
}
/* The window for one article: headers, the text, an image if the article carries one, and Reply. */
static void open_article_window(App *app, const ArticleMeta *meta, const char *text, const char *note,
                                GdkTexture *texture, GBytes *image_bytes, const char *image_name,
                                gboolean allow_reply, const char *browsed_group) {
    ArticleWindow *aw = g_new0(ArticleWindow, 1);
    aw->app = app;
    aw->subject = g_strdup(meta->subject); aw->from = g_strdup(meta->from); aw->date = g_strdup(meta->date);
    aw->groups = g_strdup(meta->groups); aw->message_id = g_strdup(meta->message_id); aw->references = g_strdup(meta->references);
    aw->text = g_strdup(text); aw->browsed_group = g_strdup(browsed_group);
    aw->window = GTK_WINDOW(gtk_window_new());
    char *title = g_strdup_printf("%s", meta->subject && *meta->subject ? meta->subject : (image_name ? image_name : "Article"));
    gtk_window_set_title(aw->window, title); g_free(title);
    gtk_window_set_default_size(aw->window, 860, texture ? 880 : 640);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12); gtk_widget_set_margin_top(box, 10); gtk_widget_set_margin_bottom(box, 10);
    GtkWidget *grid = gtk_grid_new(); gtk_grid_set_column_spacing(GTK_GRID(grid), 10); gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    GtkWidget *subj = meta_label("Subject", meta->subject, grid, 0); gtk_widget_add_css_class(subj, "title-4");
    meta_label("From", meta->from, grid, 1); meta_label("Date", meta->date, grid, 2);
    meta_label("Newsgroups", meta->groups, grid, 3); meta_label("Message-ID", meta->message_id, grid, 4);
    gtk_box_append(GTK_BOX(box), grid);
    GtkWidget *tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE); gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), GTK_WRAP_WORD_CHAR); gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 8); gtk_text_view_set_right_margin(GTK_TEXT_VIEW(tv), 8);
    GString *shown = g_string_new(text ? text : "");
    if (note && *note) { if (shown->len) g_string_append(shown, "\n\n"); g_string_append(shown, note); }
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), shown->str, -1); g_string_free(shown, TRUE);
    GtkWidget *text_scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(text_scroll), tv);
    gtk_widget_set_vexpand(text_scroll, TRUE);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(text_scroll), 120);
    if (texture) { /* article text above, the image below */
        GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
        gtk_paned_set_start_child(GTK_PANED(paned), text_scroll);
        gtk_paned_set_end_child(GTK_PANED(paned), image_pane_new(aw->window, texture, image_bytes, image_name ? image_name : "image"));
        gtk_paned_set_position(GTK_PANED(paned), 150); gtk_widget_set_vexpand(paned, TRUE);
        gtk_box_append(GTK_BOX(box), paned);
    } else gtk_box_append(GTK_BOX(box), text_scroll);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8); gtk_widget_set_halign(bar, GTK_ALIGN_END);
    GtkWidget *reply = gtk_button_new_with_label("Reply"), *close = gtk_button_new_with_label("Close");
    gtk_widget_set_sensitive(reply, allow_reply);
    gtk_widget_set_tooltip_text(reply, allow_reply ? "Write a reply to this article" : "Replies are for articles, not files");
    g_signal_connect(reply, "clicked", G_CALLBACK(article_reply_clicked), aw);
    g_signal_connect(close, "clicked", G_CALLBACK(article_close_clicked), aw);
    gtk_box_append(GTK_BOX(bar), reply); gtk_box_append(GTK_BOX(bar), close); gtk_box_append(GTK_BOX(box), bar);
    gtk_window_set_child(aw->window, box);
    g_signal_connect(aw->window, "destroy", G_CALLBACK(article_window_destroy), aw);
    gtk_window_present(aw->window);
}
static void open_image_viewer(GdkTexture *texture, GBytes *bytes, const char *name) {
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    char *title = g_strdup_printf("Image \u2014 %s", name);
    gtk_window_set_title(window, title); g_free(title);
    gtk_window_set_default_size(window, 900, 700);
    gtk_window_set_child(window, image_pane_new(window, texture, bytes, name));
    gtk_window_present(window);
}
/* Case-insensitive filename check used before spending bandwidth on a non-image. */
static gboolean looks_like_image(const char *name) {
    static const char *exts[] = {".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".tif", ".tiff", ".avif", ".heic", NULL};
    for (int i = 0; name && exts[i]; ++i) if (ascii_icontains(name, exts[i])) return TRUE;
    return FALSE;
}
/* Unused name in dir for 'name'; an existing file of identical size counts as the same image. */
static char *image_destination(const char *dir, const char *name, gsize size) {
    const char *dot = strrchr(name, '.');
    char *stem = dot ? g_strndup(name, (gsize)(dot - name)) : g_strdup(name);
    for (int n = 0; n < 1000; ++n) {
        char *leaf = n ? g_strdup_printf("%s (%d)%s", stem, n, dot ? dot : "") : g_strdup(name);
        char *dest = g_build_filename(dir, leaf, NULL); g_free(leaf);
        GStatBuf st;
        if (g_stat(dest, &st) != 0 || (gsize)st.st_size == size) { g_free(stem); return dest; }
        g_free(dest);
    }
    g_free(stem);
    return NULL;
}
/* Loads the downloaded image, optionally keeps a copy, and opens the viewer.
 * Returns NULL on success or a malloc'd error message. 'r' is NULL when viewing an already-saved file. */
static char *show_image(App *app, const char *path, DownloadRequest *r, NewsFile *file) {
    GError *error = NULL; gchar *data = NULL; gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, &error)) {
        char *msg = g_strdup_printf("Cannot read image: %s", error->message); g_clear_error(&error); return msg;
    }
    GBytes *bytes = g_bytes_new_take(data, len);
    char *name = g_path_get_basename(path), *saved = NULL, *result = NULL;
    if (r) {
        if (r->save_copy && r->save_dir && *r->save_dir && g_mkdir_with_parents(r->save_dir, 0700) == 0) {
            char *dest = image_destination(r->save_dir, name, len);
            if (dest && (g_file_test(dest, G_FILE_TEST_EXISTS) || g_file_set_contents(dest, g_bytes_get_data(bytes, NULL), (gssize)len, NULL)))
                saved = dest;
            else g_free(dest);
        }
        g_unlink(path); /* the staging copy is never kept */
        if (file) {
            g_free(file->saved_path); file->saved_path = g_strdup(saved);
            g_free(file->status); file->status = g_strdup(saved ? "Complete — image saved" : "Image viewed (not saved)");
        }
    }
    GdkTexture *texture = gdk_texture_new_from_bytes(bytes, &error);
    if (texture) { /* shown in the article window, like an image found inside a text article */
        char *info = g_strdup_printf("%s%s%s", file ? file->title : name, file && file->group ? "\n" : "", file && file->group ? file->group : "");
        ArticleMeta meta = {file ? file->title : name, file ? file->author : NULL, NULL, file ? file->group : NULL, NULL, NULL};
        open_article_window(app, &meta, info, NULL, texture, bytes, name, FALSE, NULL);
        g_free(info); g_object_unref(texture);
    }
    else {
        result = g_strdup_printf("%s%s is not a supported image: %s", saved ? "Saved, but " : "", name, error->message);
        g_clear_error(&error);
    }
    g_free(saved); g_free(name); g_bytes_unref(bytes);
    return result;
}
static void show_download_error_window(App *app, const char *title, const char *details) {
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), title);
    gtk_window_set_default_size(GTK_WINDOW(window), 640, 360);
    gtk_window_set_transient_for(GTK_WINDOW(window), app->window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    GtkWidget *scroll = gtk_scrolled_window_new();
    GtkWidget *text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(text), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(text), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), details, -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), text);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), window);
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
}
static void show_download_errors(App *app, DownloadRequest *request, const GError *error) {
    GString *details = g_string_new(NULL);
    guint failures = 0;
    g_mutex_lock(&request->progress.mutex);
    for (guint i = 0; i < request->files->len; ++i) {
        NewsFile *file = g_ptr_array_index(request->files, i);
        if (!file->status || !g_str_has_prefix(file->status, "Incomplete — ")) continue;
        if (ascii_icontains(file->status, "cancel")) continue;
        g_string_append_printf(details, "%s\n  %s\n\n", file->title, file->status + strlen("Incomplete — "));
        failures++;
    }
    g_mutex_unlock(&request->progress.mutex);
    if (!failures && error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_string_append(details, error->message);
        failures++;
    }
    if (failures)
        show_download_error_window(app, failures == 1 ? "Download error" : "Download errors", details->str);
    g_string_free(details, TRUE);
}
static void transfer_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source; App *app = data;
    DownloadRequest *r = g_task_get_task_data(G_TASK(result));
    gboolean queue_was_cleared = app->clear_queue_on_finish;
    GError *error = NULL; char *output = g_task_propagate_pointer(G_TASK(result), &error);
    double elapsed = (g_get_monotonic_time() - r->started) / 1000000.0;
    if (r->files && r->files->len > 0) {
        if (app->clear_queue_on_finish) {
            g_mutex_lock(&r->progress.mutex);
            for (guint i = 0; i < r->files->len; ++i) {
                NewsFile *file = g_ptr_array_index(r->files, i);
                set_file_queued(app, file, FALSE);
                if (!file->saved_path) {
                    g_clear_pointer(&file->status, g_free);
                    file->progress = 0.0;
                    file->downloaded_bytes = 0;
                    file->bytes_per_second = 0.0;
                }
            }
            g_mutex_unlock(&r->progress.mutex);
            app->clear_queue_on_finish = FALSE;
        } else {
            for (guint i = 0; i < r->files->len; ++i) {
                NewsFile *file = g_ptr_array_index(r->files, i);
                if (file->saved_path) set_file_queued(app, file, FALSE);
            }
        }
        refresh_rows(app);
        manager_rebuild(app);
    } else if (output) {
        if (app->details) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->details)),
                                 *output ? output : "(This article has an empty body.)", -1);
    } else if (error) {
        char *shown = g_strdup_printf("Could not read the article:\n%s", error ? error->message : "Article reading was cancelled.");
        if (app->details) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->details)), shown, -1);
        g_free(shown);
    }
    char *message = g_strdup_printf("%s • %.2f seconds%s%s", output ? "Finished" : "Failed",
                                    elapsed, output && r->files ? " • " : "",
                                    output && r->files ? output : "");
    status(app, output ? message : (error ? error->message : "Download cancelled."));
    if (r->files && r->files->len && !queue_was_cleared)
        show_download_errors(app, r, error);
    if (output && r->view_image) {
        char *image_error = show_image(app, output, r, g_ptr_array_index(r->files, 0));
        if (image_error) {
            status(app, image_error);
            show_download_error_window(app, "Image download error", image_error);
            g_free(image_error);
        }
        refresh_rows(app);
    }
    gtk_label_set_text(GTK_LABEL(app->progress_label), message);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), output ? 1 : 0);
    manager_refresh(app, output ? "Finished" : (error ? error->message : "Cancelled"), output ? 1.0 : 0.0);
    gtk_label_set_text(GTK_LABEL(app->manager_speed_label), "Total download speed: —");
    g_free(message); g_free(output); g_clear_error(&error);
    if (app->busy && r->catalog_owner)
        app->pending_download_catalog = g_steal_pointer(&r->catalog_owner);
    app->active = NULL;
    g_clear_object(&app->download_cancel);
    set_download_busy(app, FALSE);
    manager_rebuild(app);
    if (app->closing && !app->reading && !app->busy &&
        !app->manager_building && !app->manager_build_tasks) g_main_loop_quit(app->loop);
}
/* Collects all checked/queued files plus any multi-selected files in O(N) time. */
static GPtrArray *collect_target_files(App *app, gboolean *had_incomplete, gboolean queued_only,
                                       NewsFile *single_file) {
    *had_incomplete = FALSE;
    if (!app->catalog) return NULL;
    GPtrArray *files = g_ptr_array_new();
    if (single_file) {
        if (file_has_parts(single_file)) g_ptr_array_add(files, single_file);
        else *had_incomplete = TRUE;
        return files;
    }
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    GHashTable *catalog_files = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (guint i = 0; i < app->catalog->files->len; ++i)
        g_hash_table_add(catalog_files, g_ptr_array_index(app->catalog->files, i));
    if (app->manager_store && !app->manager_building) {
        guint count = g_list_model_get_n_items(G_LIST_MODEL(app->manager_store));
        for (guint i = 0; i < count; ++i) {
            ViewerManagerRow *row = g_list_model_get_item(G_LIST_MODEL(app->manager_store), i);
            NewsFile *f = row->file;
            if (g_hash_table_contains(catalog_files, f) && f->queued) {
                if (file_has_parts(f)) {
                    g_hash_table_add(seen, f);
                    g_ptr_array_add(files, f);
                } else *had_incomplete = TRUE;
            }
            g_object_unref(row);
        }
    }
    for (guint i = 0; i < app->catalog->files->len; ++i) {
        NewsFile *f = g_ptr_array_index(app->catalog->files, i);
        if (g_hash_table_contains(seen, f)) continue;
        if (f->queued) {
            if (file_has_parts(f)) {
                g_hash_table_add(seen, f);
                g_ptr_array_add(files, f);
            } else *had_incomplete = TRUE;
        }
    }
    if (queued_only) {
        g_hash_table_destroy(seen);
        g_hash_table_destroy(catalog_files);
        return files;
    }
    GtkBitset *selected = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(app->selection));
    GtkBitsetIter iter;
    guint idx = 0;
    if (gtk_bitset_iter_init_first(&iter, selected, &idx)) {
        do {
            ViewerRow *row = g_list_model_get_item(G_LIST_MODEL(app->store), idx);
            if (row) {
                NewsFile *f = row->file ? row->file : (row->article ? row->article->file : NULL);
                if (f && !g_hash_table_contains(seen, f)) {
                    if (file_has_parts(f)) {
                        g_hash_table_add(seen, f);
                        g_ptr_array_add(files, f);
                    } else *had_incomplete = TRUE;
                }
                g_object_unref(row);
            }
        } while (gtk_bitset_iter_next(&iter, &idx));
    }
    gtk_bitset_unref(selected);
    g_hash_table_destroy(seen);
        g_hash_table_destroy(catalog_files);
    return files;
}
