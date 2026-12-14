#define _POSIX_C_SOURCE 200809L
#include "progress.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <unistd.h>

int progress_mode_parse(const char *text, ProgressMode *mode) {
    if (!text || !mode) return 0;
    if (strcmp(text, "adaptive") == 0) *mode = PROGRESS_ADAPTIVE;
    else if (strcmp(text, "compact") == 0) *mode = PROGRESS_COMPACT;
    else if (strcmp(text, "detailed") == 0) *mode = PROGRESS_DETAILED;
    else if (strcmp(text, "off") == 0) *mode = PROGRESS_OFF;
    else return 0;
    return 1;
}

const char *progress_mode_name(ProgressMode mode) {
    switch (mode) {
        case PROGRESS_ADAPTIVE: return "adaptive";
        case PROGRESS_COMPACT: return "compact";
        case PROGRESS_DETAILED: return "detailed";
        case PROGRESS_OFF: return "off";
    }
    return "adaptive";
}

double progress_now_seconds(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1000000.0;
}

static void format_duration(double seconds, char *buf, size_t size) {
    if (seconds < 0.0 || seconds > 359999.0) {
        snprintf(buf, size, "--:--");
        return;
    }
    long total_sec = (long)(seconds + 0.5);
    long hrs = total_sec / 3600;
    long mins = (total_sec % 3600) / 60;
    long secs = total_sec % 60;
    if (hrs > 0) snprintf(buf, size, "%02ld:%02ld:%02ld", hrs, mins, secs);
    else snprintf(buf, size, "%02ld:%02ld", mins, secs);
}

static void format_byte_rate(double bytes_per_sec, char *buf, size_t size) {
    if (bytes_per_sec >= 1048576.0)
        snprintf(buf, size, "%.2f MB/s", bytes_per_sec / 1048576.0);
    else if (bytes_per_sec >= 1024.0)
        snprintf(buf, size, "%.1f KB/s", bytes_per_sec / 1024.0);
    else
        snprintf(buf, size, "%.0f B/s", bytes_per_sec);
}

void progress_print_speed_summary(long long items, long long bytes, double started, int headers_only) {
    double elapsed = progress_now_seconds() - started;
    if (elapsed < 0.001) elapsed = 0.001;
    char byte_rate[32];
    format_byte_rate((double)bytes / elapsed, byte_rate, sizeof(byte_rate));
    printf("Average download speed: %.1f %s, %s\n",
           (double)items / elapsed, headers_only ? "hdr/s" : "art/s", byte_rate);
}

static int terminal_columns(void) {
    struct winsize ws;
    if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return (int)ws.ws_col;
    const char *env = getenv("COLUMNS");
    if (env && atoi(env) > 0) return atoi(env);
    return 0;
}

static void write_progress_line(const char *line) {
    if (isatty(STDOUT_FILENO)) fputs("\r\033[2K", stdout);
    else fputc('\r', stdout);
    fputs(line, stdout);
    fflush(stdout);
}

static int make_bar(char *bar, size_t size, int width, double percent,
                    long long completed, int final) {
    if (width < 0) width = 0;
    if ((size_t)width >= size) width = (int)size - 1;
    int filled = (int)((percent / 100.0) * width + 0.5);
    if (filled > width) filled = width;
    for (int i = 0; i < width; ++i) {
        if (i < filled) bar[i] = '#';
        else if (i == filled && completed > 0 && !final) bar[i] = '>';
        else bar[i] = '-';
    }
    bar[width] = '\0';
    return width;
}

