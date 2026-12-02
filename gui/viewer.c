#include <gtk/gtk.h>
#include "transfer.h"
#include "article.h"
#include "icon.h"

#define ISOTOPE_VERSION "beta .3"

#define VIEWER_TYPE_ROW (viewer_row_get_type())
G_DECLARE_FINAL_TYPE(ViewerRow, viewer_row, VIEWER, ROW, GObject)
struct _ViewerRow {
    GObject parent_instance;
    NewsFile *file;
    NewsArticle *article;
    guint depth; /* reply depth when shown threaded */
};
G_DEFINE_TYPE(ViewerRow, viewer_row, G_TYPE_OBJECT)
static void viewer_row_init(ViewerRow *self) { (void)self; }
static void viewer_row_class_init(ViewerRowClass *klass) { (void)klass; }

#define VIEWER_TYPE_MANAGER_ROW (viewer_manager_row_get_type())
G_DECLARE_FINAL_TYPE(ViewerManagerRow, viewer_manager_row, VIEWER, MANAGER_ROW, GObject)
struct _ViewerManagerRow {
    GObject parent_instance;
    NewsFile *file; /* borrowed from App.catalog */
    GtkWidget *subject, *article, *poster, *date, *size, *state, *progress;
    guint64 rate_sample_bytes;
    gint64 rate_sample_time;
    double displayed_rate;
    gboolean rate_sampled;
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
    GtkWidget *connection, *dbtype, *db_dropdown, *detect_dbs, *load, *search, *mode, *hide_incomplete, *group_dropdown, *host, *port, *user, *password;
    GtkWidget *settings_button;
    GtkWidget *security, *workers, *directory, *browse, *download, *download_to, *read;
    GtkWidget *queue_selected, *check_all, *clear_queue, *view_image, *auto_text, *save_images;
    GtkWidget *summary, *progress_label, *progress_bar, *details, *read_status;
    GtkWidget *database_progress_label, *database_progress_bar, *stop_load;
    GtkWidget *manager_progress, *manager_list, *manager_download, *manager_download_one, *manager_cancel, *manager_remove, *manager_delete, *manager_clear, *manager_sort;
    GListStore *manager_store;
    GtkSingleSelection *manager_selection;
    guint manager_sort_mode;
    GtkStringList *db_list, *group_list;
    GListStore *store;
    GtkMultiSelection *selection;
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
/* View modes: 0 = yEnc files, 1 = all articles, 2 = text articles only (no yEnc marker in the subject). */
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
    ViewerRow *row = VIEWER_ROW(gtk_list_item_get_item(item));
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
    gtk_list_item_set_child(item, box);
    g_object_set_data(G_OBJECT(check), "list-item", item);
    g_signal_connect(check, "toggled", G_CALLBACK(row_check_toggled), app);
    g_object_set_data(G_OBJECT(item), "check", check);
    g_object_set_data(G_OBJECT(item), "icon", icon);
    g_object_set_data(G_OBJECT(item), "title", title);
    g_object_set_data(G_OBJECT(item), "subtitle", subtitle);
}
static void row_update(App *app, GtkListItem *item) {
    ViewerRow *row = VIEWER_ROW(gtk_list_item_get_item(item));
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
    gtk_widget_set_margin_start(gtk_list_item_get_child(item), (int)MIN(row->depth, 24U) * 20);
    if (!file && row->depth > 0) {
        char *indented = g_strconcat("\342\206\263 ", article->subject, NULL); /* "↳ " marks a reply */
        gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(item), "title")), indented);
        g_free(indented);
    } else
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
        row = g_list_model_get_item(G_LIST_MODEL(app->store), first_idx);
    }
    gtk_bitset_unref(selected);
    return row;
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
    } else text = g_strdup_printf("%s%s\nFrom: %s\nDate: %s\nGroup: %s\nArticle: #%" G_GINT64_FORMAT "\nMessage-ID: %s\n\nChoose Read article to fetch its body.",
        header_prefix, article->subject, article->author, article->date, article->group, article->number, article->message);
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
static void populate_groups(App *app) {
    app->updating_groups = TRUE;
    guint n = g_list_model_get_n_items(G_LIST_MODEL(app->group_list));
    guint count = app->all_groups ? app->all_groups->len : 0;
    const char **additions = g_new0(const char *, count + 1);
    guint target = 0;
    for (guint i = 0; i < count; ++i) {
        additions[i] = g_ptr_array_index(app->all_groups, i);
        if (app->loaded_group && !strcmp(app->loaded_group, additions[i])) target = i + 2;
    }
    if (app->loaded_group && !strcmp(app->loaded_group, "*")) target = 1;
    gtk_string_list_splice(app->group_list, 2, n > 2 ? n - 2 : 0, additions);
    g_free(additions);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(app->group_dropdown), target);
    app->updating_groups = FALSE;
}/* ---- threading ---- */
typedef struct { NewsArticle *article; guint depth; } ThreadItem;

