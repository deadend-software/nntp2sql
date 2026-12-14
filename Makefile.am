SUBDIRS = bin .

# Linux / BSD: icon theme files and desktop entries (also installed elsewhere; harmless and used by packagers).
if BUILD_VIEWER
icon16dir = $(datadir)/icons/hicolor/16x16/apps
icon22dir = $(datadir)/icons/hicolor/22x22/apps
icon24dir = $(datadir)/icons/hicolor/24x24/apps
icon32dir = $(datadir)/icons/hicolor/32x32/apps
icon48dir = $(datadir)/icons/hicolor/48x48/apps
icon64dir = $(datadir)/icons/hicolor/64x64/apps
icon128dir = $(datadir)/icons/hicolor/128x128/apps
icon256dir = $(datadir)/icons/hicolor/256x256/apps
icon512dir = $(datadir)/icons/hicolor/512x512/apps
iconsvgdir = $(datadir)/icons/hicolor/scalable/apps
dist_icon16_DATA = icons/hicolor/16x16/apps/isotope-viewer.png icons/hicolor/16x16/apps/hydrogen-group-viewer.png
dist_icon22_DATA = icons/hicolor/22x22/apps/isotope-viewer.png icons/hicolor/22x22/apps/hydrogen-group-viewer.png
dist_icon24_DATA = icons/hicolor/24x24/apps/isotope-viewer.png icons/hicolor/24x24/apps/hydrogen-group-viewer.png
dist_icon32_DATA = icons/hicolor/32x32/apps/isotope-viewer.png icons/hicolor/32x32/apps/hydrogen-group-viewer.png
dist_icon48_DATA = icons/hicolor/48x48/apps/isotope-viewer.png icons/hicolor/48x48/apps/hydrogen-group-viewer.png
dist_icon64_DATA = icons/hicolor/64x64/apps/isotope-viewer.png icons/hicolor/64x64/apps/hydrogen-group-viewer.png
dist_icon128_DATA = icons/hicolor/128x128/apps/isotope-viewer.png icons/hicolor/128x128/apps/hydrogen-group-viewer.png
dist_icon256_DATA = icons/hicolor/256x256/apps/isotope-viewer.png icons/hicolor/256x256/apps/hydrogen-group-viewer.png
dist_icon512_DATA = icons/hicolor/512x512/apps/isotope-viewer.png icons/hicolor/512x512/apps/hydrogen-group-viewer.png
dist_iconsvg_DATA = icons/hicolor/scalable/apps/isotope-viewer.svg icons/hicolor/scalable/apps/hydrogen-group-viewer.svg
desktopdir = $(datadir)/applications
dist_desktop_DATA = icons/isotope-viewer.desktop icons/hydrogen-group-viewer.desktop
# .icns (macOS app bundles) and .ico (Windows) for packagers.
dist_pkgdata_DATA = icons/isotope-viewer.icns icons/isotope-viewer.ico icons/hydrogen-group-viewer.icns icons/hydrogen-group-viewer.ico
install-data-hook:
	-@if test -z "$(DESTDIR)"; then gtk4-update-icon-cache -q -t -f $(datadir)/icons/hicolor 2>/dev/null || gtk-update-icon-cache -q -t -f $(datadir)/icons/hicolor 2>/dev/null || true; fi
endif

man_MANS = man/nntp2sql.1
if BUILD_VIEWER
man_MANS += man/isotope-viewer.1 man/hydrogen-group-viewer.1
endif
if BUILD_TETRA
man_MANS += man/tetra.1
endif
EXTRA_DIST = \
	README README.md configure.ac bin/Makefile.am main.c tetra.c \
	man/nntp2sql.1 man/tetra.1 man/isotope-viewer.1 man/hydrogen-group-viewer.1 \
	src/export_html.c src/export_html.h src/progress.c src/progress.h src/db.h \
	src/downloader/bootstrap.inc src/downloader/database.inc src/downloader/articles.inc \
	src/downloader/work_queue.inc src/downloader/progress_helpers.inc src/downloader/workers.inc \
	src/downloader/settings.inc src/downloader/date_search.inc src/downloader/cli_support.inc \
	src/downloader/main.inc src/downloader/main_options.inc src/downloader/main_setup.inc \
	src/downloader/main_download.inc \
	src/tetra/profile.inc src/tetra/interface.inc src/tetra/backend.inc src/tetra/application.inc \
	gui/viewer.c gui/viewer_parts/core.inc gui/viewer_parts/catalog.inc gui/viewer_parts/loading.inc \
	gui/viewer_parts/article_windows.inc gui/viewer_parts/download_manager.inc \
	gui/viewer_parts/article_reader.inc gui/viewer_parts/application.inc \
	gui/group_viewer.c gui/catalog.h gui/transfer.h gui/yenc.h gui/article.h gui/icon.h \
	icons/make-icons.sh icons/isotope-viewer.rc icons/hydrogen-group-viewer.rc \
	icons/isotope-viewer.plist icons/hydrogen-group-viewer.plist
