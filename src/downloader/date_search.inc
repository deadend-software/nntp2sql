/* ---- --since MMDDYYYY: locate the first article posted on/after a date ---- */

/* UTC epoch for a calendar date/time (portable replacement for timegm, which strict POSIX hides). */
static long long utc_epoch(long year, int mon /* 1-12 */, int day, long hh, long mm, long ss) {
    long y = year - (mon <= 2);
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = (long long)era * 146097 + doe - 719468;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

/* Parses MMDDYYYY into a UTC epoch (midnight). Returns -1 if malformed or not a real date. */
static long long parse_since_date(const char *v) {
    if (!v || strlen(v) != 8) return -1;
    for (int i = 0; i < 8; ++i) if (v[i] < '0' || v[i] > '9') return -1;
    int mon = (v[0]-'0')*10 + (v[1]-'0'), day = (v[2]-'0')*10 + (v[3]-'0');
    int year = atoi(v + 4);
    static const int mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (mon < 1 || mon > 12 || year < 1970 || day < 1) return -1;
    int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    if (day > mdays[mon-1] + (mon == 2 && leap)) return -1;
    return utc_epoch(year, mon, day, 0, 0, 0);
}

/* Parses an RFC 5322 Date header ("Tue, 23 Feb 1999 10:11:12 +0100") into a UTC epoch; -1 on failure. */
static long long parse_article_date(const char *d) {
    static const char *months[] = {"jan","feb","mar","apr","may","jun","jul","aug","sep","oct","nov","dec"};
    if (!d) return -1;
    const char *p = strchr(d, ',');
    p = p ? p + 1 : d;
    while (*p == ' ') p++;
    char *end = NULL;
    long day = strtol(p, &end, 10);
    if (end == p || day < 1 || day > 31) return -1;
    p = end; while (*p == ' ') p++;
    int mon = -1;
    for (int i = 0; i < 12; ++i) if (strncasecmp(p, months[i], 3) == 0) { mon = i; break; }
    if (mon < 0) return -1;
    p += 3; while (isalpha((unsigned char)*p)) p++;
    long year = strtol(p, &end, 10);
    if (end == p) return -1;
    if (end - p <= 2) year += year < 70 ? 2000 : 1900;
    p = end;
    long hh = 0, mm = 0, ss = 0;
    sscanf(p, " %ld:%ld:%ld", &hh, &mm, &ss);
    long off = 0; /* numeric zone offset, if present */
    const char *z = p;
    while (*z && *z != '+' && *z != '-') z++;
    if (*z && strlen(z) >= 5 && isdigit((unsigned char)z[1])) {
        long hhmm = atol(z + 1);
        off = (hhmm / 100) * 3600 + (hhmm % 100) * 60;
        if (*z == '-') off = -off;
    }
    return utc_epoch(year, mon + 1, (int)day, hh, mm, ss) - off;
}

/* Returns the posting time of the first existing article at or above 'n' (within a short probe),
 * storing its number in *found. Returns -1 if nothing parseable exists there (gap / expired). */
static long long probe_article_date(Conn *c, long long n, long long last, long long *found) {
    for (long long width = 8; width <= 4096; width *= 8) {
        long long hi = n + width - 1 > last ? last : n + width - 1;
        char *ov = nntp_xover(c, n, hi);
        if (g_stop_requested) { free(ov); return -1; }
        if (ov) {
            char *save = NULL;
            for (char *line = strtok_r(ov, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                long long id; char *subj, *auth, *date, *mid, *refs; long long bytes; int lines;
                if (!parse_xover_line(line, &id, &subj, &auth, &date, &mid, &refs, &bytes, &lines)) continue;
                long long t = parse_article_date(date);
                free(subj); free(auth); free(date); free(mid); free(refs);
                if (t >= 0) { *found = id; free(ov); return t; }
            }
            free(ov);
        }
        if (hi >= last) break;
    }
    return -1;
}

/* Binary-searches [first,last] for the lowest article number posted on/after 'since'.
 * Returns last+1 if every article is older. An unreadable probe (expired/missing articles)
 * is treated as older than the date, since expiry removes the oldest articles first. */
static long long find_first_article_since(Conn *c, long long first, long long last, long long since) {
    long long lo = first, hi = last + 1;
    while (lo < hi && !g_stop_requested) {
        long long mid = lo + (hi - lo) / 2, found = 0;
        long long t = probe_article_date(c, mid, last, &found);
        if (t >= 0 && t >= since) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

