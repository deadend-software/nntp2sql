AC_PREREQ([2.69])
AC_INIT([nntp2sql],[0.78beta],[support@example.com])
AC_CANONICAL_HOST
AC_CONFIG_AUX_DIR([build-aux])
AM_INIT_AUTOMAKE([foreign subdir-objects])
AC_CONFIG_SRCDIR([src/export_html.c])
AC_CONFIG_HEADERS([config.h])

# Programs
AC_PROG_CC
AC_PROG_INSTALL
PKG_PROG_PKG_CONFIG
# Option to build viewer
AC_ARG_ENABLE([viewer], AS_HELP_STRING([--enable-viewer],[Build GTK viewer (isotope-viewer)]), [], [enable_viewer=yes])
AM_CONDITIONAL([BUILD_VIEWER],[test "x$enable_viewer" = "xyes"])
AC_ARG_ENABLE([macos-bundles],
  AS_HELP_STRING([--enable-macos-bundles],[Build isotope-viewer and hydrogen-group-viewer as macOS .app bundles]),
  [], [enable_macos_bundles=no])
AS_IF([test "x$enable_macos_bundles" = "xyes"], [enable_viewer=yes])
AC_ARG_ENABLE([tetra], AS_HELP_STRING([--disable-tetra],[Do not build the ncurses frontend]), [], [enable_tetra=yes])
AC_ARG_ENABLE([static],
  AS_HELP_STRING([--enable-static],[Link executables statically (requires static dependency libraries)]),
  [], [enable_static=no])
STATIC_LDFLAGS=
AS_IF([test "x$enable_static" = "xyes"], [STATIC_LDFLAGS="-static"])
AC_SUBST([STATIC_LDFLAGS])

# Platform-specific icon support: the macOS Dock icon needs AppKit, a Windows .exe gets its icon from a resource.
case "$host_os" in
  darwin*) host_darwin=yes ;;
  mingw*|cygwin*|msys*) host_windows=yes ;;
esac
AM_CONDITIONAL([HOST_DARWIN],[test "x$host_darwin" = "xyes"])
AM_CONDITIONAL([HOST_WINDOWS],[test "x$host_windows" = "xyes"])
AS_IF([test "x$enable_macos_bundles" = "xyes" && test "x$host_darwin" != "xyes"], [
  AC_MSG_ERROR([--enable-macos-bundles is only supported when building for macOS])
])
AM_CONDITIONAL([MACOS_BUNDLES],[test "x$enable_macos_bundles" = "xyes"])
if test "x$host_windows" = "xyes"; then
  AC_CHECK_TOOL([WINDRES],[windres])
  if test "x$enable_tetra" = "xyes"; then
    AC_MSG_WARN([Tetra requires POSIX process APIs and will not be built for Windows])
    enable_tetra=no
  fi
fi

TETRA_NCURSES_LIBS=
if test "x$enable_tetra" = "xyes"; then
  PKG_CHECK_MODULES([TETRA_NCURSES],[ncursesw],[],[
    PKG_CHECK_MODULES([TETRA_NCURSES],[ncurses],[],[
      AC_MSG_ERROR([ncurses development files are required for Tetra; install ncurses-devel or use --disable-tetra])
    ])
  ])
fi
AC_SUBST([TETRA_NCURSES_LIBS])
AM_CONDITIONAL([BUILD_TETRA],[test "x$enable_tetra" = "xyes"])

# Default CFLAGS if not set
if test -z "$CFLAGS"; then
  CFLAGS="-O2 -Wall -Wextra -std=c99"
fi

# Auto-detect Homebrew prefix on macOS so headers like <mysql/mysql.h> are found
if test -d "/opt/homebrew/include"; then
  CPPFLAGS="$CPPFLAGS -I/opt/homebrew/include -I/opt/homebrew/opt/mysql/include"
  LDFLAGS="$LDFLAGS -L/opt/homebrew/lib -L/opt/homebrew/opt/mysql/lib"
fi

