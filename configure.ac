# Copyright (C) 2020-2026 Fredrik Öhrström
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.
#

AC_PREREQ([2.69])
AC_INIT(wmbusmeters, wmbusmeters, oehrstroem@gmail.com,,https://github.com/wmbusmeters/wmbusmeters)

AC_CONFIG_AUX_DIR([autoconf])
AC_CANONICAL_BUILD
AC_CANONICAL_HOST

m4_include([autoconf/pkg.m4])

PKG_PREREQ(0.29)
PKG_PROG_PKG_CONFIG

SRC_ROOT="$(pwd -L)"

CONF_NAME="${host_cpu}-${host_vendor}-${host_os}"
BUILD_ROOT="$SRC_ROOT/build"
OUTPUT_ROOT="$SRC_ROOT/build/${CONF_NAME}"

mkdir -p "$OUTPUT_ROOT"

AC_LANG_PUSH([C++])

# AC_PROG_CXX sets CXXFLAGS to "-g -O2" if empty, but the optimization level
# belongs to the build type (release/debug/asan), so keep only what the user gave.
USER_CXXFLAGS="$CXXFLAGS"
AC_PROG_CXX
CXXFLAGS="$USER_CXXFLAGS"

AC_MSG_CHECKING([whether CXX is Clang])
if $CXX --version 2>/dev/null | grep -qi clang; then
    is_clangxx=yes
else
    is_clangxx=no
fi
AC_MSG_RESULT([$is_clangxx])

# Fil-C (fil++) is a memory safe clang. Everything linked into the binary must
# also be compiled with Fil-C, so the libraries are looked up in the Fil-C
# prefix (eg /opt/fil/lib/pkgconfig) instead of the system ones.
AC_MSG_CHECKING([whether CXX is Fil-C])
if $CXX --version 2>/dev/null | grep -q 'Fil-C'; then
    is_filc=yes
    CXX_PATH="$(command -v $CXX)"
    FILC_PREFIX="$(cd "$(dirname "$CXX_PATH")/.." && pwd)"
    if test "x$PKG_CONFIG_LIBDIR" = "x"; then
        PKG_CONFIG_LIBDIR="$FILC_PREFIX/lib/pkgconfig"
        export PKG_CONFIG_LIBDIR
    fi
    AC_MSG_RESULT([yes, using libraries from $PKG_CONFIG_LIBDIR])
else
    is_filc=no
    AC_MSG_RESULT([no])
fi

if test "x$GXX" = "xyes" && test "x$is_clangxx" = "xno"; then
    CXXFLAGS="$CXXFLAGS -fdump-tree-optimized"
fi

AC_CHECK_TOOL([STRIP], [strip], [true])

# On 32 bit systems (eg Debian i386) time_t can still be 32 bit, which cannot
# represent dates after 2038 (meters send dates like 2127-01-01). glibc 2.34+
# switches to a 64 bit time_t with _TIME_BITS=64, which requires _FILE_OFFSET_BITS=64.
AC_CHECK_SIZEOF([time_t], [], [#include <time.h>])
if test "x$ac_cv_sizeof_time_t" = "x4"; then
    AC_MSG_CHECKING([whether _TIME_BITS=64 gives a 64 bit time_t])
    SAVED_CXXFLAGS="$CXXFLAGS"
    CXXFLAGS="$CXXFLAGS -D_FILE_OFFSET_BITS=64 -D_TIME_BITS=64"
    AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[#include <time.h>]],
                                       [[static_assert(sizeof(time_t) == 8, "time_t");]])],
                      [AC_MSG_RESULT([yes])],
                      [AC_MSG_RESULT([no, dates after 2038 will be wrong])
                       CXXFLAGS="$SAVED_CXXFLAGS"])
fi

# librtlsdr and libusb are required, except for Fil-C where they are only used
# if a Fil-C build of them exists. Use --without-rtlsdr/--without-libusb to skip them.
if test "x$is_filc" = "xyes"; then
    LIB_DEFAULT=check
else
    LIB_DEFAULT=yes
fi

AC_ARG_WITH([rtlsdr],
  [AS_HELP_STRING([--without-rtlsdr], [build without librtlsdr, rtlsdr dongles cannot be detected])],
  [], [with_rtlsdr=$LIB_DEFAULT])

HAVE_RTLSDR=no
if test "x$with_rtlsdr" = "xyes"; then
    PKG_CHECK_MODULES([LIBRTLSDR], [librtlsdr >= 0.6])
    HAVE_RTLSDR=yes
elif test "x$with_rtlsdr" = "xcheck"; then
    PKG_CHECK_MODULES([LIBRTLSDR], [librtlsdr >= 0.6], [HAVE_RTLSDR=yes],
                      [AC_MSG_WARN([librtlsdr not found, building without rtlsdr support])])
fi
if test "x$HAVE_RTLSDR" = "xyes"; then
    LIBRTLSDR_CFLAGS="$LIBRTLSDR_CFLAGS -DHAVE_RTLSDR"
else
    LIBRTLSDR_CFLAGS=""
    LIBRTLSDR_LIBS=""
fi
AC_SUBST(LIBRTLSDR_CFLAGS)
AC_SUBST(LIBRTLSDR_LIBS)

AC_ARG_WITH([libusb],
  [AS_HELP_STRING([--without-libusb], [do not link with libusb])],
  [], [with_libusb=$LIB_DEFAULT])

HAVE_LIBUSB=no
if test "x$with_libusb" = "xyes"; then
    PKG_CHECK_MODULES([LIBUSB], [libusb-1.0 >= 1.0])
    HAVE_LIBUSB=yes
elif test "x$with_libusb" = "xcheck"; then
    PKG_CHECK_MODULES([LIBUSB], [libusb-1.0 >= 1.0], [HAVE_LIBUSB=yes],
                      [AC_MSG_WARN([libusb not found, building without libusb])])
fi
if test "x$HAVE_LIBUSB" != "xyes"; then
    LIBUSB_CFLAGS=""
    LIBUSB_LIBS=""
fi
AC_SUBST(LIBUSB_CFLAGS)
AC_SUBST(LIBUSB_LIBS)

# The build types: make release (the default), make debug (gcov coverage) and
# make asan (AddressSanitizer and UndefinedBehaviorSanitizer). Fil-C is memory
# safe by itself and supports neither the sanitizers nor gcov.
CXXFLAGS_release="-O2 -g"
LDFLAGS_release=""
if test "x$is_filc" = "xyes"; then
    CXXFLAGS_debug="-O0 -g"
    LDFLAGS_debug=""
    ENABLE_ASAN=no
else
    CXXFLAGS_debug="-O0 -ggdb -fprofile-arcs -ftest-coverage"
    LDFLAGS_debug="--coverage"
    ENABLE_ASAN=yes
fi
CXXFLAGS_asan="-O0 -ggdb -fsanitize=address,undefined -fno-omit-frame-pointer"
LDFLAGS_asan="-fsanitize=address,undefined"

if test "x$is_clangxx" = "xyes"; then
    GCOV="llvm-cov gcov"
else
    GCOV="gcov"
fi

AC_SUBST(CXX)
AC_SUBST(STRIP)
AC_SUBST(GCOV)
AC_SUBST(ENABLE_ASAN)
AC_SUBST(HAVE_RTLSDR)
AC_SUBST(HAVE_LIBUSB)
AC_SUBST(CXXFLAGS_release)
AC_SUBST(CXXFLAGS_debug)
AC_SUBST(CXXFLAGS_asan)
AC_SUBST(LDFLAGS_release)
AC_SUBST(LDFLAGS_debug)
AC_SUBST(LDFLAGS_asan)

AC_SUBST(CONF_NAME)

AC_SUBST(CFLAGS)
AC_SUBST(CXXFLAGS)
AC_SUBST(LDFLAGS)
AC_CONFIG_FILES([$OUTPUT_ROOT/spec.gmk:$SRC_ROOT/autoconf/spec.gmk.in])

# Make sure config.status ends up in the build directory instead of the src root.
CONFIG_STATUS="$OUTPUT_ROOT/config.status"
# Write out spec.gmk and build/Makefile
AC_OUTPUT

echo "configured: $OUTPUT_ROOT"
echo "compiler:   $CXX ($($CXX --version | head -1))"
echo "rtlsdr:     $HAVE_RTLSDR"
echo "libusb:     $HAVE_LIBUSB"
echo "asan:       $ENABLE_ASAN"