/* The article this one replies to: the last Message-ID in References that is present in the set. */
static NewsArticle *thread_parent(const NewsArticle *a, GHashTable *by_id) {
    if (!a->refs || !*a->refs) return NULL;
    const char *end = a->refs + strlen(a->refs);
    while (end > a->refs) {
        const char *close = end;
        while (close > a->refs && close[-1] != '>') --close;
        if (close <= a->refs) break;
        const char *open = close - 1;
        while (open > a->refs && open[-1] != '<') --open;
        if (open <= a->refs) break;
        char *id = g_strndup(open - 1, (gsize)(close - open) + 1);
        NewsArticle *parent = g_hash_table_lookup(by_id, id);
        g_free(id);
        if (parent && parent != a) return parent;
        end = open - 1;
    }
    return NULL;
}

/* Orders 'articles' as discussion threads (each reply directly after its parent, with its depth). Replies whose
 * parent is not in the set start their own thread. Iterative, and safe against reference loops. */
static GArray *thread_order(GPtrArray *articles) {
    GHashTable *by_id = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        if (a->message && *a->message) g_hash_table_replace(by_id, a->message, a);
    }
    GHashTable *kids = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
    GPtrArray *roots = g_ptr_array_new();
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i), *parent = thread_parent(a, by_id);
        if (!parent) { g_ptr_array_add(roots, a); continue; }
        GPtrArray *list = g_hash_table_lookup(kids, parent);
        if (!list) { list = g_ptr_array_new(); g_hash_table_insert(kids, parent, list); }
        g_ptr_array_add(list, a);
    }
    GArray *out = g_array_sized_new(FALSE, FALSE, sizeof(ThreadItem), articles->len);
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    GArray *stack = g_array_new(FALSE, FALSE, sizeof(ThreadItem));
    for (guint pass = 0; pass < 2; ++pass) {
        /* Pass 1 covers articles left over by reference loops (A replies to B, B replies to A). */
        GPtrArray *starts = roots;
        GPtrArray *leftover = NULL;
        if (pass == 1) {
            leftover = g_ptr_array_new();
            for (guint i = 0; i < articles->len; ++i)
                if (!g_hash_table_contains(seen, g_ptr_array_index(articles, i))) g_ptr_array_add(leftover, g_ptr_array_index(articles, i));
            starts = leftover;
        }
        for (guint r = starts->len; r > 0; --r) { ThreadItem it = {g_ptr_array_index(starts, r - 1), 0}; g_array_append_val(stack, it); }
        while (stack->len) {
            ThreadItem it = g_array_index(stack, ThreadItem, stack->len - 1);
            g_array_set_size(stack, stack->len - 1);
            if (g_hash_table_contains(seen, it.article)) continue;
            g_hash_table_add(seen, it.article);
            g_array_append_val(out, it);
            GPtrArray *list = g_hash_table_lookup(kids, it.article);
            for (guint k = list ? list->len : 0; k > 0; --k) {
                ThreadItem child = {g_ptr_array_index(list, k - 1), it.depth + 1};
                g_array_append_val(stack, child);
            }
        }
        if (leftover) g_ptr_array_unref(leftover);
    }
    g_array_unref(stack); g_hash_table_destroy(seen); g_ptr_array_unref(roots);
    g_hash_table_destroy(kids); g_hash_table_destroy(by_id);
    return out;
}