void progress_render(ProgressDisplay *display, const ProgressSnapshot *s,
                    ProgressMode mode, int final, int resized) {
    if (mode == PROGRESS_OFF) return;
    double now = progress_now_seconds();
    if (!final && !resized && display->last_render_time > 0.0 &&
        (now - display->last_render_time) < 0.025) return;
    display->last_render_time = now;

    static const char spin[] = "|/-\\";
    char indicator = final ? '*' : spin[display->tick++ & 3];
    double elapsed = now - s->start_time;
    if (elapsed < 0.001) elapsed = 0.001;
    double item_rate = (double)s->completed / elapsed;
    double byte_rate = (double)s->bytes_downloaded / elapsed;
    long long remaining = s->total > s->completed ? s->total - s->completed : 0;
    double eta_sec = item_rate > 0.0 && remaining > 0 ? (double)remaining / item_rate : 0.0;
    if (!final && remaining > 0 && item_rate > 0.0 && eta_sec < 1.0) eta_sec = 1.0;
    double percent = s->total > 0 ? 100.0 * (double)s->completed / (double)s->total : 100.0;
    if (percent > 100.0) percent = 100.0;

    char elapsed_s[32], eta_s[32], byte_rate_s[32], bar[68], line[1024];
    format_duration(elapsed, elapsed_s, sizeof(elapsed_s));
    if (final || remaining == 0) snprintf(eta_s, sizeof(eta_s), "00:00");
    else if (s->completed == 0) snprintf(eta_s, sizeof(eta_s), "--:--");
    else format_duration(eta_sec, eta_s, sizeof(eta_s));
    format_byte_rate(byte_rate, byte_rate_s, sizeof(byte_rate_s));

    int columns = terminal_columns();
    int bar_width = s->bar_width > 0 ? s->bar_width : 24;
    if (bar_width > 60) bar_width = 60;
    if (columns > 0) {
        int max_bar = columns >= 100 ? 24 : (columns >= 70 ? 12 : (columns >= 55 ? 8 : 0));
        if (bar_width > max_bar) bar_width = max_bar;
    }
    make_bar(bar, sizeof(bar), bar_width, percent, s->completed, final);

    const char *mode_label = s->headers_only ? "Headers/XOVER" : "Group/HEAD";
    const char *unit_label = s->headers_only ? "hdr/s" : "art/s";
    const char *item_label = s->last_item && *s->last_item ? s->last_item : "starting...";
    int length;

    if (mode == PROGRESS_COMPACT) {
        if (columns <= 0) {
            length = snprintf(line, sizeof(line), "[%s] %5.1f%% %lld/%lld",
                              bar, percent, s->completed, s->total);
        } else if (columns >= 18) {
            int compact_width = columns - 14;
            if (compact_width > bar_width) compact_width = bar_width;
            if (compact_width < 1) compact_width = 1;
            make_bar(bar, sizeof(bar), compact_width, percent, s->completed, final);
            length = snprintf(line, sizeof(line), "[%s] %3.0f%% %lld/%lld",
                              bar, percent, s->completed, s->total);
            if (length < 0) return;
            if (length >= columns) {
                compact_width = columns - 8;
                if (compact_width < 0) compact_width = 0;
                make_bar(bar, sizeof(bar), compact_width, percent, s->completed, final);
                length = snprintf(line, sizeof(line), "[%s] %3.0f%%", bar, percent);
            }
        } else {
            length = snprintf(line, sizeof(line), "%3.0f%%", percent);
        }
    } else if (mode == PROGRESS_DETAILED) {
        length = snprintf(line, sizeof(line),
            "[%c] %s (%s) [%s] %5.1f%% %lld/%lld (ok:%lld miss:%lld sql:%lld) | T:%d/%d | %.1f %s (%s) | Elapsed %s ETA %s | %s",
            indicator, s->group, mode_label, bar, percent,
            s->completed, s->total, s->stored, s->missing, s->sql_records_updated,
            s->active_threads, s->total_threads, item_rate, unit_label,
            byte_rate_s, elapsed_s, eta_s, item_label);
        if (columns > 0 && length >= columns) line[columns > 1 ? columns - 1 : 0] = '\0';
    } else if (columns <= 0) {
        length = snprintf(line, sizeof(line),
            "[%c] %s (%s) [%s] %5.1f%% %lld/%lld (ok:%lld miss:%lld sql:%lld) | T:%d/%d | %.1f %s (%s) | Elapsed %s ETA %s | %s",
            indicator, s->group, mode_label, bar, percent,
            s->completed, s->total, s->stored, s->missing, s->sql_records_updated,
            s->active_threads, s->total_threads, item_rate, unit_label,
            byte_rate_s, elapsed_s, eta_s, item_label);
    } else {
        length = snprintf(line, sizeof(line),
            "[%s] %s [%s] %5.1f%% %lld/%lld | %.1f %s | %s | ETA %s | T:%d/%d | %.32s",
            s->headers_only ? "XOVER" : "HEAD", s->group, bar, percent,
            s->completed, s->total, item_rate, unit_label, byte_rate_s, eta_s,
            s->active_threads, s->total_threads, item_label);
        if (length < 0 || length >= columns) {
            length = snprintf(line, sizeof(line),
                "[%s] [%s] %5.1f%% %lld/%lld | %.1f %s | %s | ETA %s",
                s->headers_only ? "XOVER" : "HEAD", bar, percent,
                s->completed, s->total, item_rate, unit_label, byte_rate_s, eta_s);
        }
        if (length < 0 || length >= columns) {
            length = snprintf(line, sizeof(line), "%4.0f%% %lld/%lld | %.0f %s | %s | ETA %s",
                percent, s->completed, s->total, item_rate, unit_label, byte_rate_s, eta_s);
        }
        if (length < 0 || length >= columns) {
            length = snprintf(line, sizeof(line), "%3.0f%% %lld/%lld %.0f/s",
                percent, s->completed, s->total, item_rate);
        }
        if (length >= columns) line[columns > 1 ? columns - 1 : 0] = '\0';
    }
    if (length >= 0) {
        if (columns > 0 && length >= columns) line[columns > 1 ? columns - 1 : 0] = '\0';
        write_progress_line(line);
    }
}
