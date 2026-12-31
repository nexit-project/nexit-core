#!/bin/sh
# Cross-compiles the nexit kernel on Linux. Usually run through CMake, see
# CMakeLists.txt. The settings are environment variables, with the defaults below.
#
# The submodules are never changed: the committed FreeBSD sources are copied to
# BUILD_DIR/src, and the patches and the configuration are added there.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
freebsd=$repo/kernel/freebsd-src
patches=$repo/kernel/patches
configs=$repo/kernel/config

: "${KERNCONF:=NEXIT}" "${TARGET:=amd64}" "${TARGET_ARCH:=amd64}"
: "${LLVM:=21}" "${LLVM_BIN:=/usr/lib/llvm-$LLVM/bin}"
: "${BUILD_DIR:=$HOME/nexit-build}" "${JOBS:=$(nproc)}" "${MODULES:=0}"

src=$BUILD_DIR/src
obj=$BUILD_DIR/obj
stamp=$BUILD_DIR/src.stamp
marker=$BUILD_DIR/.nexit-build
kernobj=$obj$src/$TARGET.$TARGET_ARCH/sys/$KERNCONF

say() { printf '==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# The patch names in series, in order.
series() { sed -e 's/[[:space:]]*#.*//' -e '/^[[:space:]]*$/d' "$patches/series"; }

deps() {
	command -v apt-get >/dev/null ||
		die "only apt is supported here; install clang, lld and llvm $LLVM, the libarchive and OpenSSL headers, a C/C++ compiler, flex, m4, python3, git and patch"
	sudo apt-get update
	[ -n "$(apt-cache madison "clang-$LLVM")" ] ||
		die "this system has no package clang-$LLVM; add the repository from https://apt.llvm.org first"
	sudo apt-get install -y --no-install-recommends \
		build-essential cmake ninja-build git patch python3 bmake flex m4 libarchive-dev libssl-dev \
		"clang-$LLVM" "lld-$LLVM" "llvm-$LLVM"
}

# What preparing the sources needs.
check_sources() {
	[ "$(uname -s)" = Linux ] || die "this builds on Linux; on Windows use WSL 2"
	for tool in git patch tar sha256sum; do
		command -v "$tool" >/dev/null || die "$tool is missing; run: sh build/kernel.sh deps"
	done
	[ -f "$freebsd/Makefile.inc1" ] ||
		die "kernel/freebsd-src is empty; run: git submodule update --init kernel/freebsd-src"
	[ -f "$configs/$KERNCONF" ] || die "there is no kernel/config/$KERNCONF"
	for p in $(series); do
		[ -f "$patches/$p" ] || die "kernel/patches/series names $p, which is not there"
	done

	case $BUILD_DIR in
	*[[:space:]]*) die "BUILD_DIR must not contain spaces: $BUILD_DIR" ;;
	/*) ;;
	*) die "BUILD_DIR must be an absolute path: $BUILD_DIR" ;;
	esac
	# Never take over, and later delete from, a directory with other things in it.
	if [ -d "$BUILD_DIR" ] && [ ! -e "$marker" ] && [ -n "$(ls -A "$BUILD_DIR")" ]; then
		die "$BUILD_DIR is not empty and was not made by this script"
	fi
	mkdir -p "$BUILD_DIR"
	: >"$marker"
	# Windows drives in WSL do not tell File.h from file.h.
	: >"$BUILD_DIR/.case"
	if [ -e "$BUILD_DIR/.CASE" ]; then
		rm -f "$BUILD_DIR/.case"
		die "$BUILD_DIR does not distinguish upper and lower case; choose a BUILD_DIR on a Linux file system"
	fi
	rm -f "$BUILD_DIR/.case"
}

# What compiling needs as well.
check_tools() {
	for tool in python3 cc c++ cpp lex m4; do
		command -v "$tool" >/dev/null || die "$tool is missing; run: sh build/kernel.sh deps"
	done
	for tool in clang clang++ clang-cpp ld.lld; do
		[ -x "$LLVM_BIN/$tool" ] || die "$LLVM_BIN/$tool is missing; run: sh build/kernel.sh deps"
	done
	printf '#include <archive.h>\n' | cc -E - >/dev/null 2>&1 ||
		die "the libarchive headers are missing; run: sh build/kernel.sh deps"
	printf '#include <openssl/ssl.h>\n' | cc -E - >/dev/null 2>&1 ||
		die "the OpenSSL headers are missing; run: sh build/kernel.sh deps"
}

prepare() {
	check_sources
	commit=$(git -C "$freebsd" rev-parse HEAD) || die "cannot read kernel/freebsd-src"

	# Copied again only when the commit or a patch changes.
	want=$({ echo "$commit"; for p in $(series); do echo "$p"; cat "$patches/$p"; done; } |
		sha256sum | cut -d' ' -f1)
	if [ "$(cat "$stamp" 2>/dev/null || :)" != "$want" ]; then
		say "Copying FreeBSD $commit to $src"
		rm -rf "$src" "$stamp"
		mkdir -p "$src"
		git -C "$freebsd" archive --format=tar -o "$BUILD_DIR/src.tar" "$commit"
		tar -xf "$BUILD_DIR/src.tar" -C "$src"
		rm -f "$BUILD_DIR/src.tar"
		for p in $(series); do
			say "Patch $p"
			patch -d "$src" -p1 --forward --fuzz=0 --silent <"$patches/$p" ||
				die "$p does not apply"
		done
		echo "$want" >"$stamp"
	fi

	# All of them, since one configuration can include another. Unchanged files
	# keep their time, so that they do not cause a rebuild.
	for c in "$configs"/*; do
		to=$src/sys/$TARGET/conf/${c##*/}
		cmp -s "$c" "$to" || cp "$c" "$to"
	done
	say "Sources are ready in $src"
}

