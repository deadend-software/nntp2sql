#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#include <gtk/gtk.h>
#include "../transfer.h"
#include "../article.h"
#include "../icon.h"

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "0.78beta"
#endif
#define ISOTOPE_VERSION PACKAGE_VERSION

#define VIEWER_TYPE_ROW (viewer_row_get_type())
G_DECLARE_FINAL_TYPE(ViewerRow, viewer_row, VIEWER, ROW, GObject)
struct _ViewerRow {
    GObject parent_instance;
    NewsFile *file;
    NewsArticle *article;
    guint depth; /* reply depth when shown threaded */
    GListStore *children; /* owned child rows for threaded article trees */
};
G_DEFINE_TYPE(ViewerRow, viewer_row, G_TYPE_OBJECT)
static void viewer_row_init(ViewerRow *self) { (void)self; }
static void viewer_row_finalize(GObject *object) {
    ViewerRow *row = VIEWER_ROW(object);
    g_clear_object(&row->children);
    G_OBJECT_CLASS(viewer_row_parent_class)->finalize(object);
}
static void viewer_row_class_init(ViewerRowClass *klass) {
    G_OBJECT_CLASS(klass)->finalize = viewer_row_finalize;
}

#define VIEWER_TYPE_MANAGER_ROW (viewer_manager_row_get_type())
G_DECLARE_FINAL_TYPE(ViewerManagerRow, viewer_manager_row, VIEWER, MANAGER_ROW, GObject)
struct _ViewerManagerRow {
    GObject parent_instance;
    NewsFile *file; /* borrowed from App.catalog */
    GtkWidget *subject, *article, *poster, *date, *size, *state, *progress;
};
G_DEFINE_TYPE(ViewerManagerRow, viewer_manager_row, G_TYPE_OBJECT)
static void viewer_manager_row_init(ViewerManagerRow *self) { (void)self; }
static void viewer_manager_row_class_init(ViewerManagerRowClass *klass) { (void)klass; }

typedef struct App App;
typedef struct LoadRequest LoadRequest;
typedef struct {
    App *app;
    NewsCatalog *catalog_owner;
    GPtrArray *files; /* borrowed NewsFile* pointers for single or queued batch download */
    TransferSettings settings;
    TransferProgress progress;
    gint64 started;
    gboolean view_image, save_copy; /* open an image; save a copy */
    char *temp_dir, *save_dir;
    GArray *rate_samples;
} DownloadRequest;
typedef struct {
    gint64 time;
    guint64 bytes;
} DownloadRateSample;

struct App {
    GtkWindow *window, *settings_window;
    GtkWidget *connection, *sqlite_browse, *dbtype, *db_dropdown, *detect_dbs, *load, *connect, *search, *mode, *hide_incomplete, *group_dropdown, *host, *port, *user, *password;
    GtkWidget *db_fields, *db_path, *db_host, *db_port, *db_name, *db_user, *db_password;
    GtkWidget *settings_button;
    GtkWidget *security, *workers, *directory, *browse, *download, *download_to, *read;
    GtkWidget *queue_selected, *check_all, *clear_queue, *view_image, *auto_text, *save_images;
    GtkWidget *summary, *progress_label, *progress_bar, *details, *read_status;
    GtkWidget *database_progress_label, *database_progress_bar, *stop_load;
    GtkWidget *manager_progress, *manager_speed_label, *manager_list, *manager_download, *manager_download_one, *manager_cancel, *manager_remove, *manager_delete, *manager_clear, *manager_sort;
    GListStore *manager_store;
    GtkSingleSelection *manager_selection;
    guint manager_sort_mode;
    GtkStringList *db_list, *group_list;
    GListStore *store;
    GtkMultiSelection *selection;
    GtkTreeListModel *tree_model;
    GtkWidget *list_widget, *sort;
    guint sort_mode;
    NewsCatalog *catalog, *pending_download_catalog;
    guint queued_count;
    GMutex queue_mutex;
    GHashTable *queue_count_files;
    GHashTable *visible_rows;
    GHashTable *manager_visible_rows;
    GtkBitset *queue_mark_selection;
    guint64 queue_mark_index, queue_mark_total, queue_mark_affected;
    guint queue_mark_source;
    gboolean queue_mark_all, queue_mark_queued, queue_marking;
    GCancellable *manager_build_cancel;
    GPtrArray *manager_build_files;
    GPtrArray *manager_build_catalogs;
    guint manager_build_index, manager_build_generation, manager_append_source, manager_build_tasks;
    gboolean manager_building;
    LoadRequest *loading;
    GHashTable *stream_file_positions;
    GCancellable *cancel;
    GCancellable *download_cancel;
    GCancellable *read_cancel;
    DownloadRequest *active;
    gboolean busy, download_busy, reading, closing, updating_dbs, updating_groups, binding_row, clear_queue_on_finish;
    guint current_dbtype;
    char *conn_by_type[3];
    GMainLoop *loop;
    char *preferences;
    char *config_db; /* database whose stored nntp2sql settings were last applied */
    GPtrArray *all_groups; /* names of every group that has articles; the articles load per group */
    char *loaded_group;    /* group whose articles are loaded; "*" = every group; NULL = none yet */
    GtkWidget *hide_text;
    GtkWidget *hide_spam;
    char *post_from; /* "Name <addr>" used when replying */
};

