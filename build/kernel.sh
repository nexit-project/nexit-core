#!/bin/sh
# Cross-compiles the nexit kernel on Linux. Usually run through CMake, see
# CMakeLists.txt. The settings are environment variables, with the defaults below.
#
# The submodules are never changed: the committed FreeBSD sources are copied to
# BUILD_DIR/src, and Mach, the patches and the configuration are added there.
#
# Mach, Apple's kernel events and IOKit come from NextBSD (kernel/nextbsd-kernel):
# the FreeBSD patches they need, listed in kernel/mach/patches, their sources, and
# the MIG servers, generated with migcom from lib/nextbsd-userland. Our own
# patches, in kernel/patches, build them in, with `options COMPAT_MACH`.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
freebsd=$repo/kernel/freebsd-src
patches=$repo/kernel/patches
configs=$repo/kernel/config
nextbsd=$repo/kernel/nextbsd-kernel
userland=$repo/lib/nextbsd-userland
mach_list=$repo/kernel/mach/patches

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

# The patch names in a list file, in order.
names() { sed -e 's/[[:space:]]*#.*//' -e '/^[[:space:]]*$/d' "$1"; }
series() { names "$patches/series"; }
mach_patches() { names "$mach_list"; }

# Sources of Apple's layer in NextBSD, copied unchanged to the same places under
# sys. Every change to FreeBSD that goes with them is a patch.
# Mach:
mach_dirs="compat/mach sys/mach sys/mach_debug apple"
# Kernel events (the socket family PF_SYSTEM), for configd and launchd:
kev_files="net/kern_event_sock.c net/kev_net.c net/net_kev.h sys/kern_event.h sys/sys_domain.h"
# IOKit's registry and catalogue, for kextd, diskarbitrationd and powerd:
iokit_files="sys/iocatalogue.h sys/ioregistry.h sys/iopmroot.h
	dev/iokit/iokit_registry.c dev/iokit/iokit_catalogue.c dev/iokit/iokit_media.c
	dev/iokit/iokit_hid.c dev/iokit/iokit_usb.c dev/iokit/iokit_powersource.c dev/iokit/iokit_pmroot.c"

deps() {
	command -v apt-get >/dev/null ||
		die "only apt is supported here; install clang, lld and llvm $LLVM, the libarchive and OpenSSL headers, a C/C++ compiler, flex, bison, m4, python3, git and patch"
	sudo apt-get update
	[ -n "$(apt-cache madison "clang-$LLVM")" ] ||
		die "this system has no package clang-$LLVM; add the repository from https://apt.llvm.org first"
	sudo apt-get install -y --no-install-recommends \
		build-essential cmake ninja-build git patch python3 bmake flex bison m4 libarchive-dev libssl-dev \
		"clang-$LLVM" "lld-$LLVM" "llvm-$LLVM"
}

