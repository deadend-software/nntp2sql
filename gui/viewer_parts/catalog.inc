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

/* RFC 5536/5322 threading uses References as the reliable relationship.  The subject key is
 * only a fallback for legacy posts which omit References, and is never allowed to override a
 * valid Message-ID relationship. */
static char *thread_subject_key(const char *subject, gboolean *is_reply) {
    gboolean reply = FALSE;
    char *copy = g_strdup(subject ? subject : "");
    char *p = copy;
    for (;;) {
        while (g_ascii_isspace(*p)) ++p;
        if (g_ascii_strncasecmp(p, "re:", 3) == 0) {
            reply = TRUE; p += 3; continue;
        }
        if (g_ascii_strncasecmp(p, "re[", 3) == 0) {
            char *q = p + 3;
            while (g_ascii_isdigit(*q)) ++q;
            if (*q == ']' && q[1] == ':') { reply = TRUE; p = q + 2; continue; }
        }
        break;
    }
    g_strstrip(p);
    char *folded = g_utf8_casefold(p, -1);
    char *normalized = g_utf8_normalize(folded, -1, G_NORMALIZE_NFKC);
    g_free(folded);
    if (is_reply) *is_reply = reply;
    if (normalized) return normalized;
    return g_strdup(p);
}

static gint thread_article_compare(gconstpointer left, gconstpointer right) {
    const NewsArticle *a = *(NewsArticle * const *)left;
    const NewsArticle *b = *(NewsArticle * const *)right;
    gint64 an = a ? a->number : 0, bn = b ? b->number : 0;
    if (an != bn) return an < bn ? -1 : 1;
    return g_ascii_strcasecmp(a && a->date ? a->date : "", b && b->date ? b->date : "");
}

/* The article this one replies to: the last Message-ID in References that is present in the set. */
static NewsArticle *thread_parent(const NewsArticle *a, GHashTable *by_id) {
    if (!a->refs || !*a->refs) return NULL;
    const char *end = a->refs + strlen(a->refs);
    while (end > a->refs) {
        const char *close = end;
        while (close > a->refs && close[-1] != '>') --close;
        if (close <= a->refs) break;
        close--; /* point at the closing angle bracket */
        const char *open = close;
        while (open > a->refs && open[-1] != '<') --open;
        if (open <= a->refs) break;
        open--; /* include the opening angle bracket */
        char *id = g_strndup(open, (gsize)(close - open) + 1);
        NewsArticle *parent = g_hash_table_lookup(by_id, id);
        g_free(id);
        if (parent && parent != a) return parent;
        end = open;
    }
    return NULL;
}

static ViewerRow *thread_row_new(NewsArticle *article) {
    ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
    row->article = article;
    row->children = g_list_store_new(VIEWER_TYPE_ROW);
    return row;
}

static void thread_append_children(ViewerRow *parent, GPtrArray *children,
                                   GHashTable *kids, GHashTable *seen, guint depth) {
    for (guint i = 0; i < children->len; ++i) {
        NewsArticle *article = g_ptr_array_index(children, i);
        if (g_hash_table_contains(seen, article)) continue;
        g_hash_table_add(seen, article);
        ViewerRow *row = thread_row_new(article);
        row->depth = depth;
        g_list_store_append(parent->children, row);
        GPtrArray *grandchildren = g_hash_table_lookup(kids, article);
        if (grandchildren) thread_append_children(row, grandchildren, kids, seen, depth + 1);
        g_object_unref(row);
    }
}

/* Builds actual GtkTreeListModel rows. Every article is retained, including replies whose
 * parent was filtered out; those replies simply become roots of their own visible tree. */