static gint sort_text(const char *a, const char *b) {
    gint cmp = g_ascii_strcasecmp(a ? a : "", b ? b : "");
    return (cmp > 0) - (cmp < 0);
}
enum {
    SORT_DEFAULT,
    SORT_SUBJECT_ASC, SORT_SUBJECT_DESC,
    SORT_FROM_ASC, SORT_FROM_DESC,
    SORT_DATE_NEWEST, SORT_DATE_OLDEST,
    SORT_ARTICLE_NEWEST, SORT_ARTICLE_OLDEST,
    SORT_SIZE_LARGEST, SORT_SIZE_SMALLEST,
    SORT_GROUP_ASC, SORT_GROUP_DESC,
    SORT_MESSAGE_ID_ASC, SORT_MESSAGE_ID_DESC,
    SORT_REFERENCES_ASC, SORT_REFERENCES_DESC
};
static GDateTime *sort_parse_date(const char *text) {
    if (!text || !*text) return NULL;
    GDateTime *date = g_date_time_new_from_iso8601(text, NULL);
    if (date) return date;

    const char *start = strchr(text, ',');
    start = start ? start + 1 : text;
    while (g_ascii_isspace(*start)) ++start;
    int day, year, hour, minute, second;
    char month_name[4] = {0}, zone[16] = {0};
    if (sscanf(start, "%d %3s %d %d:%d:%d %15s",
               &day, month_name, &year, &hour, &minute, &second, zone) != 7) return NULL;
    static const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int month = 0;
    for (int i = 0; i < 12; ++i)
        if (g_ascii_strcasecmp(month_name, months[i]) == 0) { month = i + 1; break; }
    if (!month) return NULL;

    int offset = 0;
    if (strlen(zone) == 5 && (zone[0] == '+' || zone[0] == '-') &&
        g_ascii_isdigit(zone[1]) && g_ascii_isdigit(zone[2]) &&
        g_ascii_isdigit(zone[3]) && g_ascii_isdigit(zone[4])) {
        int hours = (zone[1] - '0') * 10 + zone[2] - '0';
        int minutes = (zone[3] - '0') * 10 + zone[4] - '0';
        if (hours > 23 || minutes > 59) return NULL;
        offset = (hours * 60 + minutes) * 60 * (zone[0] == '+' ? 1 : -1);
    } else {
        static const struct { const char *name; int offset; } zones[] = {
            {"UT", 0}, {"UTC", 0}, {"GMT", 0}, {"EST", -18000}, {"EDT", -14400},
            {"CST", -21600}, {"CDT", -18000}, {"MST", -25200}, {"MDT", -21600},
            {"PST", -28800}, {"PDT", -25200}, {NULL, 0}
        };
        gboolean found = FALSE;
        for (guint i = 0; zones[i].name; ++i) {
            if (g_ascii_strcasecmp(zone, zones[i].name) == 0) {
                offset = zones[i].offset;
                found = TRUE;
                break;
            }
        }
        if (!found) return NULL;
    }

    GDateTime *utc = g_date_time_new_utc(year, month, day, hour, minute, second);
    if (!utc) return NULL;
    date = g_date_time_add_seconds(utc, -(gdouble)offset);
    g_date_time_unref(utc);
    return date;
}
static gint row_compare(gconstpointer left, gconstpointer right, gpointer data) {
    const ViewerRow *a = *(ViewerRow * const *)left;
    const ViewerRow *b = *(ViewerRow * const *)right;
    guint mode = GPOINTER_TO_UINT(data);
    NewsArticle *aa = a->article ? a->article : file_first_article(a->file);
    NewsArticle *ba = b->article ? b->article : file_first_article(b->file);
    gint cmp = 0;
    switch (mode) {
    case SORT_SUBJECT_ASC: case SORT_SUBJECT_DESC:
        cmp = sort_text(a->file ? a->file->title : a->article->subject,
                        b->file ? b->file->title : b->article->subject);
        if (mode == SORT_SUBJECT_DESC) cmp = -cmp;
        break;
    case SORT_FROM_ASC: case SORT_FROM_DESC:
        cmp = sort_text(a->file ? a->file->author : a->article->author,
                        b->file ? b->file->author : b->article->author);
        if (mode == SORT_FROM_DESC) cmp = -cmp;
        break;
    case SORT_DATE_NEWEST: case SORT_DATE_OLDEST: {
        const char *ad = aa && aa->date ? aa->date : "";
        const char *bd = ba && ba->date ? ba->date : "";
        GDateTime *at = sort_parse_date(ad);
        GDateTime *bt = sort_parse_date(bd);
        if (at && bt) {
            gint date_cmp = g_date_time_compare(at, bt);
            cmp = (date_cmp > 0) - (date_cmp < 0);
        } else if (at || bt) {
            cmp = at ? -1 : 1;
        } else {
            cmp = sort_text(ad, bd);
        }
        if (at) g_date_time_unref(at);
        if (bt) g_date_time_unref(bt);
        if (mode == SORT_DATE_NEWEST) cmp = -cmp;
        break;
    }
    case SORT_ARTICLE_NEWEST: case SORT_ARTICLE_OLDEST: {
        gint64 an = aa ? aa->number : 0, bn = ba ? ba->number : 0;
        cmp = (an > bn) - (an < bn);
        if (mode == SORT_ARTICLE_NEWEST) cmp = -cmp;
        break;
    }
    case SORT_SIZE_LARGEST: case SORT_SIZE_SMALLEST: {
        guint64 as = a->file ? a->file->size : a->article && a->article->file ? a->article->file->size : 0;
        guint64 bs = b->file ? b->file->size : b->article && b->article->file ? b->article->file->size : 0;
        cmp = (as > bs) - (as < bs);
        if (mode == SORT_SIZE_LARGEST) cmp = -cmp;
        break;
    }
    case SORT_GROUP_ASC: case SORT_GROUP_DESC:
        cmp = sort_text(a->file ? a->file->group : a->article->group,
                        b->file ? b->file->group : b->article->group);
        if (mode == SORT_GROUP_DESC) cmp = -cmp;
        break;
    case SORT_MESSAGE_ID_ASC: case SORT_MESSAGE_ID_DESC:
        cmp = sort_text(aa ? aa->message : NULL, ba ? ba->message : NULL);
        if (mode == SORT_MESSAGE_ID_DESC) cmp = -cmp;
        break;
    case SORT_REFERENCES_ASC: case SORT_REFERENCES_DESC:
        cmp = sort_text(aa ? aa->refs : NULL, ba ? ba->refs : NULL);
        if (mode == SORT_REFERENCES_DESC) cmp = -cmp;
        break;
    default:
        break;
    }
    if (!cmp && mode != SORT_DEFAULT) {
        cmp = sort_text(a->file ? a->file->title : a->article->subject,
                        b->file ? b->file->title : b->article->subject);
        if (!cmp) {
            gint64 an = aa ? aa->number : 0, bn = ba ? ba->number : 0;
            cmp = (an > bn) - (an < bn);
        }
    }
    return cmp;
}

