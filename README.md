# nntp2sql (0.78beta)

Download Usenet (NNTP) article headers into a SQL database, then browse, read and fetch them with
GTK4 viewers. The `tetra` ncurses frontend configures and launches downloads. Everything is plain C
and builds on macOS, Linux and BSD.

| Program | What it is |
|---|---|
| `nntp2sql` (0.78beta) | Command-line downloader: NNTP server → SQLite / MySQL / MariaDB / PostgreSQL |
| `tetra` | ncurses setup, profile, and launch interface for `nntp2sql` (colors off by default; `--color` enables them) |
| `isotope-viewer` (0.78beta) | GTK4 article and yEnc reader with incremental database loading, filtering, threaded text posts, replies, and a concurrent download manager |
| `hydrogen-group-viewer` (0.78beta) | GTK4 group catalog reader for the `groups` table, with filtering and sortable name/count/range columns |

Run `nntp2sql` with no arguments for the complete, always-current option reference. Man pages:
`nntp2sql(1)`, `tetra(1)`, `isotope-viewer(1)`, `hydrogen-group-viewer(1)`.

## Features

**Downloading**
- NNTP over implicit TLS (`--ssl`) or STARTTLS, optional authentication
- Read one article by group and article number with `--read-article`; show every header and optionally fetch
  the body with `--read-body`. Output can be readable text or JSON, to the terminal or a file.
- Article reading can use the regular config file without opening a database, or saved database settings via
  `--load-config-db`.
- Provider presets: `--provider easynews` or `--provider giganews` (custom `--host`/`--port` override them)
- Parallel connections (16 by default, up to 64), automatic reconnect and retry, live progress with
  article/byte rates, and a resize-aware plain-text layout
- Select live progress as adaptive, compact, detailed, or off with `--progress-mode`; it can also be
  set in the saved config or in Tetra's Progress mode selector
- By default, fetch overview headers with parallel OVER/XOVER ranges. Use `--no-headers-only`
  (`--full-headers`) to fetch each article's full header with HEAD; `--headers-only` is accepted
  explicitly as well.
- `--limit N` for the newest N articles, `--articles N` for exactly N stored,
  `--since MMDDYYYY` to start at the first article posted on or after a date,
  `--resume` to continue from the last article already stored for the group,
  `--batch-size N` to control headers per parallel XOVER request (1–500, default 500; use 1 for
  one request per worker),
  `--compress` to negotiate standard NNTP DEFLATE compression when advertised
- Clean Ctrl+C: workers unwind normally and stored progress is committed before exit
- Failures are reported with actionable context and categorized exit codes: argument/configuration (2/3),
  network/TLS/NNTP/authentication (10–15), database (20–22), and runtime or partially failed downloads (30).
  Failed article requests are retried and a run that finishes with failed requests or writes exits non-zero;
  `--log` failures are fatal instead of silently disabling logging. Ctrl+C exits 130 after cleanup.
- `--show-speed` prints average article and byte rates after each group
- `tetra` provides keyboard-driven configuration editing, secure load/save, and foreground download launch
- Tetra uses a plain terminal interface by default; pass `--color` to enable colors or `--theme auto|dark|light`
  to choose the palette. `--no-color` explicitly disables colors.
- Bounded memory on huge groups (the work queue is built in windows, not for the whole group at once)

**Storage**
- SQLite, MySQL/MariaDB and PostgreSQL
- One row per `(group, article number)`: re-fetching updates rows instead of duplicating them
- `--remove-duplicates` repairs older databases (same article number or same Message-ID within a group;
  cross-posts are kept)
- Headers that are not valid UTF-8 (Latin-1 / Windows-1252 from old newsreaders) are converted instead of
  being rejected by the database
- Text metadata, article bodies, JSON output, viewer search, and database connections use UTF-8; MySQL uses
  `utf8mb4` and PostgreSQL uses a UTF-8 client encoding when supported

**Groups**
- `--list-groups` downloads the server's whole newsgroup list into the `groups` table

**Configuration**
- `--save-config` saves your options to `~/.config/nntp2sql/nntp2sql.conf` (mode 0600)
- `--save-config-db` saves them inside the database, in a table named after it (`news0` → `news0_settings`);
  the two are independent
- `--load-config` / `--load-config-db` show what is saved (or, with an option that asks for work, use it)
- `--confirm-db-defaults` shows what the database's stored defaults would change and asks first
- Both viewers use these as defaults, so a saved server and login are filled in when you open them

**Export and viewers**
- HTML export of one group or a list of groups
- Viewers detect nntp2sql databases (`news0`, `news1`, ...) automatically and start with connection
  strings that work on a default local MySQL, PostgreSQL or SQLite