typedef struct {
    App *app;
    GPtrArray *catalogs;
    guint sort_mode, generation;
} ManagerBuildRequest;

static const char *backend_type_name(guint idx) {
    static const char *types[] = {"sqlite", "mysql", "postgres"};
    return types[idx <= 2 ? idx : 0];
}

static void status(App *app, const char *message) {
    gtk_label_set_text(GTK_LABEL(app->summary), message);
}
static const char *entry_text(GtkWidget *entry) {
    return gtk_editable_get_text(GTK_EDITABLE(entry));
}
static void set_busy(App *app, gboolean busy) {
    app->busy = busy;
    gtk_widget_set_sensitive(app->load, !busy && !app->manager_building && !app->queue_marking);
    if (app->connect) gtk_widget_set_sensitive(app->connect, !busy && !app->manager_building && !app->queue_marking);
    if (app->detect_dbs) gtk_widget_set_sensitive(app->detect_dbs, !busy);
    if (app->stop_load) gtk_widget_set_sensitive(app->stop_load, busy);
    gtk_widget_set_sensitive(app->download, !busy && !app->download_busy && !app->manager_build_tasks && !app->queue_marking);
    if (app->view_image) gtk_widget_set_sensitive(app->view_image, !busy && !app->download_busy && !app->manager_build_tasks && !app->queue_marking);
    gtk_widget_set_sensitive(app->download_to, !busy && !app->download_busy && !app->manager_build_tasks && !app->queue_marking);
    gtk_widget_set_sensitive(app->read, !busy && !app->reading && !app->manager_build_tasks && !app->queue_marking);
    gtk_widget_set_sensitive(app->queue_selected, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    gtk_widget_set_sensitive(app->check_all, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    gtk_widget_set_sensitive(app->clear_queue, !busy && !app->manager_building && !app->queue_marking);
    if (app->group_dropdown) gtk_widget_set_sensitive(app->group_dropdown, !busy && !app->manager_building && !app->queue_marking);
    if (app->sort) gtk_widget_set_sensitive(app->sort, !busy && !app->download_busy && !app->queue_marking);
    if (app->manager_clear) gtk_widget_set_sensitive(app->manager_clear, !busy);
    if (app->manager_list) gtk_widget_set_sensitive(app->manager_list, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    if (app->manager_sort) gtk_widget_set_sensitive(app->manager_sort, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    if (app->manager_download) gtk_widget_set_sensitive(app->manager_download, !busy && !app->download_busy && !app->manager_build_tasks && !app->queue_marking);
    if (app->manager_download_one) gtk_widget_set_sensitive(app->manager_download_one, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    if (app->manager_remove) gtk_widget_set_sensitive(app->manager_remove, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    if (app->manager_delete) gtk_widget_set_sensitive(app->manager_delete, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
    if (app->manager_clear) gtk_widget_set_sensitive(app->manager_clear, !busy && !app->manager_building && !app->queue_marking);
    if (app->list_widget) gtk_widget_set_sensitive(app->list_widget, !busy && !app->download_busy && !app->manager_building && !app->queue_marking);
}
static void set_download_busy(App *app, gboolean busy) {
    app->download_busy = busy;
    gtk_widget_set_sensitive(app->download, !busy && !app->busy && !app->manager_build_tasks && !app->queue_marking);
    if (app->view_image) gtk_widget_set_sensitive(app->view_image, !busy && !app->busy && !app->manager_build_tasks && !app->queue_marking);
    gtk_widget_set_sensitive(app->download_to, !busy && !app->busy && !app->manager_build_tasks && !app->queue_marking);
    gtk_widget_set_sensitive(app->queue_selected, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    gtk_widget_set_sensitive(app->check_all, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    gtk_widget_set_sensitive(app->clear_queue, !app->busy && !app->manager_building && !app->queue_marking);
    if (app->list_widget) gtk_widget_set_sensitive(app->list_widget, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->search) gtk_widget_set_sensitive(app->search, !busy && !app->busy && !app->queue_marking);
    if (app->mode) gtk_widget_set_sensitive(app->mode, !busy && !app->busy && !app->queue_marking);
    if (app->sort) gtk_widget_set_sensitive(app->sort, !busy && !app->busy && !app->queue_marking);
    if (app->group_dropdown) gtk_widget_set_sensitive(app->group_dropdown, !app->busy && !app->manager_building && !app->queue_marking);
    if (app->hide_text) gtk_widget_set_sensitive(app->hide_text, !busy && !app->busy && !app->queue_marking);
    if (app->hide_incomplete) gtk_widget_set_sensitive(app->hide_incomplete, !busy && !app->busy && !app->queue_marking);
    if (app->hide_spam) gtk_widget_set_sensitive(app->hide_spam, !busy && !app->busy && !app->queue_marking);
    if (app->manager_list) gtk_widget_set_sensitive(app->manager_list, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->manager_sort) gtk_widget_set_sensitive(app->manager_sort, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->manager_download) gtk_widget_set_sensitive(app->manager_download, !busy && !app->busy && !app->manager_build_tasks && !app->queue_marking);
    if (app->manager_download_one) gtk_widget_set_sensitive(app->manager_download_one, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->manager_cancel) gtk_widget_set_sensitive(app->manager_cancel, busy);
    if (app->manager_remove) gtk_widget_set_sensitive(app->manager_remove, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->manager_delete) gtk_widget_set_sensitive(app->manager_delete, !busy && !app->busy && !app->manager_building && !app->queue_marking);
    if (app->manager_clear) gtk_widget_set_sensitive(app->manager_clear, !app->busy && !app->manager_building && !app->queue_marking);
}
static void set_reading(App *app, gboolean reading) {
    app->reading = reading;
    gtk_widget_set_sensitive(app->read, !reading && !app->busy && !app->manager_build_tasks && !app->queue_marking);
}
/* View modes: 0 = yEnc files, 1 = all articles in RFC References trees, 2 = text articles only in those trees. */
static guint view_mode(App *app) { return gtk_drop_down_get_selected(GTK_DROP_DOWN(app->mode)); }
static const char *mode_noun(guint mode) { return mode == 0 ? "candidate yEnc files" : mode == 2 ? "text articles" : "articles"; }

/* A dropdown must never change because the wheel or trackpad scrolled over it: a stray scroll flipped the
 * Group filter to a single group and silently hid every other article. Swallow scroll events on them. */
static gboolean swallow_scroll(GtkEventControllerScroll *c, double dx, double dy, gpointer d) { (void)c; (void)dx; (void)dy; (void)d; return TRUE; }
static void block_scroll_changes(GtkWidget *dropdown) {
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(swallow_scroll), NULL);
    gtk_widget_add_controller(dropdown, scroll);
}

static void refresh_rows(App *app);
static GListModel *viewer_tree_children(gpointer item, gpointer data);
static void selection_changed(GtkSelectionModel *model, guint position, guint n_items, gpointer data);
static void start_transfer(App *app, const char *directory, gboolean queued_only, NewsFile *single_file);
static void start_read_window(App *app);
static void manager_refresh(App *app, const char *message, double fraction);
static void manager_rebuild(App *app);
static void manager_update_rows(App *app);
static void refresh_visible_rows(App *app);
static void queue_mark_start(App *app, GtkBitset *selection, gboolean all, gboolean queued);
static void clear_all_queued(App *app);
static ViewerManagerRow *manager_selected_row(App *app);
static void show_download_errors(App *app, DownloadRequest *request, const GError *error);
static void show_download_error_window(App *app, const char *title, const char *details);
static void cancel_clicked(GtkButton *button, gpointer data);
static void start_discover_dbs(App *app, gboolean auto_select);
static void start_load(GtkButton *button, gpointer data);
static void database_fields_from_connection(App *app);
static void database_connection_from_fields(App *app);
static void start_load_request(App *app, const char *group, gboolean groups_only);
static void stop_load_clicked(GtkButton *button, gpointer data);

static guint count_queued_files(App *app) {
    g_mutex_lock(&app->queue_mutex);
    guint count = app->queued_count;
    g_mutex_unlock(&app->queue_mutex);
    return count;
}
static void sync_queued_files(App *app) {
    g_mutex_lock(&app->queue_mutex);
    g_hash_table_remove_all(app->queue_count_files);
    app->queued_count = 0;
    if (app->catalog) {
        for (guint i = 0; i < app->catalog->files->len; ++i) {
            NewsFile *file = g_ptr_array_index(app->catalog->files, i);
            g_hash_table_add(app->queue_count_files, file);
            if (file->queued) app->queued_count++;
        }
    }
    g_mutex_unlock(&app->queue_mutex);
}
static NewsArticle *file_first_article(NewsFile *file) {
    if (!file || !file->parts) return NULL;
    NewsArticle *a = g_tree_lookup(file->parts, GUINT_TO_POINTER(1U));
    if (a) return a;
    GTreeNode *node = g_tree_node_first(file->parts);
    return node ? g_tree_node_value(node) : NULL;
}
static char *format_file_size(guint64 size) {
    if (!size) return g_strdup("—");
    if (size >= 1073741824ULL) return g_strdup_printf("%.2f GiB", (double)size / 1073741824.0);
    if (size >= 1048576ULL) return g_strdup_printf("%.2f MiB", (double)size / 1048576.0);
    if (size >= 1024ULL) return g_strdup_printf("%.1f KiB", (double)size / 1024.0);
    return g_strdup_printf("%" G_GUINT64_FORMAT " B", size);
}
static char *format_download_rate(double bytes_per_second) {
    if (bytes_per_second >= 1048576.0)
        return g_strdup_printf("%.2f MiB/s", bytes_per_second / 1048576.0);
    if (bytes_per_second >= 1024.0)
        return g_strdup_printf("%.1f KiB/s", bytes_per_second / 1024.0);
    return g_strdup_printf("%.1f B/s", MAX(bytes_per_second, 0.0));
}
static double update_queue_download_rate(DownloadRequest *request, guint64 bytes,
                                         gint64 first_byte_time, gint64 now) {
    if (!request->rate_samples)
        request->rate_samples = g_array_new(FALSE, FALSE, sizeof(DownloadRateSample));
    if (!bytes) {
        g_array_set_size(request->rate_samples, 0);
        return 0.0;
    }

    if (!request->rate_samples->len && first_byte_time > 0 && first_byte_time < now) {
        DownloadRateSample first_sample = {first_byte_time, 0};
        g_array_append_val(request->rate_samples, first_sample);
    }
    if (request->rate_samples->len) {
        DownloadRateSample last = g_array_index(request->rate_samples, DownloadRateSample,
                                                request->rate_samples->len - 1);
        if (bytes < last.bytes) g_array_set_size(request->rate_samples, 0);
    }
    if (!request->rate_samples->len || now - g_array_index(request->rate_samples, DownloadRateSample,
                                                           request->rate_samples->len - 1).time >= 200000) {
        DownloadRateSample sample = {now, bytes};
        g_array_append_val(request->rate_samples, sample);
    }

    gint64 cutoff = now - 2 * G_USEC_PER_SEC;
    while (request->rate_samples->len > 2 &&
           g_array_index(request->rate_samples, DownloadRateSample, 1).time < cutoff)
        g_array_remove_index(request->rate_samples, 0);
    DownloadRateSample oldest = g_array_index(request->rate_samples, DownloadRateSample, 0);
    gint64 elapsed = now - oldest.time;
    return elapsed > 0 && bytes >= oldest.bytes
        ? (double)(bytes - oldest.bytes) * 1000000.0 / (double)elapsed
        : 0.0;
}

static void save_preferences(App *app) {
    database_connection_from_fields(app);
    guint cur = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    if (cur <= 2 && *entry_text(app->connection)) {
        g_free(app->conn_by_type[cur]);
        app->conn_by_type[cur] = g_strdup(entry_text(app->connection));
    }
    GKeyFile *key = g_key_file_new();
    g_key_file_set_string(key, "viewer", "folder", entry_text(app->directory));
    g_key_file_set_string(key, "viewer", "host", entry_text(app->host));
    g_key_file_set_string(key, "viewer", "user", entry_text(app->user));
    g_key_file_set_integer(key, "viewer", "port", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->port)));
    g_key_file_set_integer(key, "viewer", "workers", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->workers)));
    g_key_file_set_integer(key, "viewer", "security", gtk_drop_down_get_selected(GTK_DROP_DOWN(app->security)));
    g_key_file_set_integer(key, "viewer", "dbtype", (gint)cur);
    g_key_file_set_boolean(key, "viewer", "auto_text", gtk_check_button_get_active(GTK_CHECK_BUTTON(app->auto_text)));
    g_key_file_set_boolean(key, "viewer", "save_images", gtk_check_button_get_active(GTK_CHECK_BUTTON(app->save_images)));
    if (app->post_from && *app->post_from) g_key_file_set_string(key, "viewer", "post_from", app->post_from);
    g_key_file_set_boolean(key, "viewer", "hide_text", gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_text)));
    g_key_file_set_boolean(key, "viewer", "hide_incomplete", gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_incomplete)));
    g_key_file_set_boolean(key, "viewer", "hide_spam", gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_spam)));
    const char *conn_keys[3] = {"conn_sqlite", "conn_mysql", "conn_postgres"};
    for (int i = 0; i < 3; ++i) {
        if (app->conn_by_type[i] && *app->conn_by_type[i])
            g_key_file_set_string(key, "viewer", conn_keys[i], app->conn_by_type[i]);
    }
    char *parent = g_path_get_dirname(app->preferences);
    GError *error = NULL;
    if (g_mkdir_with_parents(parent, 0700) < 0 || !g_key_file_save_to_file(key, app->preferences, &error)) {
        status(app, error ? error->message : "Unable to save preferences");
        g_clear_error(&error);
    }
    g_free(parent); g_key_file_unref(key);
}
static void load_preferences(App *app) {
    GKeyFile *key = g_key_file_new();
    if (g_key_file_load_from_file(key, app->preferences, G_KEY_FILE_NONE, NULL)) {
        GtkWidget *entries[] = {app->directory, app->host, app->user};
        const char *keys[] = {"folder", "host", "user"};
        for (int i = 0; i < 3; ++i) {
            char *value = g_key_file_get_string(key, "viewer", keys[i], NULL);
            if (value) gtk_editable_set_text(GTK_EDITABLE(entries[i]), value);
            g_free(value);
        }
        const char *conn_keys[3] = {"conn_sqlite", "conn_mysql", "conn_postgres"};
        for (int i = 0; i < 3; ++i) {
            char *cval = g_key_file_get_string(key, "viewer", conn_keys[i], NULL);
            if (cval && *cval) {
                g_free(app->conn_by_type[i]);
                app->conn_by_type[i] = cval;
            } else {
                g_free(cval);
            }
        }
        gint port = g_key_file_get_integer(key, "viewer", "port", NULL);
        gint workers = g_key_file_get_integer(key, "viewer", "workers", NULL);
        gint security = g_key_file_get_integer(key, "viewer", "security", NULL);
        gint dbtype = g_key_file_get_integer(key, "viewer", "dbtype", NULL);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->auto_text), g_key_file_get_boolean(key, "viewer", "auto_text", NULL));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->save_images), g_key_file_get_boolean(key, "viewer", "save_images", NULL));
        g_free(app->post_from); app->post_from = g_key_file_get_string(key, "viewer", "post_from", NULL);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->hide_text), g_key_file_get_boolean(key, "viewer", "hide_text", NULL));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->hide_incomplete),
                                    g_key_file_get_boolean(key, "viewer", "hide_incomplete", NULL));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->hide_spam),
                                    g_key_file_get_boolean(key, "viewer", "hide_spam", NULL));
        if (port > 0 && port <= 65535) gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->port), port);
        if (workers > 0 && workers <= 64) gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->workers), workers);
        if (security >= 0 && security <= 2) gtk_drop_down_set_selected(GTK_DROP_DOWN(app->security), (guint)security);
        if (dbtype >= 0 && dbtype <= 2) {
            app->current_dbtype = (guint)dbtype;
            gtk_drop_down_set_selected(GTK_DROP_DOWN(app->dbtype), (guint)dbtype);
        }
    }
    g_key_file_unref(key);
}
/* Defaults from the file `nntp2sql --save-config` writes ($XDG_CONFIG_HOME or ~/.config/nntp2sql/nntp2sql.conf).
 * When present it supplies the server, login, security, workers and database connection at launch,
 * taking precedence over the viewer's own remembered values. Returns TRUE if the file was applied. */