static void refresh_rows(App *app) {
    if (app->stream_file_positions) g_hash_table_remove_all(app->stream_file_positions);
    if (!app->catalog) {
        g_list_store_remove_all(app->store);
        return;
    }
    const char *query = entry_text(app->search);
    const char *group_filter = selected_group(app);
    gboolean files = view_mode(app) == 0, text_only = view_mode(app) == 2;
    gboolean hide_incomplete = gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_incomplete));
    gboolean hide_text = app->hide_text && gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_text));
    gboolean hide_spam = app->hide_spam && gtk_check_button_get_active(GTK_CHECK_BUTTON(app->hide_spam));
    GPtrArray *matched_text = text_only ? g_ptr_array_new() : NULL; /* text articles to be threaded below */
    GPtrArray *array = files ? app->catalog->files : app->catalog->articles;
    GPtrArray *rows = g_ptr_array_new_full(MIN(array->len, 65536U), g_object_unref);
    for (guint i = 0; i < array->len; ++i) {
        NewsFile *file = files ? g_ptr_array_index(array, i) : NULL;
        NewsArticle *article = files ? NULL : g_ptr_array_index(array, i);
        const char *item_group = files ? file->group : article->group;
        if (group_filter && g_strcmp0(item_group, group_filter) != 0) continue;
        if (text_only && article->yenc) continue;
        if (hide_text && !files && !text_only && !article->yenc) continue; /* Hide text articles */
        NewsFile *owner = files ? file : article->file;
        if (hide_incomplete && owner && !file_has_headers(owner)) continue;
        if (hide_spam && (files ?
            catalog_likely_spam(file->title, file->author) :
            catalog_likely_spam(article->subject, article->author))) continue;
        if (files ? !catalog_file_matches(file, query) : !catalog_article_matches(article, query)) continue;
        if (text_only) { g_ptr_array_add(matched_text, article); continue; }
        ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
        row->file = file;
        row->article = article;
        g_ptr_array_add(rows, row);
    }
    if (text_only) { /* threaded: each reply directly under the post it answers */
        GArray *ordered = thread_order(matched_text);
        for (guint i = 0; i < ordered->len; ++i) {
            ThreadItem *it = &g_array_index(ordered, ThreadItem, i);
            ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
            row->article = it->article; row->depth = it->depth;
            g_ptr_array_add(rows, row);
        }
        g_array_unref(ordered); g_ptr_array_unref(matched_text);
    }
    if (app->sort_mode != 0)
        g_ptr_array_sort_with_data(rows, row_compare, GUINT_TO_POINTER(app->sort_mode));
    if (files && app->stream_file_positions) {
        for (guint i = 0; i < rows->len; ++i) {
            ViewerRow *row = g_ptr_array_index(rows, i);
            g_hash_table_insert(app->stream_file_positions, row->file, GUINT_TO_POINTER(i + 1));
        }
    }
    /* Single bulk splice avoids O(N) per-item signals when displaying 2M+ records. */
    guint old_len = g_list_model_get_n_items(G_LIST_MODEL(app->store));
    g_list_store_splice(app->store, 0, old_len, rows->pdata, rows->len);
    g_ptr_array_unref(rows);
    selection_changed(GTK_SELECTION_MODEL(app->selection), 0, 0, app);
}
static void search_changed(GtkEditable *entry, gpointer data) {
    (void)entry;
    App *app = data;
    refresh_rows(app);
    if (app->catalog) {
        guint shown = g_list_model_get_n_items(G_LIST_MODEL(app->store));
        char *msg = g_strdup_printf("%u %s matched search (%u queued).",
                                    shown, mode_noun(view_mode(app)),
                                    count_queued_files(app));
        status(app, msg); g_free(msg);
    }
}
static void mode_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    (void)object; (void)parameter;
    App *app = data;
    gtk_widget_set_sensitive(app->hide_text, view_mode(app) != 2); /* meaningless in the text-only view */
    refresh_rows(app);
}
static void sort_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    (void)object; (void)parameter;
    App *app = data;
    app->sort_mode = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->sort));
    refresh_rows(app);
}
static void hide_incomplete_toggled(GtkCheckButton *button, gpointer data) {
    (void)button;
    App *app = data;
    search_changed(GTK_EDITABLE(app->search), app);
}
static void group_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    (void)object; (void)parameter;
    App *app = data;
    if (app->updating_groups) return;
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->group_dropdown));
    if (idx == 0 || idx == GTK_INVALID_LIST_POSITION) return;
    /* Choosing a group loads that group's articles from the database; "All groups" loads everything. */
    start_load_request(app, idx == 1 ? NULL : selected_group(app), FALSE);
}static void queue_selected_clicked(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    if (!app->catalog) return;
    GtkBitset *selected = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(app->selection));
    queue_mark_start(app, selected, FALSE, TRUE);
}
static void check_all_clicked(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    if (!app->catalog) return;
    queue_mark_start(app, NULL, TRUE, TRUE);
}
static void clear_queue_clicked(GtkButton *button, gpointer data) {
    (void)button;
    clear_all_queued(data);
}
static void select_db_in_dropdown(App *app, const char *db_name) {
    if (!app->db_dropdown || !app->db_list || !db_name || !*db_name) return;
    app->updating_dbs = TRUE;
    guint n = g_list_model_get_n_items(G_LIST_MODEL(app->db_list));
    guint found_idx = 0;
    for (guint i = 1; i < n; ++i) {
        const char *item = gtk_string_list_get_string(app->db_list, i);
        if (item && strcmp(item, db_name) == 0) {
            found_idx = i;
            break;
        }
    }
    if (found_idx == 0) {
        gtk_string_list_append(app->db_list, db_name);
        found_idx = n;
    }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(app->db_dropdown), found_idx);
    app->updating_dbs = FALSE;
}