- Isotope streams a selected group's headers into the list as they are read, shows elapsed-time and header
  progress, and provides a Stop loading control. Large MySQL groups use the stored group count as an estimate
  instead of waiting for a full-table count before any headers appear; the client read timeout is disabled
  for streaming so a fixed timeout does not cut off a long read.
- Isotope keeps connection/download options in a separate Settings window, with icon actions in the header bar.
  Search accepts multiple ANDed terms, `-term` exclusions, and `file:term` filename-only terms; an optional,
  persisted likely-spam heuristic can hide matching headers. Multi-file queues download concurrently, up to
  the configured worker limit (1–64; default 4), and verify decoded sizes and CRC32 before saving. The download
  manager reports per-file progress and speed, can download just the selected queued file, shows failures in a
  separate window, and Clear queue cancels active downloads as well as removing pending items. Header loading
  can continue during downloads, with independent cancellation and progress; the manager shows active worker
  utilization and presents each verified result as one file.
- In **Text articles** mode, Isotope displays a native expandable tree built from `References`: every reply is
  nested beneath the article it answers, including metadata, type icons, selection, and Read article actions.
- Hydrogen is the sortable group catalog reader. Both viewers have separate `--version` output.

## Requirements

- Tooling: Autotools (`autoconf`, `automake`, `libtool`), `pkg-config`, a C11 compiler.
- Core libraries: `openssl`, `zlib`, `sqlite3`, `mysqlclient` (MariaDB/MySQL), optional `libpq`
  (PostgreSQL; the viewers load it at run time if present). zlib is required for NNTP DEFLATE support.
- Viewer libraries (GTK4): `gtk4`, `glib2`, `pango`, `harfbuzz`, `gdk-pixbuf2`, `cairo`, `graphene`, and
  zlib (also used by the NNTP downloader for `--compress`).
- `tetra`: ncurses development headers and libraries.

macOS (Homebrew)
```sh
brew install autoconf automake libtool pkg-config ncurses \
             openssl@3 zlib sqlite mysql gtk4 pango harfbuzz gdk-pixbuf cairo graphene libpq
```

Debian/Ubuntu
```sh
sudo apt-get install -y build-essential autoconf automake libtool pkg-config \
    libssl-dev zlib1g-dev libsqlite3-dev libmysqlclient-dev libpq-dev libncurses-dev \
    libgtk-4-dev libglib2.0-dev libpango1.0-dev libharfbuzz-dev \
    libgdk-pixbuf-2.0-dev libcairo2-dev libgraphene-1.0-dev
```

Fedora
```sh
sudo dnf install -y gcc autoconf automake libtool pkgconf-pkg-config \
    openssl-devel sqlite-devel mysql-devel postgresql-devel ncurses-devel \
    gtk4-devel glib2-devel pango-devel harfbuzz-devel \
    gdk-pixbuf2-devel cairo-devel graphene-devel
```

FreeBSD
```sh
pkg install autoconf automake libtool pkgconf \
    openssl sqlite3 mysql80-client postgresql15-client ncurses \
    gtk4 glib pango harfbuzz gdk-pixbuf2 cairo graphene
```

