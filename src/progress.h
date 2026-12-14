#ifndef NNTP2SQL_PROGRESS_H
#define NNTP2SQL_PROGRESS_H

typedef enum {
    PROGRESS_ADAPTIVE,
    PROGRESS_COMPACT,
    PROGRESS_DETAILED,
    PROGRESS_OFF
} ProgressMode;

typedef struct {
    double last_render_time;
    unsigned int tick;
} ProgressDisplay;

typedef struct {
    const char *group;
    const char *last_item;
    int headers_only;
    int bar_width;
    int active_threads;
    int total_threads;
    long long completed;
    long long total;
    long long stored;
    long long missing;
    long long bytes_downloaded;
    long long sql_records_updated;
    double start_time;
} ProgressSnapshot;

int progress_mode_parse(const char *text, ProgressMode *mode);
const char *progress_mode_name(ProgressMode mode);
double progress_now_seconds(void);
void progress_print_speed_summary(long long items, long long bytes, double started, int headers_only);
void progress_render(ProgressDisplay *display, const ProgressSnapshot *snapshot,
                    ProgressMode mode, int final, int resized);

#endif
