static void start_transfer(App *app, const char *directory, gboolean queued_only, NewsFile *single_file) {
    if (app->busy || app->download_busy || app->manager_build_tasks || app->queue_marking) return;
    if (single_file && !single_file->queued) {
        status(app, "Queue the selected file before downloading it.");
        return;
    }
    gboolean had_incomplete = FALSE;
    GPtrArray *files = collect_target_files(app, &had_incomplete, queued_only, single_file);
    if (!files || files->len == 0) {
        if (files) g_ptr_array_unref(files);
        if (had_incomplete)
            status(app, "This file has missing or conflicting part headers. Import the missing headers before downloading.");
        else
            status(app, "Check or select one or more yEnc files first.");
        return;
    }
    if (!*entry_text(app->host) || !directory || !*directory) {
        g_ptr_array_unref(files);
        status(app, "Enter the NNTP server and download folder.");
        return;
    }
    DownloadRequest *r = g_new0(DownloadRequest, 1);
    r->app = app; r->files = files; r->started = g_get_monotonic_time();
    g_mutex_init(&r->progress.mutex);
    r->progress.files_total = files->len;
    r->settings.host = g_strdup(entry_text(app->host));
    r->settings.user = g_strdup(entry_text(app->user)); r->settings.password = g_strdup(entry_text(app->password));
    r->settings.directory = g_canonicalize_filename(directory, NULL);
    r->settings.port = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->port));
    r->settings.workers = (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->workers));
    r->settings.security = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->security));
    r->settings.retries = 2; r->settings.timeout = 20;
    save_preferences(app);
    r->catalog_owner = catalog_ref(app->catalog);
    g_clear_object(&app->download_cancel); app->download_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, app->download_cancel, transfer_finished, app);
    /* The coordinator checks cancellation before publication. A late cancellation
     * must not turn an already published, verified file into a reported failure. */
    g_task_set_check_cancellable(task, FALSE);
    g_task_set_task_data(task, r, request_free);
    app->clear_queue_on_finish = FALSE;
    app->active = r; set_download_busy(app, TRUE);
    char *start_msg = files->len > 1 ?
        g_strdup_printf("Downloading queue of %u files…", files->len) :
        g_strdup("Downloading…");
    status(app, start_msg); g_free(start_msg);
    gtk_label_set_text(GTK_LABEL(app->manager_speed_label), "Total download speed: Connecting…");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), 0);
    g_task_run_in_thread(task, transfer_worker); g_object_unref(task);
}
static gboolean tick(gpointer data) {
    App *app = data;
    if (app->loading) database_progress_update(app);
    if (app->active) {
        DownloadRequest *r = app->active;
        g_mutex_lock(&r->progress.mutex);
        guint ftotal = r->progress.files_total;
        guint fdone = r->progress.files_done;
        guint64 bytes = r->progress.bytes;
        gint64 first_byte_time = r->progress.first_byte_time;
        guint active_workers = r->progress.active_workers, worker_limit = r->progress.worker_limit;
        double active_fraction = 0.0;
        for (guint i = 0; i < r->files->len; ++i) {
            NewsFile *file = g_ptr_array_index(r->files, i);
            if (file->downloading)
                active_fraction += CLAMP(file->progress, 0.0, 1.0);
        }
        double fraction = ftotal
            ? CLAMP(((double)fdone + active_fraction) / ftotal, 0.0, 1.0)
            : 0.0;
        g_mutex_unlock(&r->progress.mutex);
        gint64 elapsed_us = MAX(g_get_monotonic_time() - r->started, 1);
        double rate = update_queue_download_rate(r, bytes, first_byte_time, g_get_monotonic_time());
        char *rate_text = bytes ? format_download_rate(rate) : g_strdup("—");
        char *received_text = bytes ? format_file_size(bytes) : g_strdup("0 B");
        char *speed_text = g_strdup_printf("Total download speed: %s • %s received • Workers %u/%u",
                                           rate_text, received_text, active_workers, worker_limit);
        const char *stage = bytes ? "Receiving data" :
                            active_workers ? "Connecting / waiting for first data" :
                            fdone ? "Processing next file" : "Starting workers";
        char *text;
        if (ftotal > 1) {
            text = g_strdup_printf("Queue: %u/%u files processed • %s • Workers %u/%u • %s received • %s • %.1f seconds",
                fdone, ftotal, stage, active_workers, worker_limit, received_text, rate_text,
                elapsed_us / 1000000.0);
        } else {
            text = g_strdup_printf("File: %.0f%% processed • %s • Workers %u/%u • %s received • %s • %.1f seconds",
                fraction * 100.0, stage, active_workers, worker_limit, received_text, rate_text,
                elapsed_us / 1000000.0);
        }
        gtk_label_set_text(GTK_LABEL(app->progress_label), text);
        gtk_label_set_text(GTK_LABEL(app->manager_speed_label), speed_text);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), CLAMP(fraction, 0.0, 1.0));
        manager_refresh(app, text, fraction);
        manager_update_rows(app);
        g_free(text); g_free(rate_text); g_free(received_text); g_free(speed_text);
    }
    return G_SOURCE_CONTINUE;
}
static void download_clicked(GtkButton *button, gpointer data) { (void)button; App *app = data; start_transfer(app, entry_text(app->directory), FALSE, NULL); }
static void manager_download_clicked(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    start_transfer(app, entry_text(app->directory), TRUE, NULL);
}
static void manager_download_one_clicked(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    ViewerManagerRow *row = manager_selected_row(app);
    if (!row) {
        manager_refresh(app, "Select a queued file first", 0);
        return;
    }
    start_transfer(app, entry_text(app->directory), FALSE, row->file);
    g_object_unref(row);
}
static gint manager_file_compare(gconstpointer left, gconstpointer right, gpointer data) {
    const NewsFile *a = *(NewsFile * const *)left;
    const NewsFile *b = *(NewsFile * const *)right;
    guint mode = GPOINTER_TO_UINT(data);
    NewsArticle *aa = file_first_article((NewsFile *)a), *bb = file_first_article((NewsFile *)b);
    if (mode == 1) return g_ascii_strcasecmp(a->author, b->author);
    if (mode == 2) return g_ascii_strcasecmp(aa ? aa->date : "", bb ? bb->date : "");
    if (mode == 3) return a->size < b->size ? -1 : a->size > b->size ? 1 : 0;
    if (mode == 4) return g_ascii_strcasecmp(a->status ? a->status : "Queued", b->status ? b->status : "Queued");
    return g_ascii_strcasecmp(a->title, b->title);
}
static void manager_add_file(App *app, GPtrArray *files, GHashTable *seen, NewsFile *file) {
    if (!file) return;
    g_mutex_lock(&app->queue_mutex);
    gboolean include = file->queued || file->saved_path || file->status || file->downloading;
    g_mutex_unlock(&app->queue_mutex);
    if (!include) return;
    if (!g_hash_table_contains(seen, file)) {
        g_hash_table_add(seen, file);
        g_ptr_array_add(files, file);
    }
}
static void manager_build_request_free(gpointer data) {
    ManagerBuildRequest *request = data;
    g_ptr_array_unref(request->catalogs);
    g_free(request);
}
static void manager_build_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source;
    ManagerBuildRequest *request = data;
    GPtrArray *files = g_ptr_array_new();
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (guint c = 0; c < request->catalogs->len; ++c) {
        NewsCatalog *catalog = g_ptr_array_index(request->catalogs, c);
        for (guint i = 0; i < catalog->files->len; ++i) {
            if ((i & 255U) == 0 && g_cancellable_is_cancelled(cancel)) {
                g_hash_table_unref(seen);
                g_ptr_array_unref(files);
                g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Queue list building was cancelled");
                return;
            }
            NewsFile *file = g_ptr_array_index(catalog->files, i);
            manager_add_file(request->app, files, seen, file);
        }
    }
    g_hash_table_unref(seen);
    g_ptr_array_sort_with_data(files, manager_file_compare, GUINT_TO_POINTER(request->sort_mode));
    g_task_return_pointer(task, files, (GDestroyNotify)g_ptr_array_unref);
}
static gboolean manager_append_rows(gpointer data) {
    App *app = data;
    const guint batch_size = 1024;
    guint count = MIN(batch_size, app->manager_build_files->len - app->manager_build_index);
    GPtrArray *rows = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < count; ++i) {
        ViewerManagerRow *row = g_object_new(VIEWER_TYPE_MANAGER_ROW, NULL);
        row->file = g_ptr_array_index(app->manager_build_files, app->manager_build_index + i);
        g_ptr_array_add(rows, row);
    }
    guint old_count = g_list_model_get_n_items(G_LIST_MODEL(app->manager_store));
    g_list_store_splice(app->manager_store, old_count, 0, rows->pdata, rows->len);
    g_ptr_array_unref(rows);
    app->manager_build_index += count;
    if (app->manager_build_files->len) {
        double fraction = (double)app->manager_build_index / app->manager_build_files->len;
        char *text = g_strdup_printf("Building queue list: %u/%u", app->manager_build_index,
                                     app->manager_build_files->len);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->manager_progress), fraction);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(app->manager_progress), text);
        g_free(text);
    }
    if (app->manager_build_index < app->manager_build_files->len)
        return G_SOURCE_CONTINUE;

    app->manager_append_source = 0;
    g_clear_pointer(&app->manager_build_files, g_ptr_array_unref);
    g_clear_pointer(&app->manager_build_catalogs, g_ptr_array_unref);
    app->manager_building = FALSE;
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
    manager_refresh(app, app->download_busy ? "Downloading…" : "Ready",
                    app->download_busy ? gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(app->progress_bar)) : 0.0);
    if (app->closing && !app->busy && !app->download_busy && !app->reading &&
        !app->manager_building && !app->manager_build_tasks)
        g_main_loop_quit(app->loop);
    return G_SOURCE_REMOVE;
}
static void manager_build_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    App *app = data;
    GTask *task = G_TASK(result);
    ManagerBuildRequest *request = g_task_get_task_data(task);
    if (app->manager_build_tasks) app->manager_build_tasks--;
    if (request->generation != app->manager_build_generation) {
        set_busy(app, app->busy);
        set_download_busy(app, app->download_busy);
        if (app->closing && !app->busy && !app->download_busy && !app->reading &&
            !app->manager_building && !app->manager_build_tasks)
            g_main_loop_quit(app->loop);
        return;
    }
    g_clear_object(&app->manager_build_cancel);
    GError *error = NULL;
    app->manager_build_files = g_task_propagate_pointer(task, &error);
    if (!app->manager_build_files) {
        app->manager_building = FALSE;
        set_busy(app, app->busy);
        set_download_busy(app, app->download_busy);
        manager_refresh(app, error ? error->message : "Could not build queue list", 0.0);
        g_clear_error(&error);
        if (app->closing && !app->busy && !app->download_busy && !app->reading &&
            !app->manager_building && !app->manager_build_tasks)
            g_main_loop_quit(app->loop);
        return;
    }
    if (app->closing) {
        g_clear_pointer(&app->manager_build_files, g_ptr_array_unref);
        app->manager_building = FALSE;
        set_busy(app, app->busy);
        set_download_busy(app, app->download_busy);
        if (!app->busy && !app->download_busy && !app->reading && !app->manager_build_tasks)
            g_main_loop_quit(app->loop);
        return;
    }
    app->manager_build_catalogs = g_ptr_array_new_with_free_func(catalog_free);
    for (guint i = 0; i < request->catalogs->len; ++i)
        g_ptr_array_add(app->manager_build_catalogs, catalog_ref(g_ptr_array_index(request->catalogs, i)));
    app->manager_build_index = 0;
    app->manager_append_source = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, manager_append_rows, app, NULL);
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
}
static void manager_add_build_catalog(ManagerBuildRequest *request, NewsCatalog *catalog) {
    if (!catalog) return;
    for (guint i = 0; i < request->catalogs->len; ++i)
        if (g_ptr_array_index(request->catalogs, i) == catalog) return;
    g_ptr_array_add(request->catalogs, catalog_ref(catalog));
}
static void manager_rebuild(App *app) {
    if (!app->manager_store || app->closing) return;
    if (app->download_busy) return;
    if (app->manager_build_cancel) g_cancellable_cancel(app->manager_build_cancel);
    if (app->manager_append_source) {
        g_source_remove(app->manager_append_source);
        app->manager_append_source = 0;
    }
    g_clear_pointer(&app->manager_build_files, g_ptr_array_unref);
    g_clear_pointer(&app->manager_build_catalogs, g_ptr_array_unref);
    app->manager_build_generation++;
    app->manager_building = TRUE;
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
    g_list_store_remove_all(app->manager_store);
    g_hash_table_remove_all(app->manager_visible_rows);
    manager_refresh(app, "Preparing queue list…", 0.0);

    ManagerBuildRequest *request = g_new0(ManagerBuildRequest, 1);
    request->app = app;
    request->sort_mode = app->manager_sort_mode;
    request->generation = app->manager_build_generation;
    request->catalogs = g_ptr_array_new_with_free_func(catalog_free);
    manager_add_build_catalog(request, app->catalog);
    manager_add_build_catalog(request, app->pending_download_catalog);
    if (app->active) manager_add_build_catalog(request, app->active->catalog_owner);
    g_clear_object(&app->manager_build_cancel);
    app->manager_build_cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, app->manager_build_cancel, manager_build_finished, app);
    g_task_set_task_data(task, request, manager_build_request_free);
    app->manager_build_tasks++;
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
    g_task_run_in_thread(task, manager_build_worker);
    g_object_unref(task);
}
static void manager_row_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory; (void)data;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *keys[] = {"subject", "article", "poster", "date", "size", "state"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); ++i) {
        GtkWidget *label = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(label, i == 0);
        gtk_widget_set_size_request(label, i == 0 ? 240 : i == 1 ? 100 : i == 2 ? 150 : i == 3 ? 150 : i == 4 ? 90 : 170, -1);
        gtk_box_append(GTK_BOX(box), label);
        g_object_set_data_full(G_OBJECT(item), keys[i], g_object_ref(label), g_object_unref);
    }
    GtkWidget *progress = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress), TRUE);
    gtk_widget_set_size_request(progress, 120, -1);
    gtk_box_append(GTK_BOX(box), progress);
    g_object_set_data_full(G_OBJECT(item), "progress", g_object_ref(progress), g_object_unref);
    gtk_list_item_set_child(item, box);
}
static void manager_row_update(App *app, ViewerManagerRow *row) {
    if (!row->file || !row->state || !row->progress) return;
    NewsFile *f = row->file;
    if (app->active) g_mutex_lock(&app->active->progress.mutex);
    double fraction = CLAMP(f->progress, 0.0, 1.0);
    gboolean downloading = f->downloading;
    double rate = f->bytes_per_second;
    gboolean queued = f->queued;
    gboolean failed = f->status && g_str_has_prefix(f->status, "Incomplete — ");
    gboolean downloaded = f->saved_path != NULL;
    gboolean partial = f->status && g_str_has_prefix(f->status, "Saved partial — ");
    const char *error_status = f->status;
    char *size = format_file_size(f->size);
    char *article = NULL;
    NewsArticle *a = file_first_article(f);
    article = a ? g_strdup_printf("#%" G_GINT64_FORMAT " (%u/%u)", a->number, f->parts_count, f->total) : g_strdup("—");
    const char *state = downloading ? "Downloading" : failed ? "Failed" :
                        queued ? "Queued" : partial ? "Partial" : downloaded ? "Downloaded" :
                        error_status ? error_status : "Idle";
    gtk_label_set_text(GTK_LABEL(row->subject), f->title);
    gtk_label_set_text(GTK_LABEL(row->article), article);
    gtk_label_set_text(GTK_LABEL(row->poster), a && a->author ? a->author : f->author);
    gtk_label_set_text(GTK_LABEL(row->date), a && a->date ? a->date : "—");
    gtk_label_set_text(GTK_LABEL(row->size), size);
    gtk_label_set_text(GTK_LABEL(row->state), state);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(row->progress), fraction);
    char *progress_text = NULL;
    if (downloading) {
        if (rate > 0.0) {
            char *rate_text = format_download_rate(rate);
            progress_text = g_strdup_printf("Downloading %.0f%% • %s", fraction * 100.0, rate_text);
            g_free(rate_text);
        } else {
            progress_text = g_strdup_printf("Downloading %.0f%% • Waiting for data", fraction * 100.0);
        }
    }
    else if (failed)
        progress_text = g_strdup("Failed");
    else if (downloaded)
        progress_text = g_strdup(partial ? "Saved partial" : "Downloaded");
    else
        progress_text = g_strdup(queued ? "Queued" : "Idle");
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(row->progress), progress_text);
    g_free(progress_text);
    g_free(article);
    g_free(size);
    if (app->active) g_mutex_unlock(&app->active->progress.mutex);
}
static void manager_row_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory;
    App *app = data;
    ViewerManagerRow *row = VIEWER_MANAGER_ROW(gtk_list_item_get_item(item));
    if (app->manager_visible_rows) g_hash_table_insert(app->manager_visible_rows, row->file, row);
    row->subject = g_object_get_data(G_OBJECT(item), "subject");
    row->article = g_object_get_data(G_OBJECT(item), "article");
    row->poster = g_object_get_data(G_OBJECT(item), "poster");
    row->date = g_object_get_data(G_OBJECT(item), "date");
    row->size = g_object_get_data(G_OBJECT(item), "size");
    row->state = g_object_get_data(G_OBJECT(item), "state");
    row->progress = g_object_get_data(G_OBJECT(item), "progress");
    manager_row_update(app, row);
}
static void manager_row_unbind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory;
    App *app = data;
    ViewerManagerRow *row = VIEWER_MANAGER_ROW(gtk_list_item_get_item(item));
    if (row && app->manager_visible_rows &&
        g_hash_table_lookup(app->manager_visible_rows, row->file) == row)
        g_hash_table_remove(app->manager_visible_rows, row->file);
    if (row) row->subject = row->article = row->poster = row->date = row->size =
                 row->state = row->progress = NULL;
}
static void manager_update_rows(App *app) {
    if (!app->manager_visible_rows) return;
    GHashTableIter iter;
    gpointer value;
    g_hash_table_iter_init(&iter, app->manager_visible_rows);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        manager_row_update(app, value);
}
static ViewerManagerRow *manager_selected_row(App *app) {
    if (!app->manager_selection) return NULL;
    guint position = gtk_single_selection_get_selected(app->manager_selection);
    if (position == GTK_INVALID_LIST_POSITION) return NULL;
    return g_list_model_get_item(G_LIST_MODEL(app->manager_store), position);
}
static void manager_sort_changed(GObject *object, GParamSpec *pspec, gpointer data) {
    (void)object; (void)pspec;
    App *app = data;
    app->manager_sort_mode = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->manager_sort));
    manager_rebuild(app);
}
static void manager_remove_clicked(GtkButton *button, gpointer data) {
    (void)button; App *app = data;
    ViewerManagerRow *row = manager_selected_row(app);
    if (!row) { manager_refresh(app, "Select a queue entry first", 0); return; }
    set_file_queued(app, row->file, FALSE);
    if (!row->file->saved_path) {
        g_clear_pointer(&row->file->status, g_free);
        row->file->progress = 0.0;
        row->file->downloaded_bytes = 0;
        row->file->bytes_per_second = 0.0;
    }
    g_object_unref(row); manager_rebuild(app); refresh_rows(app);
    manager_refresh(app, "Removed from queue", 0);
}
static void manager_delete_clicked(GtkButton *button, gpointer data) {
    (void)button; App *app = data;
    if (app->download_busy) { manager_refresh(app, "Stop the active download before deleting files", 0); return; }
    ViewerManagerRow *row = manager_selected_row(app);
    if (!row) { manager_refresh(app, "Select a downloaded or partial entry first", 0); return; }
    NewsFile *f = row->file;
    if (f->saved_path) {
        if (g_unlink(f->saved_path) != 0 && errno != ENOENT) {
            status(app, "Could not delete the downloaded file");
        } else {
            g_free(f->saved_path); f->saved_path = NULL;
            g_free(f->status); f->status = g_strdup("Deleted from disk");
        }
    } else {
        g_free(f->status); f->status = g_strdup("Partial download discarded");
    }
    g_object_unref(row); manager_rebuild(app); refresh_rows(app);
    manager_refresh(app, "Downloaded/partial file deleted", 0);
}
static void manager_clear_clicked(GtkButton *button, gpointer data) {
    (void)button; App *app = data;
    clear_all_queued(app);
}
static void clear_catalog_queue(App *app, NewsCatalog *catalog) {
    if (!catalog) return;
    for (guint i = 0; i < catalog->files->len; ++i) {
        NewsFile *file = g_ptr_array_index(catalog->files, i);
        gboolean was_queued = file->queued;
        set_file_queued(app, file, FALSE);
        if (was_queued && !file->saved_path) {
            g_clear_pointer(&file->status, g_free);
            file->progress = 0.0;
            file->downloaded_bytes = 0;
            file->bytes_per_second = 0.0;
        }
    }
    for (guint i = 0; i < catalog->articles->len; ++i) {
        NewsArticle *article = g_ptr_array_index(catalog->articles, i);
        article->queued = FALSE;
    }
}
static void clear_all_queued(App *app) {
    app->clear_queue_on_finish = app->download_busy;
    if (app->download_busy && app->download_cancel) g_cancellable_cancel(app->download_cancel);
    if (app->active) g_mutex_lock(&app->active->progress.mutex);
    clear_catalog_queue(app, app->catalog);
    if (app->pending_download_catalog != app->catalog)
        clear_catalog_queue(app, app->pending_download_catalog);
    if (app->active && app->active->catalog_owner != app->catalog &&
        app->active->catalog_owner != app->pending_download_catalog)
        clear_catalog_queue(app, app->active->catalog_owner);
    if (app->active) g_mutex_unlock(&app->active->progress.mutex);
    if (!app->download_busy) refresh_rows(app);
    manager_rebuild(app);
    manager_update_rows(app);
    const char *message = app->download_busy ? "Stopping downloads and clearing queue…" : "Queue cleared";
    status(app, message);
    manager_refresh(app, message, 0);
}
static void manager_refresh(App *app, const char *message, double fraction) {
    if (!app->manager_progress) return;
    GtkProgressBar *bar = GTK_PROGRESS_BAR(app->manager_progress);
    gtk_progress_bar_set_fraction(bar, CLAMP(fraction, 0.0, 1.0));
    char *text = g_strdup_printf("%u queued • %s", count_queued_files(app), message && *message ? message : "Ready");
    gtk_progress_bar_set_text(bar, text);
    g_free(text);
}
static void build_download_manager(App *app, GtkWidget *box) {
    app->manager_progress = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(app->manager_progress), TRUE);
    gtk_box_append(GTK_BOX(box), app->manager_progress);
    GtkWidget *manager_header = gtk_label_new("Name / file                                      Article        Poster                 Date                 Size        State");
    gtk_label_set_xalign(GTK_LABEL(manager_header), 0);
    gtk_box_append(GTK_BOX(box), manager_header);
    app->manager_store = g_list_store_new(VIEWER_TYPE_MANAGER_ROW);
    app->manager_visible_rows = g_hash_table_new(g_direct_hash, g_direct_equal);
    app->manager_selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(app->manager_store)));
    GtkListItemFactory *manager_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(manager_factory, "setup", G_CALLBACK(manager_row_setup), app);
    g_signal_connect(manager_factory, "bind", G_CALLBACK(manager_row_bind), app);
    g_signal_connect(manager_factory, "unbind", G_CALLBACK(manager_row_unbind), app);
    app->manager_list = gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(app->manager_selection)), manager_factory);
    GtkWidget *manager_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(manager_scroll), app->manager_list);
    gtk_widget_set_size_request(manager_scroll, -1, 190);
    gtk_box_append(GTK_BOX(box), manager_scroll);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->manager_download = gtk_button_new_with_label("Download queued files");
    app->manager_download_one = gtk_button_new_with_label("Download selected file");
    app->manager_cancel = gtk_button_new_with_label("Stop download");
    app->manager_remove = gtk_button_new_with_label("Remove from queue");
    app->manager_delete = gtk_button_new_with_label("Delete file");
    app->manager_clear = gtk_button_new_with_label("Clear queue");
    const char *sorts[] = {"Subject", "Poster", "Date", "Size", "Status", NULL};
    app->manager_sort = gtk_drop_down_new_from_strings(sorts);
    gtk_widget_set_tooltip_text(app->manager_sort, "Sort the download queue");
    gtk_box_append(GTK_BOX(buttons), app->manager_download);
    gtk_box_append(GTK_BOX(buttons), app->manager_download_one);
    gtk_box_append(GTK_BOX(buttons), app->manager_cancel);
    gtk_box_append(GTK_BOX(buttons), app->manager_remove);
    gtk_box_append(GTK_BOX(buttons), app->manager_delete);
    gtk_box_append(GTK_BOX(buttons), app->manager_clear);
    gtk_box_append(GTK_BOX(buttons), gtk_label_new("Sort:"));
    gtk_box_append(GTK_BOX(buttons), app->manager_sort);
    gtk_box_append(GTK_BOX(box), buttons);
    app->manager_speed_label = gtk_label_new("Total download speed: —");
    gtk_label_set_xalign(GTK_LABEL(app->manager_speed_label), 0);
    gtk_widget_set_hexpand(app->manager_speed_label, TRUE);
    gtk_box_append(GTK_BOX(box), app->manager_speed_label);
    g_signal_connect(app->manager_download, "clicked", G_CALLBACK(manager_download_clicked), app);
    g_signal_connect(app->manager_download_one, "clicked", G_CALLBACK(manager_download_one_clicked), app);
    g_signal_connect(app->manager_cancel, "clicked", G_CALLBACK(cancel_clicked), app);
    g_signal_connect(app->manager_remove, "clicked", G_CALLBACK(manager_remove_clicked), app);
    g_signal_connect(app->manager_delete, "clicked", G_CALLBACK(manager_delete_clicked), app);
    g_signal_connect(app->manager_clear, "clicked", G_CALLBACK(manager_clear_clicked), app);
    g_signal_connect(app->manager_sort, "notify::selected", G_CALLBACK(manager_sort_changed), app);
    manager_rebuild(app);
    manager_refresh(app, app->download_busy ? "Downloading…" : "Ready", app->download_busy ? gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(app->progress_bar)) : 0.0);
    set_download_busy(app, app->download_busy);
}
/* ---- Read article: fetch the whole article and show it in its own window ---- */
typedef struct {
    App *app;
    TransferSettings settings;
    NewsArticle article;               /* identifies the article for the server; strings below are owned here */
    char *subject, *author, *date, *group, *message, *refs;
} ReadRequest;