## Build
```sh
autoreconf -fi
mkdir -p build
cd build
../configure
make -j
sudo make install        # installs the programs and their man pages
```
- Build in a separate directory to keep generated files out of the source tree.
- Executables are built in `bin/` under the build directory (for an in-tree build, the repository's `bin/`).
- The viewers are built by default; disable them with `../configure --disable-viewer`.
- On macOS, `../configure --enable-macos-bundles` also builds
  `bin/isotope-viewer.app` and `bin/hydrogen-group-viewer.app`; `make install` installs them under
  `<prefix>/Applications`.
- Tetra is built by default on POSIX systems; use `../configure --disable-tetra` to omit the ncurses frontend.
- PostgreSQL support is built into `nntp2sql` when `libpq` is found.
- Use `../configure --enable-static` to statically link the executables. All enabled dependencies must provide
  static libraries and usable `pkg-config --static` metadata.
- For a MinGW cross-build, install the Windows-target compiler, libraries, and `pkg-config` wrapper, then use
  Autoconf's host triplet (replace it with the one used by your toolchain):
  ```sh
  CC=x86_64-w64-mingw32-gcc \
  WINDRES=x86_64-w64-mingw32-windres \
  PKG_CONFIG=x86_64-w64-mingw32-pkg-config \
      ../configure --host=x86_64-w64-mingw32
  make
  ```
  `--host` selects the Windows resource rules; `PKG_CONFIG` must resolve Windows-target dependencies, not
  the build machine's native libraries. Add `--enable-static` if the cross toolchain supplies static archives.

## Performance profiles and optimization tips

These are sizing starting points, not minimum application requirements or guaranteed article rates. Provider
limits, article/header size, server load, TLS/compression, database durability, and competing workloads can
change throughput substantially. Test a representative group and compare both articles/s and bytes/s; do
not size by CPU count alone.

### Local MySQL / MariaDB

The downloader and database share one machine; keep the database files on local SSD/NVMe storage.

| Profile | Suggested machine | Starting downloader settings | MySQL/MariaDB notes |
|---|---|---|---|
| Minimum practical | 4 modern CPU cores, 8 GB RAM, SATA SSD | 4–8 `--threads`; default `--batch-size 500` | Leave memory for the OS; a 2–4 GB buffer pool is only a starting point if the DB is dedicated |
| Recommended | 8 cores (or 4 fast cores), 16–32 GB RAM, NVMe SSD | 8–16 `--threads`; batch 500 | Size the buffer pool for the active data/index set; reserve RAM for nntp2sql, Isotope, and the OS |
| High performance | 12–16 cores, 32–64 GB RAM, fast NVMe with sustained writes | Benchmark 16–32 `--threads` before trying more | On a dedicated DB host, a 50–70% RAM buffer-pool starting range may fit; avoid swapping and retain durable commits |

The buffer-pool percentages are not appropriate for a shared desktop by default. Give the database only
memory that is not needed by the OS, downloader, and viewers. When the database is a bottleneck, check
storage latency, InnoDB buffer-pool reads, redo/checkpoint activity, and CPU before changing server settings.

### Remote database on a LAN

Keep the downloader and database on the same wired LAN when possible. A low-latency path (typically under
1 ms round-trip) matters more than adding CPU once sequential database writes are waiting on the network.

| Profile | Downloader host | Database host and network | Starting downloader settings |
|---|---|---|---|
| Minimum practical | 4 cores, 8 GB RAM | 4 cores, 16 GB RAM, SSD; 1 GbE | 4–8 `--threads`; batch 250–500 |
| Recommended | 8 cores, 16 GB RAM | 8 cores, 32 GB RAM, NVMe; 2.5 or 10 GbE | 8–16 `--threads`; batch 500 |
| High performance | 12–16 cores, 32 GB RAM | 12–16 cores, 64 GB RAM, fast NVMe; 10 GbE | Benchmark 16–32 `--threads`; increase only while the NNTP source benefits |

These assume a lightly loaded, wired LAN. Wi-Fi, shared links, firewall inspection, and overloaded storage
can dominate the result. More NNTP workers do not make SQL writes parallel.

### WAN / Internet-connected NNTP or database

For WAN downloads, estimate the transfer ceiling from available bandwidth: 100 Mbit/s is 12.5 MB/s raw,
and 1 Gbit/s is 125 MB/s raw, before protocol/TLS overhead and other traffic. Article rates depend on the
actual transferred bytes per article, so use observed byte rates rather than a fixed articles/s promise.

| Profile | Downloader and link | Database placement | Starting downloader settings |
|---|---|---|---|
| Minimum practical | 4 cores, 8 GB RAM; stable 25–50 Mbit/s | Prefer local SSD; if remote, place it near the downloader | 8–16 `--threads`; default batch 500 |
| Recommended | 8 cores, 16 GB RAM; 100–300 Mbit/s | Local or same cloud region/VPC; keep DB RTT low | 16 `--threads`, then compare 8/16/32 |
| High performance | 12–16 cores, 32–64 GB RAM; 1 Gbit/s or faster | Co-locate downloader and DB; fast local NVMe on DB host | Benchmark 16–32 workers; use higher values only within provider limits and measured benefit |

A remote database across a high-latency WAN can become the bottleneck: article writes are issued through a
single database connection, so per-write network round trips can dominate. Prefer running the downloader
beside the database and sending NNTP traffic over the WAN. If that is not possible, measure database RTT and
compare it with an otherwise identical local-database run.

### Optimization checklist

1. The default uses `--headers-only` so the server can return OVER/XOVER ranges. Full HEAD mode
   (`--no-headers-only`) makes one request per article and is usually slower.
2. Keep `--batch-size 500` initially. Smaller values add protocol round trips; use `1` only for diagnosis
   or when specifically needed for server compatibility.
3. Tune `--threads` in controlled steps (for example 4, 8, 16, 32). Respect provider/account connection
   limits. Stop increasing when article/byte rates flatten, errors rise, or CPU, storage, network, or DB
   latency saturates.
4. Test `--compress` on the actual server. Compression can reduce WAN traffic for compressible headers but
   costs CPU and may not help on a fast link; it is enabled only when the server advertises DEFLATE.
5. Put MySQL/MariaDB data and SQLite files on SSD/NVMe, not a busy spinning disk, network share, or
   removable drive. Check free space and write latency; keep backups before database tuning.
6. Watch the right resource while downloading: per-core CPU utilization, memory/swap, disk queue/latency,
   NIC throughput and drops, database waits, and NNTP reconnect/errors. A `powersave` governor alone does
   not prove CPU throttling; compare actual clock and utilization under load.
7. Change one setting at a time and repeat the same workload. Do not weaken MySQL/PostgreSQL/SQLite
   durability settings unless the data-loss trade-off is understood and accepted.

`nntp2sql` serializes database writes; extra workers improve NNTP-side concurrency, but cannot provide
unlimited database write parallelism. This section also covers [database performance](#optimizing-mysql-and-nntp2sql) for engine-specific
observability and tuning suggestions.

## Quick start

Newest 5000 articles of a group into a local SQLite file:
```sh
./bin/nntp2sql --host news.example.com --ssl --user me --pass secret \
    --db-type sqlite --db-name news.db --init-db \
    --group alt.test --limit 5000 --headers-only
./bin/isotope-viewer --db-type sqlite news.db
```

Read article 12345's headers using the server and group in the saved config file:
```sh
./bin/nntp2sql --group alt.test --read-article 12345
./bin/nntp2sql --group alt.test --read-article 12345 --output article.txt
```

Save the article and its body as JSON. Use `--load-config-db` with `--db-type` and `--db-name` to load a
saved database profile instead of the config file:
```sh
./bin/nntp2sql --group alt.test --read-article 12345 --read-body \
    --output-format json --output article.json
./bin/nntp2sql --db-type sqlite --db-name news.db --load-config-db \
    --read-article 12345 --read-body --output-format json --output article.json
```

Everything posted since 15 October 2026, into MySQL:
```sh
./bin/nntp2sql --host news.example.com --ssl --user me --pass secret \
    --db-type mysql --db-name news0 --db-user root --init-db \
    --group alt.test --since 10152026 --headers-only
```

## Command reference (summary)

Run `./bin/nntp2sql` for descriptions and defaults of every switch.

| Area | Options |
|---|---|
| News server | `--provider` `--host` `--port` `--ssl` `--starttls` `--user` `--pass` `--compress` `--no-compress` |
| Database | `--db-type` `--db-name` `--db-host` `--db-port` `--db-user` `--db-pass` |
| What to fetch | `--group` `--read-article` `--read-body` `--headers-only`/`--xover` `--limit` `--articles`/`--count`/`--max-articles`/`-n` `--since`/`--from-date` `--resume`/`--continue`/`--from-last` `--threads` `--batch-size` `--retries` `--upsert` `--update-only`/`--no-upsert` |
| Groups and maintenance | `--list-groups`/`--all-groups` `--remove-duplicates`/`--dedupe` `--export-html` `--export-html-out` `--group-list` |
| Creating a database | `--init-db` `--create-db` `--skeleton-db`/`--create-skeleton-db` |
| Configuration | `--save-config` `--save-config-db` `--load-config`/`--read-config` `--load-config-db`/`--read-config-db` `--confirm-db-defaults`/`--ask-db-defaults` `--no-config` `--conf` `--write-conf` |
| Output | `--output`/`--output-file` `--output-format text|json` `--progress-width` `--progress-mode adaptive|compact|detailed|off` `--show-speed` `--verbose` `--log` `--help` `--version` |
| Tetra | `tetra [--config FILE] [--backend PATH] [--no-color|--color] [--theme auto|dark|light]` |

`--list-groups`, `--remove-duplicates`, `--create-db`, `--skeleton-db`, `--write-conf`, `--save-config`,
`--save-config-db` do their job and exit without downloading articles. `--load-config` and `--load-config-db`
do the same when used alone, and read settings for the run when combined with an option that asks for work.

### Reading a single article

`--read-article NUMBER` selects a group article directly from the NNTP server. It fetches all headers and
prints readable text by default; `--read-body` also retrieves the body. `--output-format json` writes a
JSON object with server, group, article number, common parsed metadata, the complete header list (including
duplicate fields), raw headers, and an optional body. `--output FILE` (alias `--output-file`) saves either
format; omit it to write to standard output. Control characters in text output are escaped to avoid terminal
control sequences.

For file configuration, set the NNTP host, port, TLS/authentication options, and group in the usual saved
config and run `--read-article NUMBER`; this does not need or modify a database. To read connection defaults
from a database, use `--load-config-db` with the database named on the command line:
```sh
./bin/nntp2sql --group alt.test --read-article 12345
./bin/nntp2sql --db-type sqlite --db-name news.db --load-config-db \
    --read-article 12345 --read-body --output-format json --output article.json
```

### Exit codes

| Code | Meaning |
|---|---|
| 0 | Success |
| 2 | Invalid or missing arguments |
| 3 | Bad configuration file |
| 10–15 | Network, TLS, NNTP greeting, NNTP command or login failure |
| 20–22 | Database connection, schema or statement failure |
| 30 | Runtime error, or a download that ended with failed requests or writes |
| 130 | Stopped with Ctrl+C |

## Resuming

`--resume` (aliases `--continue`, `--from-last`) picks up where the last run stopped. It looks up the highest
article number already stored for the group and starts there, so each run only fetches what is new:
```sh
./bin/nntp2sql --db-type mysql --db-name news0 --load-config-db --group alt.test --resume --headers-only
```
The last stored article is fetched again (harmless, writes are upserts) so a batch that was cut off is
completed. If nothing is stored yet the run starts normally; if the stored numbers are beyond the server's
range (a renumbered group) it warns and starts from the beginning. With `--limit N` it takes N articles
going forward from that point; with `--since` it starts at the later of the two.

## Saving configuration

```sh
# To the file ~/.config/nntp2sql/nntp2sql.conf only:
./bin/nntp2sql --host news.example.com --ssl --user me --pass secret --threads 8 --save-config

# Into the database only (a table named after it: news0 -> news0_settings):
./bin/nntp2sql --host news.example.com --ssl --user me --pass secret --threads 8 \
    --db-type mysql --db-name news0 --db-user root --save-config-db

# Later: name only what changes, and review what the database would apply:
./bin/nntp2sql --db-type mysql --db-name news0 --db-user root --confirm-db-defaults \
    --group alt.test --limit 1000
```

**Reading settings explicitly.** The saved file is already read silently into normal runs when it exists,
and the database's settings are applied automatically. `--load-config` and `--load-config-db` make that
explicit and report what was read (passwords hidden); they fail with exit code 3 if the file or the stored
settings are missing. `--load-config-db` always needs the database named on the command line with `--db-name`
(e.g. `--db-type mysql --db-name news0`); one supplied only by a config file does not count. On their own they only *show* the settings and exit, touching no server. Add an option
that asks for work and they read the settings and then do it:
```sh
./bin/nntp2sql --db-type mysql --db-name news0 --load-config-db                   # show what news0 stores, then exit
./bin/nntp2sql --db-type mysql --db-name news0 --load-config-db --group alt.test  # use news0's settings and download headers
```
Combine one with a save option to copy settings between the two places (then exit):
```sh
# database -> file
./bin/nntp2sql --db-type mysql --db-name news0 --db-user root --load-config-db --save-config
# file -> another database
./bin/nntp2sql --load-config --db-type mysql --db-name news1 --db-user root --save-config-db
```

**Precedence.** Command-line options always win. Below that, server, port, group, threads and similar
settings stored in the database override the config file, while the NNTP login from the config file wins
over the one stored in the database. Anything unset takes the built-in default. The saved file is read
automatically when it exists; `--no-config` skips it.

**Both places hold passwords in plain text.** The file is created readable only by you; protect the
database the same way.

## Database schema

| Table | Columns |
|---|---|
| `groups` | `name` (unique), `article_count`, `first`, `last` |
| `articles` | `artnum`, `subject`, `author`, `date`, `message_id`, `refs`, `bytes`, `line_count`, `group_name`; unique index on `(group_name, artnum)` |
| `<database>_settings` | `key`, `value` (options stored by `--save-config-db`), e.g. `news0_settings` in the database `news0`; a SQLite file `data/news.db` uses `news_settings` |

The options table is named after the database, so each database keeps its own settings (only letters, digits
and `_` are kept in the name). Databases made by older versions stored them in one table called `settings`:
the first time `nntp2sql` opens such a database it copies those rows into the new table (the old table is left
in place), and the viewers read the old table whenever the new one is empty.

## Optimizing MySQL and nntp2sql

There is no universal set of database tweaks: measure the actual import and viewer workload, change one
setting at a time, and compare on a backup or test copy. MySQL, MariaDB and PostgreSQL settings are normally
changed in the server configuration; SQLite PRAGMAs apply to a particular database or connection. These
settings are not changed automatically by `nntp2sql`. On a machine running both the database and Isotope,
leave memory and disk bandwidth for the viewer, the operating system and other applications.

**MySQL / MariaDB**
- `innodb_buffer_pool_size` is usually the most important InnoDB memory setting. Size it for the frequently
  used table and index working set. Around 50–70% of RAM is only a starting point for a dedicated database
  server; on a shared machine, use less and watch for swapping and memory pressure.
- Monitor buffer-pool reads, disk I/O, redo/checkpoint activity and slow queries with Performance Schema
  and the `sys` schema. Use `EXPLAIN` for slow statements before adding indexes; the existing
  `(group_name, artnum)` index supports group/article lookups, and redundant indexes add write cost.
- On write-heavy imports, review `innodb_redo_log_capacity`, storage latency and (where appropriate)
  `innodb_io_capacity`. Relaxing `innodb_flush_log_at_trx_commit` or setting `sync_binlog` below 1 can
  improve throughput but weakens crash durability and can lose recent commits; keep durable settings
  unless that trade-off is explicitly acceptable. Names and behavior vary by MySQL/MariaDB version.
- Percona Monitoring and Management (PMM) and Percona Toolkit can help identify bottlenecks; they are
  diagnostic tools, not automatic speed-ups. ProxySQL can help with connection pooling/routing in some
  deployments, but adds another service to operate. More `--threads` increases NNTP concurrency, not
  parallel SQL writes; the application's database writes are serialized and batched.

**PostgreSQL**
- As initial estimates, `shared_buffers` is often around 20–25% of RAM, while `effective_cache_size`
  describes (but does not allocate) memory available to PostgreSQL and the operating-system cache.
- Set `work_mem` cautiously: it can be used by multiple sort/hash operations per query and by concurrent
  queries, so a large value can multiply into high memory use. Tune `max_wal_size`, checkpoint settings
  and autovacuum from observed workload and server metrics rather than copying another server's values.
- Use `EXPLAIN (ANALYZE, BUFFERS)` to diagnose query plans and `pg_stat_statements` to find expensive
  queries. `auto_explain` can capture slow plans; PgBouncer can help workloads with frequent connection
  setup, but neither an extension nor a pooler fixes slow disk or poor query plans.

**SQLite**
- Keep the database on a local disk, add only indexes needed by real queries, and use transactions for
  batches of writes. `PRAGMA optimize` can refresh planner statistics. WAL mode can let readers coexist
  better with a writer, but SQLite still allows only one writer at a time and WAL is unsuitable for many
  network filesystems.
- `busy_timeout`, `cache_size` and `mmap_size` may help particular workloads, at a cost in wait time or
  memory. Changing `synchronous` can trade durability for speed; understand the risk before lowering it.
  SQLite extensions such as FTS5 are useful for specific features, not general-purpose acceleration.

Back up first, check the documentation for your exact database version, and benchmark with representative
header imports and viewer loads. There is no exhaustive or universally beneficial list of tuning options.

## Viewers

```sh
./bin/isotope-viewer                                     # opens with the defaults; click Open
./bin/isotope-viewer --version                           # isotope-viewer 0.78beta
./bin/isotope-viewer --db-type mysql "127.0.0.1,news0,root,,3306"
./bin/isotope-viewer --db-type postgres "host=localhost dbname=news0 user=me password=pw"
./bin/hydrogen-group-viewer --db-type sqlite news.db
./bin/hydrogen-group-viewer --version                   # hydrogen-group-viewer 0.78beta
```

Connection strings, by backend: SQLite takes a file (or a folder of files); MySQL and PostgreSQL take
`host,database,user,password,port` (also `scheme://user:pass@host:port/db` and
`host=... dbname=... user=... password=...`). Defaults for a stock local install:
`nntp2sql.db`, `127.0.0.1,nntp2sql,root,,3306`, `127.0.0.1,nntp2sql,postgres,,5432`. If the default
database is not there, the first nntp2sql database found is opened instead.

### isotope-viewer

Isotope is the article and file reader for data collected by `nntp2sql`. It opens quickly by loading
only the group list; choose a group to load its articles, or choose **All groups** when the database is small
enough to hold everything in memory. Headers are displayed as they arrive. The progress bar reports the number
read and elapsed time; an available database total is marked as an estimate. **Stop loading** cancels the
active read.

The top header bar has icon buttons to detect databases, open/reload the selected database, and open Settings.
Settings contains the database and NNTP connection details, worker count, and default download folder. When
SQLite is selected, it also shows a filtered SQLite database file chooser; the chooser is hidden for MySQL and
PostgreSQL.
Preferences and filters are remembered between runs.

- **Files** lists yEnc files grouped from their parts; **Articles** lists individual posts; **Text articles**
  shows text posts as an expandable `References`-based discussion tree, with every reply nested beneath its parent.
- Use **Sort** to order the current list by the Subject, From/poster, Date, Newsgroups, Message-ID, or References
  header, or by article number or file size. Choose either direction where applicable. The default order
  preserves the existing article sequence and threaded layout.
- Search terms are ANDed across subject, filename, poster, group, date, Message-ID, article number, status, and
  queue state. Prefix a term with `-` to exclude it; prefix it with `file:` to search filenames only. For
  example, `martin -live file:.zip -file:sample` includes matching Martin ZIP listings but excludes live and
  sample filenames. The optional **Hide likely spam** filter is a header-only heuristic; it may hide wanted
  posts. Incomplete or ambiguous yEnc files can also be hidden.
- Double-click a post, or choose **Read article**, to open a separate reader window. It displays article
  headers and content, extracts supported MIME or inline yEnc images, provides zoom and Save image controls,
  and supports quoted replies through NNTP POST.
- Checking a file adds it to the bottom **Download Manager**; unchecking removes it. The manager shows every
  queued/downloaded file, per-file progress, poster/date/size/state, sorting, stop, remove, delete, and clear
  controls. Large queue changes are processed in batches and the manager list is built incrementally to keep
  the reader responsive; downloads can start once the queue scan completes, without waiting for every row to
  appear. Transfer status reports processed files, received bytes, and a rolling payload-speed estimate;
  per-file speeds are smoothed as data arrives, and connection setup is shown separately. Multi-file queues use up to the
  configured worker count (default 4, maximum 64); multipart pieces are assembled and verified by size and
  CRC32. Existing files are never overwritten.

### hydrogen-group-viewer

Hydrogen is the lightweight group catalog reader. It lists every row in the database's `groups` table with the
group name, estimated article count, first article number, and last article number. Populate that table with
`nntp2sql --list-groups`, then use Hydrogen to filter group names and sort any column. It is useful for choosing
which groups to load in Isotope and for checking whether a server's group list was imported successfully.

## Application icons

Each GUI program has its own icon, named like the program:

| Program | Icon | Artwork |
|---|---|---|
| `isotope-viewer` | A newspaper (masthead, headlines, photo, columns) with a small network badge | `icons/hicolor/scalable/apps/isotope-viewer.svg` |
| `hydrogen-group-viewer` | A card listing newsgroups as an indented hierarchy, on a green tile, with a hydrogen-atom badge | `icons/hicolor/scalable/apps/hydrogen-group-viewer.svg` |

Both are rendered at 16–512 px. Where the platform allows it, each program uses its icon automatically:

| Platform | How the icon is used | Status |
|---|---|---|
| macOS | The Dock icon is set at run time through the Objective-C runtime (a bare binary has no bundle icon); `icons/<program>.icns` is provided for an `.app` bundle | Tested: for both programs the Dock icon changes from the generic default to the program's own icon |
| Linux / BSD | GTK looks up the icon `<program>` in the icon theme. `make install` puts the PNG/SVG files in `<prefix>/share/icons/hicolor` and the `.desktop` files in `<prefix>/share/applications`; from a build folder the programs add `./icons` to GTK's search path | Lookup tested with GTK on macOS and the install paths checked with a staged install; not run on a Linux or BSD desktop |
| Windows | The window icon comes from the same icon-theme lookup. Each `.exe` gets its icon from `icons/<program>.rc` / `<program>.ico`, compiled with `windres` when configured for a MinGW host | Written but not built or run (no Windows machine available) |

`icons/make-icons.sh` regenerates every size, the `.ico` and the `.icns` of both icons from the SVGs (needs
`rsvg-convert`, `python3`, and `iconutil` on macOS). GTK has no per-window icons on macOS and the icon theme
cannot be used there for the Dock, which is why the macOS path is separate.

## HTML export
```sh
./bin/nntp2sql --db-type sqlite --db-name news.db --export-html --group alt.test --export-html-out alt.test.html
./bin/nntp2sql --db-type sqlite --db-name news.db --export-html --group-list groups.txt --export-html-out ./exports
```

## How downloading works

Work is split into bounded ranges. Each worker owns one persistent NNTP connection, negotiates server
capabilities, optionally enables `COMPRESS DEFLATE`, and repeatedly claims the next range. In
`--headers-only` mode the client prefers standards-based `OVER` and falls back to legacy `XOVER`; the
default range is 500 article numbers, so 16 workers can keep 16 range requests in flight. Set
`--batch-size 1` when you specifically need one request per worker at a time, or lower the value when a
provider responds poorly to large ranges. The client never assumes that every article number exists: a
range may return fewer rows than its numeric width.

Network work and SQL work are deliberately separated by the worker mutex. Workers continue fetching
while one worker performs the serialized database write, and writes are grouped in transactions. A
transaction is committed every 1,000 stored rows and again when the group finishes, reducing commit
overhead while preserving progress if the process is interrupted. Neither header mode downloads article
bodies. The queue expands one bounded window at a time, so groups spanning billions of article numbers
do not require a queue entry for every article. Connections have a 10-second connect timeout and a
15-second I/O timeout. Missing or expired articles are counted separately; failed requests or database
writes make the exit code 30.

Provider presets use the documented NNTP endpoints: Easynews uses `news.easynews.com`, implicit TLS on
port 563, and clamps the worker count to 60; Giganews uses `news.giganews.com`, implicit TLS on port 563,
and clamps the worker count to 20 (the account may allow only 10). Use `--port 443` when a provider or
network path performs better there. Explicit `--host`, `--port`, `--ssl`, and `--starttls` settings take
precedence over a preset. `--compress` is standards-based NNTP DEFLATE, enabled only when the server
advertises it; neither provider documents a separate gzip-header command. Compression reduces transferred
header bytes but does not make the provider generate article metadata faster.

## Known issues and limits

- **Starting point.** Without `--limit`, `--articles`, `--since` or `--resume`, a group is read from its
  oldest article number upward. On large binary groups the oldest articles have usually expired, so the
  early part of the run is almost entirely "missing". Use `--since`, `--limit` or `--resume`.
- **`--since` accuracy.** The start is found by binary search on article dates, which assumes dates rise
  roughly with article numbers; a few mis-dated posts can shift it slightly. It needs the server's XOVER,
  and an article that cannot be read during the search counts as older than your date.
- **Sparse numbering.** Some servers number articles sparsely, so a group's stored article count (and the
  `--list-groups` estimate) can be much larger than the number of real articles.
- **Very large viewer loads.** Isotope retains the selected group's headers in memory, so loading a huge group
  can take time and substantial memory even though rows and progress appear while reading. MySQL progress uses
  the stored `groups.article_count` as an estimate; it avoids a potentially expensive pre-count and may not
  exactly match the number of article rows.
- **Text encoding.** Non-UTF-8 header bytes are converted assuming Windows-1252.
- **Plain-text passwords** in the config file and in the database's `<database>_settings` table.
- **PostgreSQL** is the least exercised backend, and `--init-db` cannot create a PostgreSQL database.
- **Early exits.** `--write-conf` and `--save-config` (without `--save-config-db`) exit before
  contacting any server or database.
- **Partial yEnc files.** isotope-viewer can save verified available parts when article headers or server
  parts are missing. It writes the original filename and declared size, with missing ranges zero-filled for
  PAR2/PAR3 repair. Ambiguous parts, corrupt data and cancelled downloads are not published.
- **isotope-viewer.** Loads one group's articles at a time (choosing "All groups" loads everything into
  memory); the spam filter is a heuristic and can hide wanted posts; thread nesting uses only the `References`
  header and only in Text articles mode; filtered-out parents cause replies to appear as visible roots; only the first image of
  an article is shown and uuencoded attachments are not decoded; images in file downloads are recognised by
  the file name in the subject; a download will not overwrite an existing file.