typedef struct {
    char *type;
    char *connection;
    gboolean auto_select;
} DiscoverRequest;

static void discover_request_free(gpointer data) {
    DiscoverRequest *r = data;
    g_free(r->type);
    g_free(r->connection);
    g_free(r);
}
static void discover_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel) {
    (void)source; (void)cancel;
    DiscoverRequest *r = data;
    GError *error = NULL;
    GPtrArray *dbs = catalog_discover_databases(r->type, r->connection, &error);
    if (error && dbs->len == 0) {
        g_ptr_array_unref(dbs);
        g_task_return_error(task, error);
    } else {
        g_clear_error(&error);
        g_task_return_pointer(task, dbs, (GDestroyNotify)g_ptr_array_unref);
    }
}
static void discover_finished(GObject *source, GAsyncResult *result, gpointer data) {
    (void)source;
    App *app = data;
    DiscoverRequest *req = g_task_get_task_data(G_TASK(result));
    GError *error = NULL;
    GPtrArray *dbs = g_task_propagate_pointer(G_TASK(result), &error);
    app->updating_dbs = TRUE;
    guint old_n = g_list_model_get_n_items(G_LIST_MODEL(app->db_list));
    if (old_n > 1) gtk_string_list_splice(app->db_list, 1, old_n - 1, NULL);

    guint cur_type = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type_name = backend_type_name(cur_type);
    const char *cur_conn = entry_text(app->connection);

    if (dbs && dbs->len > 0) {
        const char **items = g_new0(const char *, dbs->len + 1);
        for (guint i = 0; i < dbs->len; ++i) items[i] = g_ptr_array_index(dbs, i);
        gtk_string_list_splice(app->db_list, 1, 0, (const char * const *)items);
        g_free(items);

        char *cur_db = NULL;
        if (!strcmp(type_name, "sqlite")) {
            cur_db = g_strdup(cur_conn);
        } else {
            CatalogConnParams p;
            catalog_parse_server_connection(type_name, cur_conn, &p);
            cur_db = g_strdup(p.database);
            catalog_conn_params_clear(&p);
        }
        guint match_idx = 0;
        for (guint i = 0; i < dbs->len; ++i) {
            const char *d = g_ptr_array_index(dbs, i);
            if (cur_db && strcmp(cur_db, d) == 0) {
                match_idx = i + 1;
                break;
            }
        }
        if (match_idx == 0 && req && req->auto_select) {
            match_idx = 1;
            const char *first_db = g_ptr_array_index(dbs, 0);
            char *updated_conn = catalog_format_connection_for_db(type_name, cur_conn, first_db);
            gtk_editable_set_text(GTK_EDITABLE(app->connection), updated_conn);
            g_free(app->conn_by_type[cur_type]);
            app->conn_by_type[cur_type] = updated_conn;
        }
        gtk_drop_down_set_selected(GTK_DROP_DOWN(app->db_dropdown), match_idx);
        g_free(cur_db);

        if (!app->catalog && !app->all_groups) {
            GString *names = g_string_new(NULL);
            for (guint i = 0; i < MIN(dbs->len, 6U); ++i) {
                if (i > 0) g_string_append(names, ", ");
                g_string_append(names, (const char *)g_ptr_array_index(dbs, i));
            }
            if (dbs->len > 6) g_string_append_printf(names, " (+%u more)", dbs->len - 6);
            char *msg = g_strdup_printf("Detected %u nntp2sql database(s) [%s] \u2014 click Open / Reload database or choose from the Database dropdown.",
                                        dbs->len, names->str);
            status(app, msg);
            g_free(msg);
            g_string_free(names, TRUE);
        }
    } else {
        gtk_drop_down_set_selected(GTK_DROP_DOWN(app->db_dropdown), 0);
        if (error && !req->auto_select) status(app, error->message);
        else if (!req->auto_select) status(app, "No nntp2sql-schema databases detected yet on this connection.");
    }
    app->updating_dbs = FALSE;
    if (dbs) g_ptr_array_unref(dbs);
    g_clear_error(&error);
}
static void start_discover_dbs(App *app, gboolean auto_select) {
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(idx);
    const char *conn = entry_text(app->connection);
    if (!conn || !*conn) {
        conn = catalog_default_connection(type);
        gtk_editable_set_text(GTK_EDITABLE(app->connection), conn);
    }
    DiscoverRequest *r = g_new0(DiscoverRequest, 1);
    r->type = g_strdup(type);
    r->connection = g_strdup(conn);
    r->auto_select = auto_select;
    GTask *task = g_task_new(NULL, NULL, discover_finished, app);
    g_task_set_task_data(task, r, discover_request_free);
    g_task_run_in_thread(task, discover_worker);
    g_object_unref(task);
}
static void detect_dbs_clicked(GtkButton *button, gpointer data) {
    (void)button;
    App *app = data;
    start_discover_dbs(app, TRUE);
}
static void dbtype_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    (void)object; (void)parameter;
    App *app = data;
    guint new_idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    if (new_idx > 2) return;
    if (app->current_dbtype <= 2 && app->current_dbtype != new_idx) {
        const char *old_text = entry_text(app->connection);
        if (old_text && *old_text) {
            g_free(app->conn_by_type[app->current_dbtype]);
            app->conn_by_type[app->current_dbtype] = g_strdup(old_text);
        }
    }
    app->current_dbtype = new_idx;
    const char *type = backend_type_name(new_idx);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->connection), catalog_default_placeholder(type));
    const char *target_conn = (app->conn_by_type[new_idx] && *app->conn_by_type[new_idx]) ?
        app->conn_by_type[new_idx] : catalog_default_connection(type);
    gtk_editable_set_text(GTK_EDITABLE(app->connection), target_conn);
    start_discover_dbs(app, TRUE);
}
static void db_dropdown_changed(GObject *object, GParamSpec *parameter, gpointer data) {
    (void)object; (void)parameter;
    App *app = data;
    if (app->updating_dbs) return;
    guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->db_dropdown));
    if (sel == 0 || sel == GTK_INVALID_LIST_POSITION) return;
    const char *db_name = gtk_string_list_get_string(app->db_list, sel);
    if (!db_name || !*db_name) return;
    guint type_idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(type_idx);
    char *updated = catalog_format_connection_for_db(type, entry_text(app->connection), db_name);
    gtk_editable_set_text(GTK_EDITABLE(app->connection), updated);
    g_free(app->conn_by_type[type_idx]);
    app->conn_by_type[type_idx] = updated;
    if (!app->busy) start_load(NULL, app);
}

