/* A balanced binary range tree records batch outcomes. Its leaves also form a
 * linked FIFO, so workers can claim batches without allocating per article. */
typedef struct WorkNode {
    long long first, last;
    int failed;
    struct WorkNode *left, *right, *next;
} WorkNode;

typedef struct RootList {
    WorkNode *root;
    struct RootList *next;
} RootList;

typedef struct {
    WorkNode *root, *head, *tail;
    RootList *extra_roots;
    long long batch_size;
    long long group_first;
    long long next_backfill_last;
    /* Remaining forward range not yet expanded into nodes. Groups can span billions of
     * article numbers, so nodes are built one bounded window at a time, never up front. */
    long long fwd_next, fwd_last;
    pthread_mutex_t mutex;
} WorkQueue;

#define QUEUE_WINDOW_BATCHES 1024

/* Expands the next window of the forward range into work nodes. Caller holds q->mutex (or is
 * single-threaded). Returns 1 if a window was added. */
static int queue_expand_forward(WorkQueue *q);

static void tree_free(WorkNode *node) {
    if (!node) return;
    tree_free(node->left); tree_free(node->right); free(node);
}

static void queue_free_all(WorkQueue *q) {
    if (!q) return;
    tree_free(q->root);
    q->root = NULL;
    RootList *cur = q->extra_roots;
    while (cur) {
        RootList *next = cur->next;
        tree_free(cur->root);
        free(cur);
        cur = next;
    }
    q->extra_roots = NULL;
}

static WorkNode *tree_build(WorkQueue *q, long long first, long long last) {
    WorkNode *node = calloc(1, sizeof(*node));
    if (!node) fatal(ERR_RUNTIME, "Out of memory building work queue");
    node->first = first; node->last = last;
    if (last - first >= q->batch_size) {
        long long mid = first + (last - first) / 2;
        node->left = tree_build(q, first, mid);
        node->right = tree_build(q, mid + 1, last);
    } else {
        if (q->tail) q->tail->next = node; else q->head = node;
        q->tail = node;
    }
    return node;
}

static int queue_expand_forward(WorkQueue *q) {
    if (q->fwd_next > q->fwd_last) return 0;
    long long span = q->batch_size * QUEUE_WINDOW_BATCHES;
    if (span < q->batch_size) span = q->batch_size; /* overflow guard */
    long long win_last = (q->fwd_last - q->fwd_next + 1 > span) ? q->fwd_next + span - 1 : q->fwd_last;
    WorkNode *root = tree_build(q, q->fwd_next, win_last);
    q->fwd_next = win_last + 1;
    if (!q->root) { q->root = root; return 1; }
    RootList *rl = calloc(1, sizeof(*rl));
    if (!rl) fatal(ERR_RUNTIME, "Out of memory building work queue");
    rl->root = root; rl->next = q->extra_roots; q->extra_roots = rl;
    return 1;
}

static int tree_failed(const WorkNode *node) {
    if (!node) return 0;
    return node->failed || tree_failed(node->left) || tree_failed(node->right);
}

static int queue_any_tree_failed(const WorkQueue *q) {
    if (!q) return 0;
    if (tree_failed(q->root)) return 1;
    for (const RootList *r = q->extra_roots; r; r = r->next) {
        if (tree_failed(r->root)) return 1;
    }
    return 0;
}

typedef struct {
    DB *db;
    const char *group, *host, *port, *user, *pass;
    int retries, use_ssl, do_starttls, headers_only, progress_width;
    ProgressMode progress_mode;
    int total_threads, active_threads;
    int any_failed;
    ProgressDisplay progress_display;
    double start_time;
    double last_commit_time;
    long long target_articles;
    long long total, completed, stored, missing, bytes_downloaded;
    char last_item[160];
    pthread_mutex_t mutex;
    WorkQueue *queue;
} WorkerArgs;

static WorkNode *queue_pop(WorkerArgs *wa) {
    if (g_stop_requested) return NULL;
    WorkQueue *q = wa->queue;
    pthread_mutex_lock(&q->mutex);
    if (wa->target_articles > 0) {
        pthread_mutex_lock(&wa->mutex);
        long long stored_now = wa->stored;
        int failed_now = wa->any_failed;
        pthread_mutex_unlock(&wa->mutex);
        if (stored_now >= wa->target_articles) {
            q->head = q->tail = NULL;
            pthread_mutex_unlock(&q->mutex);
            return NULL;
        }
        if (!q->head) queue_expand_forward(q);
        if (!q->head && !failed_now && q->next_backfill_last >= q->group_first) {
            long long needed = wa->target_articles - stored_now;
            long long min_chunk = q->batch_size * (wa->total_threads > 0 ? wa->total_threads : 1);
            if (needed < min_chunk) needed = min_chunk;
            long long bf_last = q->next_backfill_last;
            long long avail = bf_last - q->group_first + 1;
            long long bf_first = (avail > needed) ? (bf_last - needed + 1) : q->group_first;
            q->next_backfill_last = bf_first - 1;
            /* Enqueue highest (newest) ranges first when backfilling downward */
            long long cur_last = bf_last;
            while (cur_last >= bf_first) {
                long long span = q->batch_size * 16;
                if (span < q->batch_size) span = q->batch_size;
                long long cur_first = (cur_last - bf_first + 1 > span) ? (cur_last - span + 1) : bf_first;
                WorkNode *extra = tree_build(q, cur_first, cur_last);
                RootList *rl = calloc(1, sizeof(*rl));
                if (rl) {
                    rl->root = extra;
                    rl->next = q->extra_roots;
                    q->extra_roots = rl;
                }
                cur_last = cur_first - 1;
            }
        }
    }
    if (!q->head && wa->target_articles == 0) queue_expand_forward(q);
    WorkNode *node = g_stop_requested ? NULL : q->head;
    if (node) q->head = node->next;
    if (!q->head) q->tail = NULL;
    pthread_mutex_unlock(&q->mutex);
    return node;
}