# FreeBSD's make, started by its own wrapper for other systems.
fbsd_make() {
	mkdir -p "$obj"
	(
		# Settings of a GNU make that runs this would confuse FreeBSD's make.
		unset MAKEFLAGS MFLAGS MAKELEVEL MAKEOVERRIDES GNUMAKEFLAGS KERNCONF LLVM MODULES CC CXX CPP LD CFLAGS CXXFLAGS CPPFLAGS LDFLAGS
		cd "$src"
		MAKEOBJDIRPREFIX=$obj ./tools/build/make.py --no-clean \
			--cross-bindir="$LLVM_BIN" \
			TARGET="$TARGET" TARGET_ARCH="$TARGET_ARCH" -j"$JOBS" "$@"
	)
}

toolchain() {
	check_tools
	prepare
	done_stamp=$obj/toolchain.$TARGET.$TARGET_ARCH
	want="$(cat "$stamp") $LLVM_BIN"
	if [ "$(cat "$done_stamp" 2>/dev/null || :)" != "$want" ]; then
		say "Building the FreeBSD build tools"
		fbsd_make kernel-toolchain
		echo "$want" >"$done_stamp"
	fi
}

kernel() {
	toolchain
	say "Building the kernel $KERNCONF"
	if [ "$MODULES" = 1 ]; then
		fbsd_make buildkernel KERNCONF="$KERNCONF"
	else
		fbsd_make buildkernel KERNCONF="$KERNCONF" NO_MODULES=yes
	fi
	[ -f "$kernobj/kernel" ] || die "the build ended, but $kernobj/kernel is not there"
	say "Done: $kernobj/kernel"
}

clean() {
	[ -e "$marker" ] || die "$BUILD_DIR was not made by this script"
	rm -rf "$kernobj"
	say "Deleted $kernobj"
}

distclean() {
	[ -e "$marker" ] || die "$BUILD_DIR was not made by this script"
	rm -rf "$src" "$obj" "$stamp" "$BUILD_DIR/src.tar" "$marker"
	rmdir "$BUILD_DIR" 2>/dev/null || :
	say "Deleted the build in $BUILD_DIR"
}

case ${1:-} in
check) check_sources; check_tools; say "Everything needed is here" ;;
deps | prepare | toolchain | kernel | clean | distclean) "$1" ;;
*) die "usage: build/kernel.sh deps|check|prepare|toolchain|kernel|clean|distclean" ;;
esac