typedef struct {
    char *number, *subject, *author, *date, *group, *message, *refs;
} LoadRow;
typedef struct {
    LoadRequest *request;
    GPtrArray *rows;
} LoadBatch;
struct LoadRequest {
    App *app;
    char *type, *connection, *group;
    gboolean groups_only, batch_pending;
    GMutex stream_mutex;
    GCond stream_cond;
    guint64 total_rows, loaded_rows;
    gboolean total_estimated;
    gint64 started;
    GPtrArray *batch_rows;
};
/* group NULL + !groups_only = everything */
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
    guint type_idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(type_idx);
    if (!*entry_text(app->connection)) {
        gtk_editable_set_text(GTK_EDITABLE(app->connection), catalog_default_connection(type));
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
    for (guint i = 0; i < app->catalog->files->len; ++i) {
        NewsFile *f = g_ptr_array_index(app->catalog->files, i);
        if (f->queued) {
            if (file_has_parts(f)) {
                g_hash_table_add(seen, f);
                g_ptr_array_add(files, f);
            } else *had_incomplete = TRUE;
        }
    }
    if (queued_only) {
        g_hash_table_destroy(seen);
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
    return files;
}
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
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(app->progress_bar), CLAMP(fraction, 0.0, 1.0));
        manager_refresh(app, text, fraction);
        manager_update_rows(app);
        g_free(text); g_free(rate_text); g_free(received_text);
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
    guint64 downloaded_bytes = f->downloaded_bytes;
    gint64 now = g_get_monotonic_time();
    if (downloading) {
        if (!row->rate_sampled || downloaded_bytes < row->rate_sample_bytes) {
            row->rate_sampled = TRUE;
            row->rate_sample_bytes = downloaded_bytes;
            row->rate_sample_time = now;
            row->displayed_rate = 0.0;
        } else {
            gint64 sample_elapsed = now - row->rate_sample_time;
            if (sample_elapsed >= 200000) {
                double sample_rate = (double)(downloaded_bytes - row->rate_sample_bytes) *
                                     1000000.0 / (double)sample_elapsed;
                double smoothing = MIN((double)sample_elapsed / 1500000.0, 1.0);
                row->displayed_rate += smoothing * (sample_rate - row->displayed_rate);
                row->rate_sample_bytes = downloaded_bytes;
                row->rate_sample_time = now;
            }
        }
    } else {
        row->rate_sampled = FALSE;
        row->displayed_rate = 0.0;
    }
    double rate = row->displayed_rate;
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
        char *rate_text = format_download_rate(rate);
        progress_text = g_strdup_printf("Downloading %.0f%% • %s", fraction * 100.0, rate_text);
        g_free(rate_text);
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
static void clear_all_queued(App *app) {
    if (!app->catalog) return;
    app->clear_queue_on_finish = app->download_busy;
    if (app->download_busy && app->download_cancel) g_cancellable_cancel(app->download_cancel);
    if (app->active) g_mutex_lock(&app->active->progress.mutex);
    for (guint i = 0; i < app->catalog->files->len; ++i) {
        NewsFile *file = g_ptr_array_index(app->catalog->files, i);
        set_file_queued(app, file, FALSE);
        if (!file->saved_path) {
            g_clear_pointer(&file->status, g_free);
            file->progress = 0.0;
            file->downloaded_bytes = 0;
            file->bytes_per_second = 0.0;
        }
    }
    for (guint i = 0; i < app->catalog->articles->len; ++i) {
        NewsArticle *article = g_ptr_array_index(app->catalog->articles, i);
        article->queued = FALSE;
    }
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
    gtk_window_set_title(app.window, "Isotope beta .3 \u2014 Articles & Files");
    gtk_window_set_default_size(app.window, 1180, 850);
    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), gtk_label_new("Isotope beta .3"));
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
    gtk_widget_set_hexpand(app.connection, TRUE);
    app.load = icon_action_button("document-open-symbolic", "Open / reload database");
    app.settings_button = icon_action_button("preferences-system-symbolic", "Settings");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app.detect_dbs);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app.load);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app.settings_button);
    gtk_box_append(GTK_BOX(dbrow), app.dbtype);
    gtk_box_append(GTK_BOX(dbrow), gtk_label_new("Database"));
    gtk_box_append(GTK_BOX(dbrow), app.db_dropdown);
    gtk_box_append(GTK_BOX(dbrow), app.connection);
    gtk_box_append(GTK_BOX(settings_box), gtk_label_new("Database connection"));
    gtk_box_append(GTK_BOX(settings_box), dbrow);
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
    gtk_window_set_title(app.settings_window, "Isotope beta .3 Settings");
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
    gtk_widget_set_tooltip_text(app.mode, "Files: yEnc files assembled from parts\nArticles: every article\nText articles: only text posts (no yEnc in the subject); selecting one shows its body");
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
    app.selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(app.store)));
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
    const char *init_type = backend_type_name(app.current_dbtype);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.connection), catalog_default_placeholder(init_type));
    gtk_editable_set_text(GTK_EDITABLE(app.connection),
        (app.conn_by_type[app.current_dbtype] && *app.conn_by_type[app.current_dbtype]) ?
        app.conn_by_type[app.current_dbtype] : catalog_default_connection(init_type));
    g_signal_connect(app.dbtype, "notify::selected", G_CALLBACK(dbtype_changed), &app);
    g_signal_connect(app.db_dropdown, "notify::selected", G_CALLBACK(db_dropdown_changed), &app);
    g_signal_connect(app.detect_dbs, "clicked", G_CALLBACK(detect_dbs_clicked), &app);
    g_signal_connect(app.load, "clicked", G_CALLBACK(start_load), &app);
    g_signal_connect(app.stop_load, "clicked", G_CALLBACK(stop_load_clicked), &app);
    g_signal_connect(app.settings_button, "clicked", G_CALLBACK(show_settings), &app);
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
    g_object_unref(app.db_list); g_object_unref(app.group_list); g_object_unref(app.selection); g_object_unref(app.store);
    catalog_free(app.catalog); catalog_free(app.pending_download_catalog);
    if (app.all_groups) g_ptr_array_unref(app.all_groups);
    g_hash_table_unref(app.stream_file_positions); g_free(app.loaded_group); g_free(app.post_from);
    g_mutex_clear(&app.queue_mutex);
    g_clear_object(&app.cancel); g_clear_object(&app.download_cancel); g_clear_object(&app.read_cancel);
    g_free(app.preferences); g_free(app.config_db); g_main_loop_unref(app.loop);
    mysql_library_end();
    return 0;
}
