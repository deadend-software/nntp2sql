static double now_sec(void) {
    return progress_now_seconds();
}

static int contains_nocase(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        if (strncasecmp(p, needle, nlen) == 0) return 1;
    }
    return 0;
}

/* Format current file or header/article label cleanly without newlines/tabs */
static void update_last_item(WorkerArgs *wa, long long number, const char *subject) {
    char clean[128];
    size_t j = 0;
    if (subject && *subject) {
        const char *q1 = strchr(subject, '"');
        const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
        int is_yenc = contains_nocase(subject, "yenc");
        if (is_yenc && q1 && q2 && q2 > q1 + 1) {
            size_t flen = (size_t)(q2 - q1 - 1);
            if (flen >= sizeof(clean)) flen = sizeof(clean) - 1;
            for (size_t i = 0; i < flen; ++i) {
                unsigned char ch = (unsigned char)q1[1 + i];
                clean[j++] = (ch < 32 || ch == 127) ? ' ' : (char)ch;
            }
            clean[j] = '\0';
            snprintf(wa->last_item, sizeof(wa->last_item), "File: \"%s\" (#%lld)", clean, number);
            return;
        }
        for (size_t i = 0; subject[i] && j + 1 < sizeof(clean); ++i) {
            unsigned char ch = (unsigned char)subject[i];
            clean[j++] = (ch < 32 || ch == 127) ? ' ' : (char)ch;
        }
        clean[j] = '\0';
        snprintf(wa->last_item, sizeof(wa->last_item), "%s #%lld: %s",
                 is_yenc ? "File" : (wa->headers_only ? "Hdr" : "Art"), number, clean);
    } else {
        snprintf(wa->last_item, sizeof(wa->last_item), "%s #%lld",
                 wa->headers_only ? "Hdr" : "Art", number);
    }
}

static void render_progress(WorkerArgs *wa, int final) {
    ProgressSnapshot snapshot = {
        .group = wa->group,
        .last_item = wa->last_item,
        .headers_only = wa->headers_only,
        .bar_width = wa->progress_width,
        .active_threads = wa->active_threads,
        .total_threads = wa->total_threads,
        .completed = wa->completed,
        .total = wa->total,
        .stored = wa->stored,
        .missing = wa->missing,
        .bytes_downloaded = wa->bytes_downloaded,
        .sql_records_updated = (long long)g_sql_records_updated,
        .start_time = wa->start_time
    };
    int resized = g_resize_requested;
    g_resize_requested = 0;
    progress_render(&wa->progress_display, &snapshot, wa->progress_mode, final, resized);
}