# What preparing the sources needs.
check_sources() {
	[ "$(uname -s)" = Linux ] || die "this builds on Linux; on Windows use WSL 2"
	for tool in git patch tar sha256sum cc lex; do
		command -v "$tool" >/dev/null || die "$tool is missing; run: sh build/kernel.sh deps"
	done
	# For migcom: any of the names gen-mig-servers.sh tries.
	command -v bison >/dev/null || command -v byacc >/dev/null || command -v yacc >/dev/null ||
		die "bison is missing; run: sh build/kernel.sh deps"
	[ -f "$freebsd/Makefile.inc1" ] ||
		die "kernel/freebsd-src is empty; run: git submodule update --init kernel/freebsd-src"
	[ -d "$nextbsd/src-overlay/sys/compat/mach" ] ||
		die "kernel/nextbsd-kernel is empty; run: git submodule update --init kernel/nextbsd-kernel"
	[ -d "$userland/src/bootstrap_cmds/migcom.tproj" ] ||
		die "lib/nextbsd-userland is empty; run: git submodule update --init lib/nextbsd-userland"
	for p in $(mach_patches); do
		[ -f "$nextbsd/patches/$p" ] || die "kernel/mach/patches names $p, which kernel/nextbsd-kernel/patches does not have"
	done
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
	nextbsd_commit=$(git -C "$nextbsd" rev-parse HEAD) || die "cannot read kernel/nextbsd-kernel"
	userland_commit=$(git -C "$userland" rev-parse HEAD) || die "cannot read lib/nextbsd-userland"

	# Copied again only when a commit, a patch or this script changes.
	want=$({
		echo "$commit $nextbsd_commit $userland_commit"
		cat "$0" "$mach_list"
		for p in $(series); do echo "$p"; cat "$patches/$p"; done
	} | sha256sum | cut -d' ' -f1)
	if [ "$(cat "$stamp" 2>/dev/null || :)" != "$want" ]; then
		say "Copying FreeBSD $commit to $src"
		rm -rf "$src" "$stamp"
		mkdir -p "$src"
		git -C "$freebsd" archive --format=tar -o "$BUILD_DIR/src.tar" "$commit"
		tar -xf "$BUILD_DIR/src.tar" -C "$src"
		rm -f "$BUILD_DIR/src.tar"
		add_mach
		for p in $(series); do
			say "Patch $p"
			patch -d "$src" -p1 --forward --fuzz=0 --silent <"$patches/$p" ||
				die "$p does not apply"
		done
		add_linux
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

# Adds NextBSD's patches and sources to the fresh copy in $src, as its
# ci/prepare-src.sh does, but without the rest of NextBSD. The patches in
# kernel/patches then make them part of the kernel.
add_mach() {
	say "Adding Mach, kernel events and IOKit from NextBSD $nextbsd_commit"
	for p in $(mach_patches); do
		say "Patch $p"
		patch -d "$src" -p1 --forward --fuzz=0 --silent <"$nextbsd/patches/$p" ||
			die "$p does not apply"
	done
	for d in $mach_dirs; do
		mkdir -p "$src/sys/$d"
		cp -R "$nextbsd/src-overlay/sys/$d/." "$src/sys/$d/"
	done

	mkdir -p "$src/sys/dev/iokit"
	for f in $kev_files $iokit_files; do
		cp "$nextbsd/src-overlay/sys/$f" "$src/sys/$f"
	done

	say "Generating the MIG servers"
	sh "$nextbsd/ci/gen-mig-servers.sh" "$src/sys" "$userland" >"$BUILD_DIR/mig.log" 2>&1 || {
		tail -n 30 "$BUILD_DIR/mig.log" >&2
		die "the MIG servers could not be generated; see $BUILD_DIR/mig.log"
	}
}

# Programs of Linux, with /proc and /sys for them. FreeBSD only has this as
# modules; NextBSD's lists build it into the kernel, with the options
# COMPAT_LINUX, LINPROCFS and LINSYSFS.
add_linux() {
	[ "$TARGET" = amd64 ] || die "the lists for Linux programs are those of amd64"
	cat "$nextbsd/src-overlay/conf/options.compat_linux" >>"$src/sys/conf/options"
	cat "$nextbsd/src-overlay/conf/files.compat_linux" >>"$src/sys/conf/files.amd64"
}

# Patch 0001 adds system calls to sys/kern/syscalls.master, so the tables made
# from it are made again, with the flua of the build tools.
sysent() {
	sysent_stamp=$obj/sysent.stamp
	[ "$(cat "$sysent_stamp" 2>/dev/null || :)" != "$(cat "$stamp")" ] || return 0
	flua=$obj$src/$TARGET.$TARGET_ARCH/tmp/legacy/usr/libexec/flua
	[ -x "$flua" ] || die "$flua is missing; the build tools are incomplete"
	say "Making the system call tables"
	(cd "$src/sys/kern" && "$flua" ../tools/syscalls/main.lua syscalls.master syscalls.conf) ||
		die "the system call tables could not be made"
	cat "$stamp" >"$sysent_stamp"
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
	sysent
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