static gboolean apply_nntp2sql_config(App *app) {
    char *path = g_build_filename(g_get_user_config_dir(), "nntp2sql", "nntp2sql.conf", NULL);
    char *contents = NULL;
    gboolean found = g_file_get_contents(path, &contents, NULL, NULL);
    g_free(path);
    if (!found) return FALSE;
    GHashTable *kv = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char **lines = g_strsplit(contents, "\n", -1);
    for (char **l = lines; *l; ++l) {
        g_strstrip(*l);
        if (!**l || **l == '#') continue;
        char *eq = strchr(*l, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = g_ascii_strdown(g_strstrip(*l), -1);
        g_hash_table_replace(kv, key, g_strdup(g_strstrip(eq + 1))); /* values are kept verbatim; no key is mandatory */
    }
    g_strfreev(lines); g_free(contents);
#define CONF(k) ((const char *)g_hash_table_lookup(kv, k))
    const char *host = CONF("host"), *port = CONF("port"), *user = CONF("user"), *pass = CONF("pass");
    if (host && *host) gtk_editable_set_text(GTK_EDITABLE(app->host), host);
    if (user) gtk_editable_set_text(GTK_EDITABLE(app->user), user);
    if (pass) gtk_editable_set_text(GTK_EDITABLE(app->password), pass);
    if (port && atoi(port) > 0 && atoi(port) <= 65535) gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->port), atoi(port));
    if (CONF("ssl") || CONF("starttls")) {
        gboolean ssl = CONF("ssl") && atoi(CONF("ssl")), starttls = CONF("starttls") && atoi(CONF("starttls"));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(app->security), ssl ? 0 : starttls ? 1 : 2);
    }
    if (CONF("threads") && atoi(CONF("threads")) >= 1 && atoi(CONF("threads")) <= 64)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->workers), atoi(CONF("threads")));

    const char *dbtype = CONF("db_type"), *dbname = CONF("db_name");
    if (dbtype && *dbtype && dbname && *dbname) {
        guint type = !g_ascii_strcasecmp(dbtype, "sqlite") ? 0 :
                     (!g_ascii_strcasecmp(dbtype, "mysql") || !g_ascii_strcasecmp(dbtype, "mariadb")) ? 1 : 2;
        char *conn;
        if (type == 0) conn = g_strdup(dbname);
        else {
            const char *dh = CONF("db_host"), *dp = CONF("db_port"), *du = CONF("db_user"), *dw = CONF("db_pass");
            const char *def_user = type == 1 ? "root" : "postgres";
            if (dw && strchr(dw, ',')) /* a comma would break the comma-separated form */
                conn = g_strdup_printf("host=%s dbname=%s user=%s password=%s port=%s", dh && *dh ? dh : "127.0.0.1", dbname,
                                       du && *du ? du : def_user, dw, dp && *dp ? dp : (type == 1 ? "3306" : "5432"));
            else
                conn = g_strdup_printf("%s,%s,%s,%s,%s", dh && *dh ? dh : "127.0.0.1", dbname, du && *du ? du : def_user,
                                       dw ? dw : "", dp && *dp ? dp : (type == 1 ? "3306" : "5432"));
        }
        g_free(app->conn_by_type[type]); app->conn_by_type[type] = conn;
        app->current_dbtype = type;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(app->dbtype), type);
    }