# Libraries (pkg-config)
PKG_CHECK_MODULES([OPENSSL],[openssl],[HAVE_OPENSSL=yes],[HAVE_OPENSSL=no])
PKG_CHECK_MODULES([ZLIB],[zlib],[HAVE_ZLIB=yes],[AC_MSG_ERROR([zlib is required for NNTP compression support])])
PKG_CHECK_MODULES([SQLITE3],[sqlite3],[HAVE_SQLITE3=yes],[HAVE_SQLITE3=no])
PKG_CHECK_MODULES([MYSQL],[mysqlclient],[HAVE_MYSQL=yes],[HAVE_MYSQL=no])
PKG_CHECK_MODULES([GTK],[gtk4],[HAVE_GTK=yes],[HAVE_GTK=no])

# Request transitive dependency flags when statically linking.
AS_IF([test "x$enable_static" = "xyes"], [
  AS_IF([test "x$HAVE_OPENSSL" = "xyes"], [
    OPENSSL_LIBS=`$PKG_CONFIG --static --libs openssl` ||
      AC_MSG_ERROR([pkg-config could not provide static OpenSSL libraries])
  ])
  ZLIB_LIBS=`$PKG_CONFIG --static --libs zlib` ||
    AC_MSG_ERROR([pkg-config could not provide static zlib libraries])
  AS_IF([test "x$HAVE_SQLITE3" = "xyes"], [
    SQLITE3_LIBS=`$PKG_CONFIG --static --libs sqlite3` ||
      AC_MSG_ERROR([pkg-config could not provide static SQLite libraries])
  ])
  AS_IF([test "x$HAVE_MYSQL" = "xyes"], [
    MYSQL_LIBS=`$PKG_CONFIG --static --libs mysqlclient` ||
      AC_MSG_ERROR([pkg-config could not provide static MySQL client libraries])
  ])
  AS_IF([test "x$HAVE_GTK" = "xyes"], [
    GTK_LIBS=`$PKG_CONFIG --static --libs gtk4` ||
      AC_MSG_ERROR([pkg-config could not provide static GTK4 libraries])
  ])
])

# Optional PostgreSQL
AC_ARG_WITH([postgres], AS_HELP_STRING([--with-postgres],[Enable PostgreSQL via libpq]),[],[with_postgres=yes])
AS_IF([test "x$with_postgres" = "xyes"], [
  AC_CHECK_LIB([pq],[PQconnectdb],[HAVE_PQ=yes],[HAVE_PQ=no])
  AS_IF([test "x$HAVE_PQ" = "xyes"], [
    AC_DEFINE([HAVE_PQ],[1],[Define if libpq (PostgreSQL) is available])
    AC_SUBST([PQ_LIBS],["-lpq"])
  ], [
    AC_SUBST([PQ_LIBS],[""])
  ])
], [
  AC_SUBST([PQ_LIBS],[""])
])
AS_IF([test "x$enable_static" = "xyes" && test "x$HAVE_PQ" = "xyes"], [
  $PKG_CONFIG --exists libpq ||
    AC_MSG_ERROR([--enable-static with PostgreSQL requires libpq pkg-config metadata])
  PQ_LIBS=`$PKG_CONFIG --static --libs libpq` ||
    AC_MSG_ERROR([pkg-config could not provide static PostgreSQL libraries])
])

# Conditionals
AM_CONDITIONAL([WITH_OPENSSL],[test "$HAVE_OPENSSL" = "yes"])
AM_CONDITIONAL([WITH_ZLIB],[test "$HAVE_ZLIB" = "yes"])
AM_CONDITIONAL([WITH_SQLITE3],[test "$HAVE_SQLITE3" = "yes"])
AM_CONDITIONAL([WITH_MYSQL],[test "$HAVE_MYSQL" = "yes"])
AM_CONDITIONAL([WITH_GTK],[test "$HAVE_GTK" = "yes"])

# Outputs
AC_CONFIG_FILES([Makefile bin/Makefile])
AC_OUTPUT
