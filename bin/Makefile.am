bin_PROGRAMS = nntp2sql
if BUILD_VIEWER
bin_PROGRAMS += isotope-viewer hydrogen-group-viewer
endif
if BUILD_TETRA
bin_PROGRAMS += tetra
endif

AM_CPPFLAGS = -I$(top_builddir) -I$(top_srcdir) -I$(top_srcdir)/src

# Local include shims keep Automake's objects beside the executables.
nntp2sql_SOURCES = nntp2sql.c export_html.c progress.c
nntp2sql_LDADD = @OPENSSL_LIBS@ @ZLIB_LIBS@ @SQLITE3_LIBS@ @MYSQL_LIBS@ @PQ_LIBS@
nntp2sql_CFLAGS = @OPENSSL_CFLAGS@ @ZLIB_CFLAGS@ @SQLITE3_CFLAGS@ @MYSQL_CFLAGS@
nntp2sql_LDFLAGS = @STATIC_LDFLAGS@

if BUILD_TETRA
tetra_SOURCES = tetra.c
tetra_CFLAGS = @TETRA_NCURSES_CFLAGS@
tetra_LDADD = @TETRA_NCURSES_LIBS@
tetra_LDFLAGS = @STATIC_LDFLAGS@
endif

isotope_viewer_SOURCES = isotope_viewer.c
isotope_viewer_LDADD = @SQLITE3_LIBS@ @GTK_LIBS@ @MYSQL_LIBS@ @PQ_LIBS@ -lz $(ISOTOPE_ICON_OBJ)
isotope_viewer_LDFLAGS = $(GUI_EXTRA_LINK) @STATIC_LDFLAGS@
isotope_viewer_CFLAGS = @SQLITE3_CFLAGS@ @GTK_CFLAGS@ @MYSQL_CFLAGS@ -DICON_INSTALL_DIR='"$(datadir)/icons"'

hydrogen_group_viewer_SOURCES = hydrogen_group_viewer.c
hydrogen_group_viewer_LDADD = @SQLITE3_LIBS@ @GTK_LIBS@ @MYSQL_LIBS@ @PQ_LIBS@ $(HYDROGEN_ICON_OBJ)
hydrogen_group_viewer_LDFLAGS = $(GUI_EXTRA_LINK) @STATIC_LDFLAGS@
hydrogen_group_viewer_CFLAGS = @SQLITE3_CFLAGS@ @GTK_CFLAGS@ @MYSQL_CFLAGS@ -DICON_INSTALL_DIR='"$(datadir)/icons"'

GUI_EXTRA_LINK =
ISOTOPE_ICON_OBJ =
HYDROGEN_ICON_OBJ =
if HOST_DARWIN
GUI_EXTRA_LINK += -framework AppKit -lobjc
endif
if HOST_WINDOWS
ISOTOPE_ICON_OBJ += isotope-viewer_rc.o
HYDROGEN_ICON_OBJ += hydrogen-group-viewer_rc.o
isotope-viewer_rc.o: $(top_srcdir)/icons/isotope-viewer.rc $(top_srcdir)/icons/isotope-viewer.ico
	$(WINDRES) -I $(top_srcdir)/icons $(top_srcdir)/icons/isotope-viewer.rc -o $@
hydrogen-group-viewer_rc.o: $(top_srcdir)/icons/hydrogen-group-viewer.rc $(top_srcdir)/icons/hydrogen-group-viewer.ico
	$(WINDRES) -I $(top_srcdir)/icons $(top_srcdir)/icons/hydrogen-group-viewer.rc -o $@
CLEANFILES = isotope-viewer_rc.o hydrogen-group-viewer_rc.o
endif

if MACOS_BUNDLES
all-local: isotope-viewer.app hydrogen-group-viewer.app

isotope-viewer.app: isotope-viewer $(top_srcdir)/icons/isotope-viewer.plist $(top_srcdir)/icons/isotope-viewer.icns
	$(AM_V_GEN)rm -rf "$@"
	$(AM_V_at)$(MKDIR_P) "$@/Contents/MacOS" "$@/Contents/Resources"
	$(AM_V_at)$(INSTALL_PROGRAM) isotope-viewer "$@/Contents/MacOS/isotope-viewer"
	$(AM_V_at)$(INSTALL_DATA) $(top_srcdir)/icons/isotope-viewer.plist "$@/Contents/Info.plist"
	$(AM_V_at)$(INSTALL_DATA) $(top_srcdir)/icons/isotope-viewer.icns "$@/Contents/Resources/isotope-viewer.icns"

hydrogen-group-viewer.app: hydrogen-group-viewer $(top_srcdir)/icons/hydrogen-group-viewer.plist $(top_srcdir)/icons/hydrogen-group-viewer.icns
	$(AM_V_GEN)rm -rf "$@"
	$(AM_V_at)$(MKDIR_P) "$@/Contents/MacOS" "$@/Contents/Resources"
	$(AM_V_at)$(INSTALL_PROGRAM) hydrogen-group-viewer "$@/Contents/MacOS/hydrogen-group-viewer"
	$(AM_V_at)$(INSTALL_DATA) $(top_srcdir)/icons/hydrogen-group-viewer.plist "$@/Contents/Info.plist"
	$(AM_V_at)$(INSTALL_DATA) $(top_srcdir)/icons/hydrogen-group-viewer.icns "$@/Contents/Resources/hydrogen-group-viewer.icns"

clean-local:
	-$(am__rm_rf) isotope-viewer.app hydrogen-group-viewer.app

install-exec-local: all-local
	$(MKDIR_P) "$(DESTDIR)$(prefix)/Applications"
	cp -R isotope-viewer.app "$(DESTDIR)$(prefix)/Applications/"
	cp -R hydrogen-group-viewer.app "$(DESTDIR)$(prefix)/Applications/"

uninstall-local:
	-$(am__rm_rf) "$(DESTDIR)$(prefix)/Applications/isotope-viewer.app" "$(DESTDIR)$(prefix)/Applications/hydrogen-group-viewer.app"
endif