#undef CONF
    g_hash_table_destroy(kv);
    return TRUE;
}
static void set_file_queued(App *app, NewsFile *file, gboolean queued) {
    if (!file) return;
    g_mutex_lock(&app->queue_mutex);
    if (file->queued != queued) {
        file->queued = queued;
        if (g_hash_table_contains(app->queue_count_files, file)) {
            if (queued) app->queued_count++;
            else if (app->queued_count) app->queued_count--;
        }
    }
    g_mutex_unlock(&app->queue_mutex);
}
static void set_row_queued(App *app, ViewerRow *row, gboolean queued) {
    if (!row) return;
    if (row->file) set_file_queued(app, row->file, queued);
    if (row->article) {
        row->article->queued = queued;
        if (row->article->file) set_file_queued(app, row->article->file, queued);
    }
}
static gboolean get_row_queued(ViewerRow *row) {
    if (!row) return FALSE;
    if (row->file) return row->file->queued;
    if (row->article) return row->article->file ? row->article->file->queued : row->article->queued;
    return FALSE;
}
static gboolean queue_mark_step(gpointer data) {
    App *app = data;
    const guint64 batch_size = 2048;
    guint64 end = MIN(app->queue_mark_index + batch_size, app->queue_mark_total);
    for (; app->queue_mark_index < end; ++app->queue_mark_index) {
        guint position = app->queue_mark_all
            ? (guint)app->queue_mark_index
            : (guint)gtk_bitset_get_nth(app->queue_mark_selection, app->queue_mark_index);
        ViewerRow *row = g_list_model_get_item(G_LIST_MODEL(app->store), position);
        if (row) {
            set_row_queued(app, row, app->queue_mark_queued);
            g_object_unref(row);
            app->queue_mark_affected++;
        }
    }
    if (app->queue_mark_index < app->queue_mark_total) {
        char *message = g_strdup_printf("Updating queue: %" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT,
                                        app->queue_mark_index, app->queue_mark_total);
        status(app, message);
        manager_refresh(app, message, (double)app->queue_mark_index / app->queue_mark_total);
        g_free(message);
        return G_SOURCE_CONTINUE;
    }

    app->queue_mark_source = 0;
    g_clear_pointer(&app->queue_mark_selection, gtk_bitset_unref);
    app->queue_marking = FALSE;
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
    refresh_visible_rows(app);
    manager_rebuild(app);
    char *message = g_strdup_printf("%s %" G_GUINT64_FORMAT " item(s) • %u yEnc file(s) in queue.",
                                    app->queue_mark_queued ? "Queued" : "Unchecked",
                                    app->queue_mark_affected, count_queued_files(app));
    status(app, message);
    manager_refresh(app, "Queue updated", 0.0);
    g_free(message);
    return G_SOURCE_REMOVE;
}
static void queue_mark_start(App *app, GtkBitset *selection, gboolean all, gboolean queued) {
    if (app->queue_mark_source) {
        g_clear_pointer(&selection, gtk_bitset_unref);
        return;
    }
    app->queue_mark_selection = selection;
    app->queue_mark_all = all;
    app->queue_mark_queued = queued;
    app->queue_mark_index = 0;
    app->queue_mark_total = all ? g_list_model_get_n_items(G_LIST_MODEL(app->store))
                                : selection ? gtk_bitset_get_size(selection) : 0;
    app->queue_mark_affected = 0;
    if (!app->queue_mark_total) {
        g_clear_pointer(&app->queue_mark_selection, gtk_bitset_unref);
        return;
    }
    app->queue_marking = TRUE;
    set_busy(app, app->busy);
    set_download_busy(app, app->download_busy);
    char *message = g_strdup_printf("Updating queue: 0/%" G_GUINT64_FORMAT, app->queue_mark_total);
    status(app, message);
    manager_refresh(app, message, 0.0);
    g_free(message);
    app->queue_mark_source = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, queue_mark_step, app, NULL);
}
static void row_check_toggled(GtkCheckButton *check, gpointer data) {
    App *app = data;
    if (app->binding_row) return;
    GtkListItem *item = g_object_get_data(G_OBJECT(check), "list-item");
    if (!item) return;
    GtkTreeListRow *tree_row = GTK_TREE_LIST_ROW(gtk_list_item_get_item(item));
    ViewerRow *row = tree_row ? VIEWER_ROW(gtk_tree_list_row_get_item(tree_row)) : NULL;
    if (!row) return;
    gboolean active = gtk_check_button_get_active(check);
    set_row_queued(app, row, active);
    guint pos = gtk_list_item_get_position(item);
    if (pos != GTK_INVALID_LIST_POSITION &&
        gtk_selection_model_is_selected(GTK_SELECTION_MODEL(app->selection), pos)) {
        GtkBitset *selected = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(app->selection));
        if (gtk_bitset_get_size(selected) > 1) {
            queue_mark_start(app, selected, FALSE, active);
            return;
        }
        gtk_bitset_unref(selected);
    }
    guint qcount = count_queued_files(app);
    char *msg = g_strdup_printf("%u yEnc file(s) queued for download.", qcount);
    status(app, msg);
    g_free(msg);
    selection_changed(GTK_SELECTION_MODEL(app->selection), 0, 0, app);
    manager_rebuild(app);
    manager_refresh(app, active ? "Queued" : "Removed from queue", 0.0);
}
static void row_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory;
    App *app = data;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *check = gtk_check_button_new();
    gtk_widget_set_valign(check, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(check, "Queue file for download");
    GtkWidget *icon = gtk_image_new();
    GtkWidget *labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *title = gtk_label_new(""), *subtitle = gtk_label_new("");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 24);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_xalign(GTK_LABEL(subtitle), 0);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_label_set_ellipsize(GTK_LABEL(subtitle), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(subtitle, "dim-label");
    gtk_widget_set_hexpand(labels, TRUE);
    gtk_widget_set_margin_top(box, 6); gtk_widget_set_margin_bottom(box, 6);
    gtk_box_append(GTK_BOX(labels), title); gtk_box_append(GTK_BOX(labels), subtitle);
    gtk_box_append(GTK_BOX(box), check); gtk_box_append(GTK_BOX(box), icon); gtk_box_append(GTK_BOX(box), labels);
    GtkWidget *expander = gtk_tree_expander_new();
    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), box);
    gtk_list_item_set_child(item, expander);
    g_object_set_data(G_OBJECT(check), "list-item", item);
    g_signal_connect(check, "toggled", G_CALLBACK(row_check_toggled), app);
    g_object_set_data(G_OBJECT(item), "check", check);
    g_object_set_data(G_OBJECT(item), "icon", icon);
    g_object_set_data(G_OBJECT(item), "title", title);
    g_object_set_data(G_OBJECT(item), "subtitle", subtitle);
}
static void row_update(App *app, GtkListItem *item) {
    GtkTreeListRow *tree_row = GTK_TREE_LIST_ROW(gtk_list_item_get_item(item));
    ViewerRow *row = tree_row ? VIEWER_ROW(gtk_tree_list_row_get_item(tree_row)) : NULL;
    if (!row) return;
    NewsFile *file = row->file;
    NewsArticle *article = row->article;
    GtkWidget *check = g_object_get_data(G_OBJECT(item), "check");
    app->binding_row = TRUE;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), get_row_queued(row));
    app->binding_row = FALSE;
    char *subtitle;
    if (file) {
        char *state = file_state(file);
        NewsArticle *first = file_first_article(file);
        char *size = format_file_size(file->size);
        const char *qtag = file->queued ? "  •  [Queued]" : "";
        if (file->elapsed > 0)
            subtitle = g_strdup_printf("#%" G_GINT64_FORMAT "  •  %s  •  %s  •  %s  •  %s  •  %u/%u parts  •  %.2f s%s",
                                       first ? first->number : 0, file->author, first && first->date ? first->date : "—", size,
                                       state, file->parts_count, file->total, file->elapsed, qtag);
        else
            subtitle = g_strdup_printf("#%" G_GINT64_FORMAT "  •  %s  •  %s  •  %s  •  %u/%u parts  •  %s%s",
                                       first ? first->number : 0, file->author, first && first->date ? first->date : "—", size,
                                       file->parts_count, file->total, state, qtag);
        g_free(size);
        g_free(state);
    } else if (article->file) {
        char *state = file_state(article->file);
        char *size = format_file_size(article->file->size);
        const char *qtag = article->file->queued ? "  •  [Queued]" : "";
        subtitle = g_strdup_printf("#%" G_GINT64_FORMAT " (%u/%u)  •  %s  •  %s  •  %s  •  %s%s",
                                   article->number, article->part, article->total, article->author, article->date, size, state, qtag);
        g_free(size);
        g_free(state);
    } else {
        const char *qtag = article->queued ? "  •  [Queued]" : "";
        subtitle = g_strdup_printf("#%" G_GINT64_FORMAT "  •  %s  •  %s  •  size —%s",
                                   article->number, article->author, article->date, qtag);
    }
    gtk_image_set_from_icon_name(GTK_IMAGE(g_object_get_data(G_OBJECT(item), "icon")),
                                file || article->yenc ? "package-x-generic-symbolic" : "text-x-generic-symbolic");
    GtkTreeExpander *expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(item));
    gtk_tree_expander_set_list_row(expander, tree_row);
    /* Leaf articles do not need a disclosure arrow, but retain tree indentation when nested. */
    gboolean has_replies = row->children && g_list_model_get_n_items(G_LIST_MODEL(row->children)) > 0;
    gtk_tree_expander_set_hide_expander(expander, !has_replies);
    gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(item), "title")), file ? file->title : article->subject);
    gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(item), "subtitle")), subtitle);
    g_free(subtitle);
}
static void row_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory;
    App *app = data;
    if (app->visible_rows) g_hash_table_add(app->visible_rows, item);
    row_update(app, item);
}
static void row_unbind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data) {
    (void)factory;
    App *app = data;
    if (app->visible_rows) g_hash_table_remove(app->visible_rows, item);
}
static void refresh_visible_rows(App *app) {
    if (!app->visible_rows) return;
    GHashTableIter iter;
    gpointer item;
    g_hash_table_iter_init(&iter, app->visible_rows);
    while (g_hash_table_iter_next(&iter, &item, NULL))
        row_update(app, GTK_LIST_ITEM(item));
}
static void row_activated(GtkListView *list, guint position, gpointer data) {
    (void)list;
    App *app = data;
    if (app->busy || app->reading) return;
    gtk_selection_model_select_item(GTK_SELECTION_MODEL(app->selection), position, TRUE);
    start_read_window(app);
}
static ViewerRow *first_selected_row(App *app, guint64 *out_count) {
    GtkBitset *selected = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(app->selection));
    guint64 count = gtk_bitset_get_size(selected);
    if (out_count) *out_count = count;
    ViewerRow *row = NULL;
    if (count > 0) {
        guint first_idx = gtk_bitset_get_minimum(selected);
        GtkTreeListRow *tree_row = g_list_model_get_item(G_LIST_MODEL(app->tree_model), first_idx);
        if (tree_row) {
            row = g_object_ref(gtk_tree_list_row_get_item(tree_row));
            g_object_unref(tree_row);
        }
    }
    gtk_bitset_unref(selected);
    return row;
}

