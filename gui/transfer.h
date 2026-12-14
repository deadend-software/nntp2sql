/* Worker pool + linked FIFO; binary trees index part numbers and byte ranges.
 * All worker-owned files are private staging files until validation succeeds. */
#ifndef VIEWER_TRANSFER_H
#define VIEWER_TRANSFER_H
#include "catalog.h"
#include "yenc.h"
#include <glib/gstdio.h>
#include <unistd.h>
#include <fcntl.h>

typedef struct {
    char *host, *user, *password, *directory;
    guint port, workers, retries, timeout;
    guint security; /* 0: TLS, 1: STARTTLS, 2: explicit plaintext */
} TransferSettings;
typedef struct {
    GMutex mutex;
    guint done, total;
    guint files_done, files_total;
    guint64 bytes;
    gint64 first_byte_time;
    guint active_workers, worker_limit, worker_peak;
    const char *current_title;
} TransferProgress;
typedef struct {
    GIOStream *stream;
    GBufferedInputStream *input;
    GCancellable *cancel;
    char *last_response;
} NewsConnection;
typedef struct {
    NewsArticle *article;
    YencDecoder decoder;
    guint64 reported_bytes;
    gboolean output_positioned;
    GError *error;
} PartJob;
typedef struct {
    GQueue jobs; /* doubly linked list, protected by mutex */
    GMutex mutex;
    const TransferSettings *settings;
    TransferProgress *progress;
    NewsFile *file;
    guint file_done;
    GCancellable *cancel;
    NewsConnection *reuse_connection;
    const char *output_path;
} TransferPool;

