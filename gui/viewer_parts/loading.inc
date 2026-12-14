static void load_row_free(gpointer data) {
    LoadRow *row = data;
    g_free(row->number); g_free(row->subject); g_free(row->author); g_free(row->date);
    g_free(row->group); g_free(row->message); g_free(row->refs); g_free(row);
}
static void load_request_free(gpointer data) {
    LoadRequest *r = data;
    g_ptr_array_unref(r->batch_rows);
    g_cond_clear(&r->stream_cond); g_mutex_clear(&r->stream_mutex);
    g_free(r->type); g_free(r->connection); g_free(r->group); g_free(r);
}
static void database_progress_update(App *app) {
    LoadRequest *r = app->loading;
    if (!r || !app->database_progress_bar) return;
    g_mutex_lock(&r->stream_mutex);
    guint64 total = r->total_rows, loaded = r->loaded_rows;
    gboolean estimated = r->total_estimated;
    g_mutex_unlock(&r->stream_mutex);
    double seconds = (g_get_monotonic_time() - r->started) / 1000000.0;
    if (r->groups_only || !total)
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(app->database_progress_bar));
    else
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->database_progress_bar),
                                      CLAMP((double)loaded / (double)total, 0.0, 1.0));
    char *text = r->groups_only ? g_strdup_printf("Opening database… %.1f seconds", seconds)
        : total && estimated ? g_strdup_printf("Headers read: %" G_GUINT64_FORMAT " of ~%" G_GUINT64_FORMAT
                                               " (estimate) • %.1f seconds", loaded, total, seconds)
        : total ? g_strdup_printf("Headers read: %" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT
                                  " • %.1f seconds", loaded, total, seconds)
        : g_strdup_printf("Headers read: %" G_GUINT64_FORMAT " • %.1f seconds", loaded, seconds);
    gtk_label_set_text(GTK_LABEL(app->database_progress_label), text);
    g_free(text);
}
static void stream_append_row(App *app, LoadRow *data, GHashTable *changed_files,
                              GPtrArray *new_rows) {
    if (!app->catalog) return;
    catalog_add(app->catalog, data->number, data->subject, data->author, data->date,
                data->group, data->message, data->refs);
    NewsArticle *article = g_ptr_array_index(app->catalog->articles, app->catalog->articles->len - 1);
    const char *group_filter = selected_group(app);
    gboolean files = view_mode(app) == 0, text_only = view_mode(app) == 2;
    gboolean hide_incomplete = gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_incomplete));
    gboolean hide_text = app->hide_text && gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_text));
    gboolean hide_spam = app->hide_spam && gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_spam));
    NewsFile *file = files ? article->file : NULL;
    if (group_filter && g_strcmp0(article->group, group_filter) != 0) return;
    if (text_only && article->yenc) return;
    if (hide_text && !files && !text_only && !article->yenc) return;
    NewsFile *owner = files ? file : article->file;
    if (hide_incomplete && owner && !file_has_headers(owner)) return;
    if (hide_spam && (files ?
        (file && catalog_likely_spam(file->title, file->author)) :
        catalog_likely_spam(article->subject, article->author))) return;
    if (files) {
        if (!file || !catalog_file_matches(file, entry_text(app->search))) return;
        gpointer encoded_pos = g_hash_table_lookup(app->stream_file_positions, file);
        if (encoded_pos) {
            g_hash_table_add(changed_files, file);
        } else {
            ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
            row->file = file;
            guint pos = g_list_model_get_n_items(G_LIST_MODEL(app->store)) + new_rows->len;
            g_ptr_array_add(new_rows, row);
            g_hash_table_insert(app->stream_file_positions, file, GUINT_TO_POINTER(pos + 1));
        }
    } else {
        if (!catalog_article_matches(article, entry_text(app->search))) return;
        ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
        row->article = article;
        g_ptr_array_add(new_rows, row);
    }
}
static gboolean load_batch_on_main(gpointer data) {
    LoadBatch *batch = data;
    LoadRequest *r = batch->request;
    GHashTable *changed_files = g_hash_table_new(g_direct_hash, g_direct_equal);
    GPtrArray *new_rows = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < batch->rows->len; ++i)
        stream_append_row(r->app, g_ptr_array_index(batch->rows, i), changed_files, new_rows);
    if (new_rows->len) {
        guint old_len = g_list_model_get_n_items(G_LIST_MODEL(r->app->store));
        g_list_store_splice(r->app->store, old_len, 0, new_rows->pdata, new_rows->len);
    }
    GHashTableIter iter;
    gpointer file_ptr;
    g_hash_table_iter_init(&iter, changed_files);
    while (g_hash_table_iter_next(&iter, &file_ptr, NULL)) {
        gpointer encoded_pos = g_hash_table_lookup(r->app->stream_file_positions, file_ptr);
        if (!encoded_pos) continue;
        ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
        row->file = file_ptr;
        gpointer items[] = {row};
        g_list_store_splice(r->app->store, GPOINTER_TO_UINT(encoded_pos) - 1, 1, items, 1);
        g_object_unref(row);
    }
    g_ptr_array_unref(new_rows); g_hash_table_unref(changed_files);
    g_mutex_lock(&r->stream_mutex);
    r->batch_pending = FALSE;
    g_cond_signal(&r->stream_cond);
    g_mutex_unlock(&r->stream_mutex);
    database_progress_update(r->app);
    g_ptr_array_unref(batch->rows);
    g_free(batch);
    return G_SOURCE_REMOVE;
}
static void load_flush_batch(LoadRequest *r) {
    if (!r->batch_rows->len) return;
    LoadBatch *batch = g_new0(LoadBatch, 1);
    batch->request = r;
    batch->rows = r->batch_rows;
    r->batch_rows = g_ptr_array_new_with_free_func(load_row_free);
    g_mutex_lock(&r->stream_mutex);
    while (r->batch_pending) g_cond_wait(&r->stream_cond, &r->stream_mutex);
    r->batch_pending = TRUE;
    g_mutex_unlock(&r->stream_mutex);
    GSource *source = g_idle_source_new();
    g_source_set_callback(source, load_batch_on_main, batch, NULL);
    g_source_attach(source, g_main_context_default());
    g_source_unref(source);
    g_mutex_lock(&r->stream_mutex);
    while (r->batch_pending) g_cond_wait(&r->stream_cond, &r->stream_mutex);
    g_mutex_unlock(&r->stream_mutex);
}
static void load_row_callback(gpointer data, const char *number, const char *subject,
                              const char *author, const char *date, const char *group,
                              const char *message, const char *refs) {
    LoadRequest *r = data;
    LoadRow *row = g_new0(LoadRow, 1);
    row->number = g_strdup(number); row->subject = g_strdup(subject); row->author = g_strdup(author);
    row->date = g_strdup(date); row->group = g_strdup(group); row->message = g_strdup(message);
    row->refs = g_strdup(refs);
    g_ptr_array_add(r->batch_rows, row);
    g_mutex_lock(&r->stream_mutex);
    r->loaded_rows++;
    g_mutex_unlock(&r->stream_mutex);
    if (r->batch_rows->len >= 128) load_flush_batch(r);
}
static void load_progress_callback(gpointer data, guint64 total, gboolean estimated) {
    LoadRequest *r = data;
    g_mutex_lock(&r->stream_mutex);
    r->total_rows = total;
    r->total_estimated = estimated;
    g_mutex_unlock(&r->stream_mutex);
}
static void catalog_merge_metadata(NewsCatalog *destination, NewsCatalog *source) {
    g_free(destination->resolved_database); destination->resolved_database = g_steal_pointer(&source->resolved_database);
    g_free(destination->resolved_connection); destination->resolved_connection = g_steal_pointer(&source->resolved_connection);
    g_free(destination->default_host); destination->default_host = g_steal_pointer(&source->default_host);
    g_free(destination->default_group); destination->default_group = g_steal_pointer(&source->default_group);
    g_free(destination->default_user); destination->default_user = g_steal_pointer(&source->default_user);
    if (destination->default_pass) { memset(destination->default_pass, 0, strlen(destination->default_pass)); g_free(destination->default_pass); }
    destination->default_pass = g_steal_pointer(&source->default_pass);
    destination->stored_ssl = source->stored_ssl; destination->stored_starttls = source->stored_starttls;
    destination->default_port = source->default_port; destination->default_security = source->default_security;
    destination->default_workers = source->default_workers;
    destination->has_default_security = source->has_default_security;
}
static void finish_pending_download_catalog(App *app) {
    NewsCatalog *source = app->pending_download_catalog;
    if (!source) return;
    gboolean same_database = app->catalog && app->catalog != source &&
        app->catalog->resolved_database && *app->catalog->resolved_database &&
        source->resolved_database && *source->resolved_database &&
        app->catalog->resolved_connection && *app->catalog->resolved_connection &&
        source->resolved_connection && *source->resolved_connection &&
        g_strcmp0(app->catalog->resolved_database, source->resolved_database) == 0 &&
        g_strcmp0(app->catalog->resolved_connection, source->resolved_connection) == 0;
    if (same_database) {
        for (guint i = 0; i < source->files->len; ++i) {
            NewsFile *downloaded = g_ptr_array_index(source->files, i);
            NewsFile *current = g_tree_lookup(app->catalog->index, downloaded->key);
            if (!current) continue;
            set_file_queued(app, current, downloaded->queued);
            current->size = downloaded->size;
            current->progress = downloaded->progress;
            current->downloading = FALSE;
            current->downloaded_bytes = downloaded->downloaded_bytes;
            current->bytes_per_second = downloaded->bytes_per_second;
            current->elapsed = downloaded->elapsed;
            g_free(current->status); current->status = g_strdup(downloaded->status);
            g_free(current->saved_path); current->saved_path = g_strdup(downloaded->saved_path);
        }
    }
    catalog_free(source);
    app->pending_download_catalog = NULL;
}
static void load_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source;
    LoadRequest *r = data; GError *error = NULL;
    NewsCatalog *catalog = catalog_load_ex(r->type, r->connection, cancel, &error, r->group, r->groups_only,
                                           r->groups_only ? NULL : load_row_callback, r,
                                           load_progress_callback, r);
    load_flush_batch(r);
    if (catalog) g_task_return_pointer(task, catalog, catalog_free);
    else g_task_return_error(task, error);
}
static void load_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    App *app = data; GError *error = NULL;
    LoadRequest *req = g_task_get_task_data(G_TASK(result));
    NewsCatalog *catalog = g_task_propagate_pointer(G_TASK(result), &error);
    app->loading = NULL;
    set_busy(app, FALSE);
    if (catalog) {
        if (req->groups_only) {
            g_list_store_remove_all(app->store);
            catalog_free(app->catalog);
            app->catalog = catalog;
        } else {
            catalog_merge_metadata(app->catalog, catalog);
            catalog_free(catalog);
            catalog = app->catalog;
        }
        if (req->groups_only) { /* just the group names: remember them, hold no articles */
            if (app->all_groups) g_ptr_array_unref(app->all_groups);
            app->all_groups = g_ptr_array_new_with_free_func(g_free);
            for (guint i = 0; i < catalog->groups->len; ++i) g_ptr_array_add(app->all_groups, g_strdup(g_ptr_array_index(catalog->groups, i)));
            g_free(app->loaded_group); app->loaded_group = NULL;
        } else {
            g_free(app->loaded_group); app->loaded_group = g_strdup(req->group ? req->group : "*");
        }
        guint cur_type = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
        if (catalog->resolved_connection && *catalog->resolved_connection) {
            gtk_editable_set_text(GTK_EDITABLE(app->connection), catalog->resolved_connection);
            database_fields_from_connection(app);
            if (cur_type <= 2) {
                g_free(app->conn_by_type[cur_type]);
                app->conn_by_type[cur_type] = g_strdup(catalog->resolved_connection);
            }
        }
        if (catalog->resolved_database && *catalog->resolved_database) {
            select_db_in_dropdown(app, catalog->resolved_database);
        }
        /* Settings stored in the database (nntp2sql --save-config) apply the first time that database is
         * opened, so later edits to the fields are not overwritten by a reload. */
        if (catalog->default_host && *catalog->default_host &&
            g_strcmp0(app->config_db, catalog->resolved_database) != 0) {
            g_free(app->config_db);
            app->config_db = g_strdup(catalog->resolved_database);
            gtk_editable_set_text(GTK_EDITABLE(app->host), catalog->default_host);
            if (catalog->default_user) gtk_editable_set_text(GTK_EDITABLE(app->user), catalog->default_user);
            if (catalog->default_pass) gtk_editable_set_text(GTK_EDITABLE(app->password), catalog->default_pass);
            if (catalog->default_port > 0)
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->port), catalog->default_port);
            if (catalog->has_default_security)
                gtk_drop_down_set_selected(GTK_DROP_DOWN(app->security), catalog->default_security);
            if (catalog->default_workers > 0)
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->workers), catalog->default_workers);
        }
        populate_groups(app);
        refresh_rows(app);
        save_preferences(app);
        char *message;
        if (req->groups_only) {
            message = g_strdup_printf("Opened %s \u2022 %u groups have articles. Choose a group above to load it (or \u201cAll groups\u201d to load everything).",
                                      catalog->resolved_database ? catalog->resolved_database : "database", app->all_groups->len);
            g_clear_pointer(&app->catalog, catalog_free); /* nothing but the group names was wanted */
        } else {
            message = g_strdup_printf("Loaded %s \u2022 %s \u2022 %u articles \u2022 %u candidate yEnc files. Header completeness is not a download verification.",
                                      catalog->resolved_database ? catalog->resolved_database : "database",
                                      req->group ? req->group : "all groups", catalog->articles->len, catalog->files->len);
        }
        status(app, message); g_free(message);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->database_progress_bar), 1.0);
        char *complete = req->groups_only ?
            g_strdup_printf("Database opened • %.1f seconds", (g_get_monotonic_time() - req->started) / 1000000.0) :
            g_strdup_printf("Read complete: %" G_GUINT64_FORMAT " headers • %.1f seconds",
                            req->loaded_rows, (g_get_monotonic_time() - req->started) / 1000000.0);
        gtk_label_set_text(GTK_LABEL(app->database_progress_label), complete);
        g_free(complete);
    } else {
        status(app, error->message);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->database_progress_bar),
                                      req->total_rows ? (double)req->loaded_rows / (double)req->total_rows : 0.0);
        char *failed = g_strdup_printf("Read stopped after %" G_GUINT64_FORMAT " headers • %.1f seconds",
                                       req->loaded_rows, (g_get_monotonic_time() - req->started) / 1000000.0);
        gtk_label_set_text(GTK_LABEL(app->database_progress_label), failed);
        g_free(failed);
        g_clear_error(&error);
    }
    finish_pending_download_catalog(app);
    sync_queued_files(app);
    manager_rebuild(app);
    if (app->closing && !app->download_busy && !app->reading && !app->busy &&
        !app->manager_building && !app->manager_build_tasks) g_main_loop_quit(app->loop);
}
static void start_load_request(App *app, const char *group, gboolean groups_only) {
    if (app->busy || app->queue_marking) return;
    database_connection_from_fields(app);
    guint type_idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(type_idx);
    if (!*entry_text(app->connection)) {
        gtk_editable_set_text(GTK_EDITABLE(app->connection), catalog_default_connection(type));
        database_fields_from_connection(app);
    }
    LoadRequest *r = g_new0(LoadRequest, 1);
    r->type = g_strdup(type);
    r->connection = g_strdup(entry_text(app->connection));
    r->group = g_strdup(group); r->groups_only = groups_only;
    r->app = app;
    r->started = g_get_monotonic_time();
    g_mutex_init(&r->stream_mutex);
    g_cond_init(&r->stream_cond);
    r->batch_rows = g_ptr_array_new_with_free_func(load_row_free);
    app->loading = r;
    if (!groups_only) {
        catalog_free(app->catalog);
        app->catalog = catalog_new();
        sync_queued_files(app);
        refresh_rows(app);
    }
    g_clear_object(&app->cancel); app->cancel = g_cancellable_new();
    GTask *task = g_task_new(NULL, app->cancel, load_finished, app);
    g_task_set_task_data(task, r, load_request_free);
    set_busy(app, TRUE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->database_progress_bar), 0.0);
    gtk_label_set_text(GTK_LABEL(app->database_progress_label), "Preparing database read…");
    char *msg = groups_only ? g_strdup("Opening database\u2026") : group ? g_strdup_printf("Loading %s\u2026", group) : g_strdup("Loading every group\u2026");
    status(app, msg); g_free(msg);
    g_task_run_in_thread(task, load_worker); g_object_unref(task);
}
static void stop_load_clicked(GtkButton *button, gpointer data) {
    App *app = data;
    if (!app->busy || !app->cancel) return;
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    gtk_label_set_text(GTK_LABEL(app->database_progress_label), "Stopping database read…");
    status(app, "Stopping database read…");
    g_cancellable_cancel(app->cancel);
}
/* Opening or reloading a database loads only its group list; articles load when a group is chosen. */
static void start_load(GtkButton *button, gpointer data) {
    (void)button;
    start_load_request(data, NULL, TRUE);
}