static GListModel *viewer_tree_children(gpointer item, gpointer data) {
    (void)data;
    ViewerRow *row = VIEWER_ROW(item);
    return row->children ? G_LIST_MODEL(g_object_ref(row->children)) : NULL;
}
static void selection_changed(GtkSelectionModel *model, guint position, guint n_items, gpointer data) {
    (void)model; (void)position; (void)n_items;
    App *app = data;
    guint64 sel_count = 0;
    ViewerRow *row = first_selected_row(app, &sel_count);
    if (!row) {
        if (app->details) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->details)), "", -1);
        return;
    }
    NewsFile *file = row->file;
    NewsArticle *article = row->article;
    guint queued_total = count_queued_files(app);
    char *header_prefix = sel_count > 1 ?
        g_strdup_printf("[%" G_GUINT64_FORMAT " items selected • %u total files queued]\n\n", sel_count, queued_total) :
        g_strdup("");
    char *text;
    if (file) {
        char *state = file_state(file);
        text = g_strdup_printf("%s%s\nGroup: %s\nAuthor: %s\nQueued: %s\n%s\nDownload time: %.2f seconds\nSaved file: %s\n\nFile grouping is inferred from subjects. Each available part is verified. Missing ranges are zero-filled in a partial file for PAR2/PAR3 repair.",
            header_prefix, file->title, file->group, file->author, file->queued ? "Yes" : "No",
            state, file->elapsed, file->saved_path ? file->saved_path : "Not downloaded");
        g_free(state);
    } else if (article->file) {
        char *state = file_state(article->file);
        text = g_strdup_printf("%s%s\nFrom: %s\nDate: %s\nGroup: %s\nArticle: #%" G_GINT64_FORMAT "\nMessage-ID: %s\nQueued: %s\nFile status: %s\nDownload time: %.2f seconds\nSaved file: %s\n\nyEnc part (%u/%u) — check the box or choose Download file / queue to assemble available parts.",
            header_prefix, article->subject, article->author, article->date, article->group, article->number, article->message,
            article->file->queued ? "Yes" : "No", state, article->file->elapsed,
            article->file->saved_path ? article->file->saved_path : "Not downloaded",
            article->part, article->total);
        g_free(state);
    } else text = g_strdup_printf("%s%s\nFrom: %s\nDate: %s\nGroup: %s\nArticle: #%" G_GINT64_FORMAT
        "\nMessage-ID: %s\nReferences: %s\nThread level: %u\n\nChoose Read article to fetch its body.",
        header_prefix, article->subject, article->author, article->date, article->group, article->number,
        article->message, article->refs && *article->refs ? article->refs : "(none)", row->depth);
    if (app->details) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->details)), text, -1);
    g_free(header_prefix); g_free(text);
    /* Auto-load: a single selected text article fetches its body without pressing Read article. */
    gboolean text_mode = view_mode(app) == 2; /* Text articles mode always shows the body of the selected post */
    if (((app->auto_text && gtk_check_button_get_active(GTK_CHECK_BUTTON(app->auto_text))) || text_mode) && sel_count == 1 &&
        article && !article->yenc && !app->reading) {
        if (*entry_text(app->host)) start_read_window(app);
        else if (text_mode) status(app, "Enter the NNTP server (and login) above to read text articles.");
    }
    g_object_unref(row);
}
static const char *selected_group(App *app) {
    if (!app->group_dropdown || !app->group_list) return NULL;
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->group_dropdown));
    if (idx < 2 || idx == GTK_INVALID_LIST_POSITION) return NULL; /* 0: choose a group, 1: all groups */
    return gtk_string_list_get_string(app->group_list, idx);
}/* The dropdown lists "choose a group", "all groups", then every group in the database. Only the chosen
 * group's articles are held in memory. */