static void settings_clear(TransferSettings *s) {
    g_free(s->host); g_free(s->user); g_free(s->password); g_free(s->directory);
}
static void news_close(NewsConnection *n) {
    g_clear_object(&n->input);
    if (n->stream) { g_io_stream_close(n->stream, NULL, NULL); g_clear_object(&n->stream); }
    g_clear_pointer(&n->last_response, g_free);
}
/* Bounded, binary-safe line reader; yEnc data must never pass through strlen. */
static GByteArray *news_line(NewsConnection *n, GError **error) {
    GByteArray *line = g_byte_array_new();
    for (;;) {
        int ch = g_buffered_input_stream_read_byte(n->input, n->cancel, error);
        if (ch < 0) {
            if (!error || !*error) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED, "NNTP connection ended before response completed");
            g_byte_array_unref(line); return NULL;
        }
        if (ch == '\n') {
            if (!line->len || line->data[line->len-1] != '\r') {
                yenc_error(error, "NNTP line lacks CRLF"); g_byte_array_unref(line); return NULL;
            }
            g_byte_array_set_size(line, line->len-1); return line;
        }
        guint8 byte = (guint8)ch; g_byte_array_append(line, &byte, 1);
        if (line->len > 65536) { yenc_error(error, "NNTP line exceeds 64 KiB"); g_byte_array_unref(line); return NULL; }
    }
}
static int news_response(NewsConnection *n, GError **error) {
    GByteArray *line = news_line(n, error);
    if (!line) return -1;
    int code = -1;
    if (line->len >= 3 && g_ascii_isdigit(line->data[0]) && g_ascii_isdigit(line->data[1]) && g_ascii_isdigit(line->data[2]))
        code = (line->data[0]-'0')*100 + (line->data[1]-'0')*10 + line->data[2]-'0';
    else yenc_error(error, "Invalid NNTP status");
    g_free(n->last_response);
    n->last_response = g_utf8_make_valid((const char *)line->data, (gssize)line->len);
    g_byte_array_unref(line); return code;
}
static int news_command(NewsConnection *n, const char *command, GError **error) {
    char *wire = g_strconcat(command, "\r\n", NULL);
    gboolean ok = g_output_stream_write_all(g_io_stream_get_output_stream(n->stream), wire, strlen(wire), NULL, n->cancel, error);
    g_free(wire);
    return ok ? news_response(n, error) : -1;
}
static gboolean no_newline(const char *s) {
    return s && !strchr(s, '\r') && !strchr(s, '\n');
}
static gboolean news_connect(NewsConnection *n, const TransferSettings *s, GCancellable *cancel, GError **error) {
    n->cancel = cancel;
    const char *stage = "server greeting";
    gboolean authentication_stage = FALSE;
    if (!s->host || !*s->host || !no_newline(s->user) || !no_newline(s->password))
        return yenc_error(error, "Invalid NNTP host or credentials");
    GSocketClient *client = g_socket_client_new();
    g_socket_client_set_timeout(client, s->timeout ? s->timeout : 20);
    g_socket_client_set_tls(client, s->security == 0);
    GSocketConnection *socket = g_socket_client_connect_to_host(client, s->host, (guint16)s->port, cancel, error);
    g_object_unref(client);
    if (!socket) return FALSE;
    g_socket_set_timeout(g_socket_connection_get_socket(socket), s->timeout ? s->timeout : 20);
    n->stream = G_IO_STREAM(socket);
    n->input = G_BUFFERED_INPUT_STREAM(g_buffered_input_stream_new(g_io_stream_get_input_stream(n->stream)));
    int code = news_response(n, error);
    if (code != 200 && code != 201) goto rejected;
    if (s->security == 1) {
        stage = "STARTTLS negotiation";
        code = news_command(n, "STARTTLS", error);
        if (code != 382) goto rejected;
        GSocketConnectable *identity = g_network_address_new(s->host, (guint16)s->port);
        GIOStream *tls = g_tls_client_connection_new(n->stream, identity, error);
        g_object_unref(identity);
        if (!tls) goto rejected;
        g_clear_object(&n->input); g_object_unref(n->stream); n->stream = tls;
        if (!g_tls_connection_handshake(G_TLS_CONNECTION(tls), cancel, error)) goto rejected;
        n->input = G_BUFFERED_INPUT_STREAM(g_buffered_input_stream_new(g_io_stream_get_input_stream(n->stream)));
    }
    if (*s->user) {
        stage = "AUTHINFO USER";
        authentication_stage = TRUE;
        char *command = g_strconcat("AUTHINFO USER ", s->user, NULL);
        code = news_command(n, command, error); g_free(command);
        if (code == 381) {
            stage = "AUTHINFO PASS";
            command = g_strconcat("AUTHINFO PASS ", s->password, NULL);
            code = news_command(n, command, error); g_free(command);
        }
        if (code != 281) goto rejected;
    }
    return TRUE;
rejected:
    if (!error || !*error) {
        GIOErrorEnum error_code = code == 502 || (authentication_stage &&
            (code == 480 || code == 481 || code == 482)) ?
            G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_FAILED;
        if (n->last_response)
            g_set_error(error, G_IO_ERROR, error_code, "NNTP %s rejected: %s", stage, n->last_response);
        else
            g_set_error(error, G_IO_ERROR, error_code, "NNTP %s rejected (response %d)", stage, code);
    }
    news_close(n); return FALSE;
}
static gboolean news_body(NewsConnection *n, NewsArticle *a, GError **error) {
    char *command = NULL;
    if (*a->message) {
        gsize length = strlen(a->message);
        if (length < 3 || length > 998 || a->message[0] != '<' || a->message[length-1] != '>' ||
            strpbrk(a->message, "\r\n \t")) return yenc_error(error, "Invalid Message-ID in database");
        command = g_strconcat("BODY ", a->message, NULL);
    } else {
        if (!*a->group || a->number < 1 || strspn(a->group, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-") != strlen(a->group))
            return yenc_error(error, "No valid Message-ID or group/article number");
        command = g_strconcat("GROUP ", a->group, NULL);
        int code = news_command(n, command, error); g_free(command);
        if (code != 211) {
            if (!error || !*error) g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                                               "NNTP GROUP rejected: %s",
                                               n->last_response ? n->last_response : "no response");
            return FALSE;
        }
        command = g_strdup_printf("BODY %" G_GINT64_FORMAT, a->number);
    }
    int code = news_command(n, command, error); g_free(command);
    if (code == 222) return TRUE;
    if (!error || !*error) {
        GIOErrorEnum error_code = code == 430 || code == 423 ? G_IO_ERROR_NOT_FOUND :
                                  code == 480 || code == 502 ? G_IO_ERROR_PERMISSION_DENIED :
                                  G_IO_ERROR_FAILED;
        g_set_error(error, G_IO_ERROR, error_code, "NNTP BODY rejected: %s",
                    n->last_response ? n->last_response : "no response");
    }
    return FALSE;
}
static gboolean fetch_part(NewsConnection *n, PartJob *job, TransferPool *pool, GError **error) {
    if (!news_body(n, job->article, error)) return FALSE;
    for (;;) {
        GByteArray *line = news_line(n, error);
        if (!line) return FALSE;
        if (line->len == 1 && line->data[0] == '.') {
            g_byte_array_unref(line);
            return job->decoder.ended ? TRUE : yenc_error(error, "Incomplete or non-yEnc article body");
        }
        const guint8 *bytes = line->data; gsize length = line->len;
        if (length && bytes[0] == '.') { bytes++; length--; }
        gboolean ok = yenc_line(&job->decoder, bytes, length, job->article->part, job->article->total, error);
        g_byte_array_unref(line);
        if (!ok) return FALSE;
        if (job->decoder.ranged && !job->output_positioned) {
            if (fseeko(job->decoder.output, (off_t)(job->decoder.begin - 1), SEEK_SET) != 0) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Seeking output file: %s", g_strerror(errno));
                return FALSE;
            }
            job->output_positioned = TRUE;
        }
        if (job->decoder.written > job->reported_bytes) {
            guint64 delta = job->decoder.written - job->reported_bytes;
            job->reported_bytes = job->decoder.written;
            g_mutex_lock(&pool->progress->mutex);
            gint64 now = g_get_monotonic_time();
            if (!pool->progress->first_byte_time) pool->progress->first_byte_time = now;
            if (!pool->file->downloaded_bytes) pool->file->transfer_started = now;
            pool->progress->bytes += delta;
            pool->file->downloaded_bytes += delta;
            if (job->decoder.size) pool->file->size = job->decoder.size;
            gint64 elapsed = now - pool->file->transfer_started;
            if (elapsed > 0) pool->file->bytes_per_second =
                (double)pool->file->downloaded_bytes * 1000000.0 / (double)elapsed;
            if (pool->file->size) {
                pool->file->progress = MIN((double)pool->file->downloaded_bytes /
                                           (double)pool->file->size, 0.99);
            }
            g_mutex_unlock(&pool->progress->mutex);
        }
    }
}
static gpointer part_worker(gpointer data) {
    TransferPool *pool = data;
    g_mutex_lock(&pool->progress->mutex);
    pool->progress->active_workers++;
    pool->progress->worker_peak = MAX(pool->progress->worker_peak,
                                      pool->progress->active_workers);
    g_mutex_unlock(&pool->progress->mutex);
    NewsConnection local_connection = {0};
    NewsConnection *connection = pool->reuse_connection ? pool->reuse_connection : &local_connection;
    for (;;) {
        g_mutex_lock(&pool->mutex);
        PartJob *job = g_queue_pop_head(&pool->jobs);
        g_mutex_unlock(&pool->mutex);
        if (!job) break;
        for (guint attempt = 0; attempt <= pool->settings->retries; ++attempt) {
            g_clear_error(&job->error);
            if (g_cancellable_set_error_if_cancelled(pool->cancel, &job->error)) break;
            g_free(job->decoder.name); memset(&job->decoder, 0, sizeof(job->decoder));
            job->reported_bytes = 0;
            job->output_positioned = FALSE;
            if (!connection->stream && !news_connect(connection, pool->settings, pool->cancel, &job->error)) {
                if (g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ||
                    g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) break;
                continue;
            }
            job->decoder.output = g_fopen(pool->output_path, "r+b");
            if (!job->decoder.output) {
                g_set_error(&job->error, G_IO_ERROR, G_IO_ERROR_FAILED, "Opening part file: %s", g_strerror(errno)); break;
            }
            gboolean ok = fetch_part(connection, job, pool, &job->error);
            if (fclose(job->decoder.output) && ok) {
                g_set_error(&job->error, G_IO_ERROR, G_IO_ERROR_FAILED, "Flushing part file: %s", g_strerror(errno)); ok = FALSE;
            }
            job->decoder.output = NULL;
            if (ok) break;
            news_close(connection);
            if (g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ||
                g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ||
                g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) break;
        }
        g_mutex_lock(&pool->progress->mutex);
        pool->progress->done++;
        pool->file_done++;
        if (pool->file->size)
            pool->file->progress = MIN((double)pool->file->downloaded_bytes /
                                       (double)pool->file->size, 0.99);
        else
            pool->file->progress = pool->file->parts_count ? (double)pool->file_done /
                                       pool->file->parts_count : 0.0;
        g_mutex_unlock(&pool->progress->mutex);
    }
    if (!pool->reuse_connection) news_close(connection);
    g_mutex_lock(&pool->progress->mutex);
    pool->progress->active_workers--;
    g_mutex_unlock(&pool->progress->mutex);
    return NULL;
}
static gint offset_compare(gconstpointer a, gconstpointer b, gpointer unused) {
    (void)unused; guint64 x = *(const guint64 *)a, y = *(const guint64 *)b;
    return (x > y) - (x < y);
}
static void part_job_free(gpointer value) {
    PartJob *job = value;
    g_free(job->decoder.name); g_clear_error(&job->error); g_free(job);
}
static gboolean verify_assembled_file(const char *path, GTree *ranges, guint64 size,
                                      gboolean has_full_crc, guint32 full_crc,
                                      GCancellable *cancel, gboolean *complete, GError **error) {
    guint64 next = 1;
    *complete = TRUE;
    for (GTreeNode *node = g_tree_node_first(ranges); node; node = g_tree_node_next(node)) {
        PartJob *job = g_tree_node_value(node);
        if (job->decoder.begin < next)
            return yenc_error(error, "Overlapping yEnc byte ranges");
        if (job->decoder.begin != next) *complete = FALSE;
        next = job->decoder.end + 1;
    }
    if (next != size + 1) *complete = FALSE;
    FILE *input = g_fopen(path, "rb");
    if (!input) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Opening assembled file: %s", g_strerror(errno));
        return FALSE;
    }
    guint8 buffer[65536];
    guint64 read_bytes = 0;
    guint32 crc = (guint32)crc32(0, NULL, 0);
    size_t count;
    gboolean ok = TRUE;
    while ((count = fread(buffer, 1, sizeof(buffer), input))) {
        if (g_cancellable_set_error_if_cancelled(cancel, error)) { ok = FALSE; break; }
        read_bytes += count;
        crc = (guint32)crc32(crc, buffer, (uInt)count);
    }
    if (ferror(input) && ok) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Reading assembled file failed");
        ok = FALSE;
    }
    if (fclose(input) && ok) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Closing assembled file failed");
        ok = FALSE;
    }
    if (ok && (read_bytes != size || (*complete && has_full_crc && crc != full_crc)))
        return yenc_error(error, "Final size or full-file CRC32 verification failed");
    return ok;
}
/* Synchronous coordinator, called from a GTask, never the GTK thread. */
static char *download_file(NewsFile *file, const TransferSettings *settings,
                           TransferProgress *progress, GCancellable *cancel, GError **error,
                           gboolean aggregate_progress, NewsConnection *reuse_connection,
                           gboolean *partial) {
    *partial = FALSE;
    if (!file_has_parts(file)) { yenc_error(error, "Cannot download: no usable part headers"); return NULL; }
    if (!settings->workers || settings->workers > 64 || !settings->port || settings->port > 65535 ||
        settings->retries > 10 || settings->security > 2) { yenc_error(error, "Invalid download settings"); return NULL; }
    if (g_mkdir_with_parents(settings->directory, 0700) < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Download folder: %s", g_strerror(errno)); return NULL;
    }
    char *temporary = g_build_filename(settings->directory, ".nntp2sql-XXXXXX", NULL);
    if (!g_mkdtemp(temporary)) { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Staging folder: %s", g_strerror(errno)); g_free(temporary); return NULL; }
    char *assembled = g_build_filename(temporary, "assembled", NULL);
    FILE *initial = g_fopen(assembled, "wb");
    if (!initial) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Creating output: %s", g_strerror(errno));
        g_free(assembled); g_rmdir(temporary); g_free(temporary);
        return NULL;
    }
    if (fclose(initial)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Closing output: %s", g_strerror(errno));
        g_unlink(assembled); g_free(assembled); g_rmdir(temporary); g_free(temporary);
        return NULL;
    }
    TransferPool pool = {0};
    g_mutex_init(&pool.mutex); g_queue_init(&pool.jobs);
    pool.settings = settings; pool.progress = progress; pool.file = file;
    pool.cancel = cancel; pool.reuse_connection = reuse_connection; pool.output_path = assembled;
    GPtrArray *jobs = g_ptr_array_new_with_free_func(part_job_free);
    for (guint i = 1; i <= file->total; ++i) {
        NewsArticle *article = g_tree_lookup(file->parts, GUINT_TO_POINTER(i));
        if (article) {
            PartJob *job = g_new0(PartJob, 1);
            job->article = article;
            g_ptr_array_add(jobs, job); g_queue_push_tail(&pool.jobs, job);
        }
    }
    g_mutex_lock(&progress->mutex);
    file->downloaded_bytes = 0;
    file->bytes_per_second = 0.0;
    file->transfer_started = g_get_monotonic_time();
    file->progress = 0.0;
    file->size = 0;
    if (!aggregate_progress) {
        progress->done = 0;
        progress->total = jobs->len;
        progress->current_title = file->title;
    }
    g_mutex_unlock(&progress->mutex);
    GThread *threads[64]; guint started = 0;
    if (settings->workers == 1) {
        part_worker(&pool);
    } else {
        for (guint i = 0; i < MIN(settings->workers, jobs->len); ++i) {
            GError *thread_error = NULL;
            GThread *thread = g_thread_try_new("yenc-part", part_worker, &pool, &thread_error);
            if (thread) threads[started++] = thread;
            else if (thread_error) g_warning("Could not start a yEnc part worker: %s", thread_error->message);
            g_clear_error(&thread_error);
        }
        if (!started) part_worker(&pool);
        for (guint i = 0; i < started; ++i) g_thread_join(threads[i]);
    }
    GTree *ranges = g_tree_new_full(offset_compare, NULL, NULL, NULL);
    gboolean ok = !g_cancellable_set_error_if_cancelled(cancel, error);
    PartJob *first = NULL;
    gboolean missing_part = file->parts_count < file->total;
    gboolean has_full_crc = FALSE; guint32 full_crc = 0;
    for (guint i = 0; ok && i < jobs->len; ++i) {
        PartJob *job = g_ptr_array_index(jobs, i);
        if (job->error) {
            if (g_error_matches(job->error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
                missing_part = TRUE;
                continue;
            }
            g_propagate_error(error, g_error_copy(job->error)); ok = FALSE; break;
        }
        if (!first) first = job;
        if (!job->decoder.ended || job->decoder.size != first->decoder.size || g_strcmp0(job->decoder.name, first->decoder.name) ||
            g_tree_lookup(ranges, &job->decoder.begin)) { ok = yenc_error(error, "Conflicting yEnc filenames, sizes, or ranges"); break; }
        if (job->decoder.has_full_crc) {
            if (has_full_crc && full_crc != job->decoder.full_crc) { ok = yenc_error(error, "Conflicting full-file checksums"); break; }
            has_full_crc = TRUE; full_crc = job->decoder.full_crc;
        }
        g_tree_insert(ranges, &job->decoder.begin, job);
    }
    if (ok && !first) {
        ok = yenc_error(error, "No yEnc parts could be downloaded");
    }
    char *result = NULL;
    gboolean complete = FALSE;
    if (ok) {
        FILE *output = g_fopen(assembled, "r+b");
        if (!output) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Opening output to size file: %s", g_strerror(errno));
            ok = FALSE;
        } else {
            if (first->decoder.size > G_MAXINT64) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                    "Output file exceeds the platform file size limit");
                ok = FALSE;
            } else if (ftruncate(fileno(output), (off_t)first->decoder.size) != 0) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Sizing output file: %s", g_strerror(errno));
                ok = FALSE;
            }
            if (fclose(output) && ok) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Closing sized output failed");
                ok = FALSE;
            }
        }
    }
    if (ok) ok = verify_assembled_file(assembled, ranges, first->decoder.size,
                                       has_full_crc, full_crc, cancel, &complete, error);
    *partial = ok && (missing_part || !complete);
    if (ok) {
        FILE *output = g_fopen(assembled, "r+b");
        if (!output) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Opening output for flush: %s", g_strerror(errno));
            ok = FALSE;
        } else {
            if (fflush(output) || fsync(fileno(output))) {
                g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Flushing output: %s", g_strerror(errno));
                ok = FALSE;
            }
            if (fclose(output) && ok) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Closing output failed");
                ok = FALSE;
            }
        }
    }
    if (ok && !g_cancellable_set_error_if_cancelled(cancel, error)) {
        char *destination = g_build_filename(settings->directory, first->decoder.name, NULL);
        /* Hard-link publication is atomic and refuses to replace an existing file.
         * Staging is on the same filesystem as the selected destination. */
        if (link(assembled, destination) == 0) {
            result = destination;
            g_mutex_lock(&progress->mutex);
            file->size = first->decoder.size;
            if (*partial)
                file->progress = MIN((double)file->downloaded_bytes /
                                     (double)first->decoder.size, 0.99);
            g_mutex_unlock(&progress->mutex);
        }
        else { g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Saving file (existing files are not overwritten): %s", g_strerror(errno)); g_free(destination); }
    }
    g_unlink(assembled); g_free(assembled); g_tree_destroy(ranges);
    g_ptr_array_unref(jobs); g_queue_clear(&pool.jobs); g_mutex_clear(&pool.mutex);
    g_rmdir(temporary); g_free(temporary);
    return result;
}