static GPtrArray *thread_tree_rows(GPtrArray *articles) {
    GHashTable *by_id = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTable *kids = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
    GHashTable *subject_roots = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
    GPtrArray *roots = g_ptr_array_new();
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        if (a->message && *a->message) g_hash_table_replace(by_id, a->message, a);
    }
    /* First attach every post whose RFC References chain identifies an available parent. */
    GHashTable *parents = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        NewsArticle *parent = thread_parent(a, by_id);
        if (parent) g_hash_table_insert(parents, a, parent);
    }
    /* Index likely root posts by normalized subject for old servers/imports that omitted References. */
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        if (g_hash_table_contains(parents, a)) continue;
        gboolean is_reply = FALSE;
        char *key = thread_subject_key(a->subject, &is_reply);
        if (!is_reply) {
            GPtrArray *list = g_hash_table_lookup(subject_roots, key);
            if (!list) { list = g_ptr_array_new(); g_hash_table_insert(subject_roots, g_strdup(key), list); }
            g_ptr_array_add(list, a);
        }
        g_free(key);
    }
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        if (!g_hash_table_contains(parents, a)) {
            gboolean is_reply = FALSE;
            char *key = thread_subject_key(a->subject, &is_reply);
            if (is_reply) {
                GPtrArray *list = g_hash_table_lookup(subject_roots, key);
                /* A subject-only reply joins the latest matching original, but remains a sibling
                 * below that root; later replies with References can form deeper subthreads. */
                if (list && list->len) {
                    NewsArticle *parent = g_ptr_array_index(list, list->len - 1);
                    g_hash_table_insert(parents, a, parent);
                }
            }
            g_free(key);
        }
    }
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *a = g_ptr_array_index(articles, i);
        NewsArticle *parent = g_hash_table_lookup(parents, a);
        if (!parent) g_ptr_array_add(roots, a);
        else {
            GPtrArray *list = g_hash_table_lookup(kids, parent);
            if (!list) { list = g_ptr_array_new(); g_hash_table_insert(kids, parent, list); }
            g_ptr_array_add(list, a);
        }
    }
    g_ptr_array_sort(roots, thread_article_compare);
    GHashTableIter kid_iter; gpointer kid_key, kid_value;
    g_hash_table_iter_init(&kid_iter, kids);
    while (g_hash_table_iter_next(&kid_iter, &kid_key, &kid_value))
        g_ptr_array_sort((GPtrArray *)kid_value, thread_article_compare);
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    GPtrArray *rows = g_ptr_array_new_full(roots->len, g_object_unref);
    for (guint i = 0; i < roots->len; ++i) {
        NewsArticle *article = g_ptr_array_index(roots, i);
        if (g_hash_table_contains(seen, article)) continue;
        g_hash_table_add(seen, article);
        ViewerRow *row = thread_row_new(article);
        GPtrArray *children = g_hash_table_lookup(kids, article);
        if (children) thread_append_children(row, children, kids, seen, 1);
        g_ptr_array_add(rows, row);
    }
    /* Reference loops have no root; expose each remaining post rather than dropping it. */
    for (guint i = 0; i < articles->len; ++i) {
        NewsArticle *article = g_ptr_array_index(articles, i);
        if (g_hash_table_contains(seen, article)) continue;
        g_hash_table_add(seen, article);
        ViewerRow *row = thread_row_new(article);
        GPtrArray *children = g_hash_table_lookup(kids, article);
        if (children) thread_append_children(row, children, kids, seen, 1);
        g_ptr_array_add(rows, row);
    }
    g_hash_table_destroy(seen); g_ptr_array_unref(roots); g_hash_table_destroy(parents);
    g_hash_table_destroy(subject_roots); g_hash_table_destroy(kids); g_hash_table_destroy(by_id);
    return rows;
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
    GPtrArray *matched_articles = !files ? g_ptr_array_new() : NULL; /* all article rows are threaded below */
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
        if (!files) { g_ptr_array_add(matched_articles, article); continue; }
        ViewerRow *row = g_object_new(VIEWER_TYPE_ROW, NULL);
        row->file = file;
        row->article = article;
        g_ptr_array_add(rows, row);
    }
    if (!files) {
        g_ptr_array_unref(rows);
        rows = thread_tree_rows(matched_articles);
        g_ptr_array_unref(matched_articles);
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
            database_fields_from_connection(app);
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
static void database_fields_from_connection(App *app) {
    if (!app->db_fields || !app->connection) return;
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(idx);
    const char *connection = entry_text(app->connection);
    if (!strcmp(type, "sqlite")) {
        if (app->db_path) gtk_editable_set_text(GTK_EDITABLE(app->db_path), connection ? connection : "");
        gtk_stack_set_visible_child_name(GTK_STACK(app->db_fields), "sqlite");
        return;
    }
    CatalogConnParams p;
    catalog_parse_server_connection(type, connection, &p);
    if (app->db_host) gtk_editable_set_text(GTK_EDITABLE(app->db_host), p.host ? p.host : "");
    if (app->db_port) gtk_spin_button_set_value(GTK_SPIN_BUTTON(app->db_port), p.port ? p.port : (idx == 2 ? 5432 : 3306));
    if (app->db_name) gtk_editable_set_text(GTK_EDITABLE(app->db_name), p.database ? p.database : "");
    if (app->db_user) gtk_editable_set_text(GTK_EDITABLE(app->db_user), p.user ? p.user : "");
    if (app->db_password) gtk_editable_set_text(GTK_EDITABLE(app->db_password), p.password ? p.password : "");
    gtk_stack_set_visible_child_name(GTK_STACK(app->db_fields), "server");
    catalog_conn_params_clear(&p);
}

static void database_connection_from_fields(App *app) {
    if (!app->db_fields || !app->connection) return;
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(idx);
    char *connection = NULL;
    if (!strcmp(type, "sqlite")) {
        connection = g_strdup(app->db_path ? entry_text(app->db_path) : "");
    } else {
        guint port = app->db_port ? (guint)gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app->db_port)) : 0;
        connection = g_strdup_printf("host=%s dbname=%s user=%s password=%s port=%u",
                                     app->db_host ? entry_text(app->db_host) : "",
                                     app->db_name ? entry_text(app->db_name) : "",
                                     app->db_user ? entry_text(app->db_user) : "",
                                     app->db_password ? entry_text(app->db_password) : "", port);
    }
    gtk_editable_set_text(GTK_EDITABLE(app->connection), connection);
    if (idx <= 2) {
        g_free(app->conn_by_type[idx]);
        app->conn_by_type[idx] = g_strdup(connection);
    }
    g_free(connection);
}

static void start_discover_dbs(App *app, gboolean auto_select) {
    database_connection_from_fields(app);
    guint idx = gtk_drop_down_get_selected(GTK_DROP_DOWN(app->dbtype));
    const char *type = backend_type_name(idx);
    const char *conn = entry_text(app->connection);
    if (!conn || !*conn) {
        conn = catalog_default_connection(type);
        gtk_editable_set_text(GTK_EDITABLE(app->connection), conn);
        database_fields_from_connection(app);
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
    database_fields_from_connection(app);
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
    database_fields_from_connection(app);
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