- **Posting.** Replies only: no new threads, cancels or attachments; the server assigns the Message-ID and
  Date; whether posting is allowed depends on your server and account.
- **hydrogen-group-viewer.** Does not remember connection strings between runs.
- **Icons.** The Windows icon resource and the Linux/BSD desktop integration have not been run on those systems; a
  Dock/taskbar icon also depends on the desktop honouring the `.desktop` file or window icon.
- **Xcode project.** The Xcode project builds `nntp2sql` and `isotope-viewer` only; use Autotools for
  `hydrogen-group-viewer`.

## Tests

Local integration tests that need no external NNTP account:
```sh
python3 tests/test_threaded_download.py /path/to/built/nntp2sql
gcc -DHAVE_CONFIG_H -I. -Isrc $(pkg-config --cflags glib-2.0 gio-2.0 mysqlclient libpq) \
    tests/viewer_driver.c -o /tmp/nntp2sql-viewer-driver \
    $(pkg-config --libs glib-2.0 gio-2.0 mysqlclient libpq) -lsqlite3 -lz -lssl -lcrypto
python3 tests/test_viewer_download.py /path/to/viewer_driver
```
The first suite also checks the CLI version output; both viewer executables support `--version` and `--help`.

## Source layout

`main.c` (the CLI), `src/export_html.c` (HTML export), `src/db_postgres.c` (PostgreSQL adapter),
`gui/viewer.c` (isotope-viewer), `gui/icon.h` (application icon), `icons/` (icon artwork, `.desktop` files, Windows resource), `gui/article.h` (article parsing, replies and posting), `gui/group_viewer.c` (hydrogen-group-viewer), `gui/catalog.h`
(database connection, detection and loading shared by the viewers), `gui/transfer.h` and `gui/yenc.h`
(downloading and yEnc decoding), `man/` (manual pages), `configure.ac` and `Makefile.am`.

Cherry Soda Research and Software