typedef struct {
    GPtrArray *files;
    const TransferSettings *settings;
    TransferProgress *progress;
    GCancellable *cancel;
    GMutex mutex;
    guint next_file;
    guint succeeded, partial;
    GError *first_error;
} QueueDownload;

typedef struct {
    QueueDownload *queue;
    guint file_index;
    guint workers;
} QueueFileWorker;

static void queue_download_file(QueueDownload *queue, guint file_index, guint workers,
                                NewsConnection *reuse_connection) {
    if (g_cancellable_is_cancelled(queue->cancel)) return;
    NewsFile *file = g_ptr_array_index(queue->files, file_index);
    gint64 started = g_get_monotonic_time();
    g_mutex_lock(&queue->progress->mutex);
    file->downloading = TRUE;
    file->progress = 0.0;
    g_mutex_unlock(&queue->progress->mutex);

    TransferSettings file_settings = *queue->settings;
    file_settings.workers = workers;
    GError *file_error = NULL;
    gboolean partial = FALSE;
    char *saved = download_file(file, &file_settings, queue->progress, queue->cancel,
                                &file_error, TRUE, reuse_connection, &partial);
    g_mutex_lock(&queue->progress->mutex);
    file->elapsed = (g_get_monotonic_time() - started) / 1000000.0;
    file->downloading = FALSE;
    g_free(file->status);
    if (saved) {
        if (partial) {
            file->status = g_strdup("Saved partial — missing parts or ranges; use PAR2/PAR3 to repair");
        } else {
            file->progress = 1.0;
            file->status = g_strdup("Downloaded — complete; size and CRC32 verified");
        }
        g_free(file->saved_path);
        file->saved_path = g_strdup(saved);
    } else {
        file->status = g_strdup_printf("Incomplete — %s",
                                       file_error ? file_error->message : "Download failed");
    }
    queue->progress->files_done++;
    g_mutex_unlock(&queue->progress->mutex);

    g_mutex_lock(&queue->mutex);
    if (saved) {
        queue->succeeded++;
        if (partial) queue->partial++;
    }
    else if (!queue->first_error && file_error) {
        queue->first_error = file_error;
        file_error = NULL;
    }
    g_mutex_unlock(&queue->mutex);
    g_clear_error(&file_error);
    g_free(saved);
}

static gpointer queue_file_worker(gpointer data) {
    QueueFileWorker *worker = data;
    queue_download_file(worker->queue, worker->file_index, worker->workers, NULL);
    return NULL;
}

static gpointer queue_single_part_worker(gpointer data) {
    QueueFileWorker *worker = data;
    QueueDownload *queue = worker->queue;
    NewsConnection connection = {0};
    for (;;) {
        g_mutex_lock(&queue->mutex);
        guint index = queue->next_file++;
        g_mutex_unlock(&queue->mutex);
        if (index >= queue->files->len || g_cancellable_is_cancelled(queue->cancel)) break;
        queue_download_file(queue, index, 1, &connection);
    }
    news_close(&connection);
    return NULL;
}

/* Batch/queue coordinator capable of processing upwards of 2,000,000 queued files. */
static char *download_queued_files(GPtrArray *files, const TransferSettings *settings,
                                   TransferProgress *progress, GCancellable *cancel, GError **error) {
    if (!files || !files->len) {
        yenc_error(error, "No files in download queue");
        return NULL;
    }
    if (!settings->workers || settings->workers > 64) {
        yenc_error(error, "Invalid download worker count");
        return NULL;
    }
    g_mutex_lock(&progress->mutex);
    progress->files_done = 0;
    progress->files_total = files->len;
    progress->done = 0;
    progress->total = 0;
    progress->bytes = 0;
    progress->first_byte_time = 0;
    progress->active_workers = 0;
    progress->worker_limit = settings->workers;
    progress->worker_peak = 0;
    progress->current_title = NULL;
    for (guint i = 0; i < files->len; ++i) {
        NewsFile *file = g_ptr_array_index(files, i);
        progress->total = (guint)MIN((guint64)G_MAXUINT, (guint64)progress->total + file->parts_count);
    }
    g_mutex_unlock(&progress->mutex);
    if (files->len > 1) {
        QueueDownload queue = {0};
        queue.files = files;
        queue.settings = settings;
        queue.progress = progress;
        queue.cancel = cancel;
        g_mutex_init(&queue.mutex);
        GThread *threads[64];
        QueueFileWorker worker_data[64];
        gboolean all_single_part = TRUE;
        for (guint i = 0; i < files->len; ++i) {
            NewsFile *file = g_ptr_array_index(files, i);
            if (file->parts_count > 1) {
                all_single_part = FALSE;
                break;
            }
        }
        if (all_single_part) {
            guint workers = MIN(settings->workers, files->len), started = 0;
            for (guint i = 0; i < workers; ++i) {
                worker_data[i] = (QueueFileWorker){&queue, 0, 1};
                GError *thread_error = NULL;
                GThread *thread = g_thread_try_new("yenc-file", queue_single_part_worker,
                                                   &worker_data[i], &thread_error);
                if (thread) {
                    threads[started++] = thread;
                } else {
                    if (thread_error)
                        g_warning("Could not start a queued file worker; downloading it synchronously: %s",
                                  thread_error->message);
                    g_clear_error(&thread_error);
                    queue_single_part_worker(&worker_data[i]);
                }
            }
            for (guint i = 0; i < started; ++i) g_thread_join(threads[i]);
        } else {
            guint next_file = 0;
            while (next_file < files->len && !g_cancellable_is_cancelled(cancel)) {
                guint batch_size = 0, available_workers = settings->workers, started = 0;
                while (next_file < files->len && available_workers > 0) {
                    NewsFile *file = g_ptr_array_index(files, next_file);
                    guint capacity = MAX(file->parts_count, 1U);
                    guint file_workers = MIN(capacity, available_workers);
                    worker_data[batch_size++] = (QueueFileWorker){&queue, next_file, file_workers};
                    available_workers -= file_workers;
                    next_file++;
                }
                for (guint i = 0; i < batch_size; ++i) {
                    if (g_cancellable_is_cancelled(cancel)) break;
                    GError *thread_error = NULL;
                    GThread *thread = g_thread_try_new("yenc-file", queue_file_worker,
                                                       &worker_data[i], &thread_error);
                    if (thread) {
                        threads[started++] = thread;
                    } else {
                        if (thread_error)
                            g_warning("Could not start a queued file worker; downloading it synchronously: %s",
                                      thread_error->message);
                        g_clear_error(&thread_error);
                        queue_file_worker(&worker_data[i]);
                    }
                }
                for (guint i = 0; i < started; ++i) g_thread_join(threads[i]);
            }
        }

        guint succeeded = queue.succeeded;
        guint partial = queue.partial;
        GError *first_error = queue.first_error;
        g_mutex_clear(&queue.mutex);
        if (succeeded == 0) {
            if (!first_error) g_cancellable_set_error_if_cancelled(cancel, &first_error);
            if (first_error) g_propagate_error(error, first_error);
            else yenc_error(error, "All queued file downloads failed");
            return NULL;
        }
        g_clear_error(&first_error);
        if (partial) {
            if (succeeded == files->len)
                return g_strdup_printf("%u/%u files saved (%u partial) to %s",
                                       succeeded, files->len, partial, settings->directory);
            return g_strdup_printf("%u/%u files saved (%u partial, %u failed) in %s",
                                   succeeded, files->len, partial, files->len - succeeded,
                                   settings->directory);
        }
        if (succeeded == files->len)
            return g_strdup_printf("%u/%u queued files downloaded to %s", succeeded, files->len,
                                   settings->directory);
        return g_strdup_printf("%u/%u queued files downloaded (%u failed) in %s",
                               succeeded, files->len, files->len - succeeded, settings->directory);
    }
    guint ok_count = 0;
    GError *first_error = NULL;
    char *last_saved = NULL;
    for (guint i = 0; i < files->len; ++i) {
        if (g_cancellable_set_error_if_cancelled(cancel, &first_error)) break;
        NewsFile *f = g_ptr_array_index(files, i);
        gint64 started = g_get_monotonic_time();
        g_mutex_lock(&progress->mutex);
        f->downloading = TRUE;
        f->progress = 0.0;
        g_mutex_unlock(&progress->mutex);
        GError *file_error = NULL;
        gboolean partial = FALSE;
        char *saved = download_file(f, settings, progress, cancel, &file_error, FALSE, NULL, &partial);
        g_mutex_lock(&progress->mutex);
        f->elapsed = (g_get_monotonic_time() - started) / 1000000.0;
        f->downloading = FALSE;
        g_free(f->status);
        if (saved) {
            if (partial) {
                f->status = g_strdup("Saved partial — missing parts or ranges; use PAR2/PAR3 to repair");
            } else {
                f->progress = 1.0;
                f->status = g_strdup("Downloaded — complete; size and CRC32 verified");
            }
            g_free(f->saved_path);
            f->saved_path = g_strdup(saved);
            g_free(last_saved);
            last_saved = saved;
            ok_count++;
        } else {
            f->status = g_strdup_printf("Incomplete — %s", file_error ? file_error->message : "Download failed");
            if (!first_error && file_error) first_error = file_error;
            else g_clear_error(&file_error);
        }
        progress->files_done = i + 1;
        g_mutex_unlock(&progress->mutex);
        if (g_cancellable_is_cancelled(cancel)) break;
    }
    if (files->len == 1) {
        if (ok_count == 1) {
            g_clear_error(&first_error);
            return last_saved;
        }
        g_free(last_saved);
        if (first_error) g_propagate_error(error, first_error);
        else yenc_error(error, "Download failed");
        return NULL;
    }
    g_free(last_saved);
    if (ok_count > 0) {
        g_clear_error(&first_error);
        if (ok_count == files->len)
            return g_strdup_printf("%u/%u queued files downloaded to %s", ok_count, files->len, settings->directory);
        return g_strdup_printf("%u/%u queued files downloaded (%u failed) in %s",
                               ok_count, files->len, files->len - ok_count, settings->directory);
    }
    if (first_error) g_propagate_error(error, first_error);
    else yenc_error(error, "All queued file downloads failed");
    return NULL;
}
#endif
