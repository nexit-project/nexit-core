#!/bin/sh
# Cross-compiles the tests in tests/ for nexit on Linux. Usually run through
# CMake, see CMakeLists.txt; build/qemu.sh runs them in QEMU. The settings are
# environment variables, with the defaults below.
#
# Every tests/<group>/<name>.c or .cpp, here and in nexit-kernel (see
# build/kernel.sh), is one program, BUILD_DIR/out/<group>/<name>, linked
# statically against the C library of FreeBSD's base system, the same snapshot
# whose VM image build/qemu.sh boots. Apple's headers that FreeBSD does not have,
# such as sys/kern_event.h, come from nexit-kernel too.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
tests=$repo/tests

: "${TARGET_TRIPLE:=x86_64-unknown-freebsd15.2}"
: "${LLVM:=21}" "${LLVM_BIN:=/usr/lib/llvm-$LLVM/bin}"
: "${BUILD_DIR:=$HOME/nexit-build/tests}"
: "${NEXIT_KERNEL:=$repo/nexit-kernel}"

# FreeBSD's base system, for its headers and libraries: the snapshot of the
# image in build/qemu.sh. Old snapshots are taken off the server; for a newer
# one, see https://download.freebsd.org/snapshots/amd64/amd64/
base_url=https://download.freebsd.org/snapshots/amd64/amd64/15.2-STABLE/base.txz
base_revision=cd903f17443d
base_sha256=f0651eae86d9e4404ba826fb68b46d6fb62a924ce59699d3769df7455cf061be

sysroot=$BUILD_DIR/sysroot
out=$BUILD_DIR/out

say() { printf '==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

sysroot() {
	[ "$(cat "$sysroot/.revision" 2>/dev/null || :)" = "$base_revision" ] && return
	mkdir -p "$BUILD_DIR"
	base=$BUILD_DIR/base-$base_revision.txz
	if [ ! -f "$base" ]; then
		say "Downloading FreeBSD's base system ($base_revision)"
		curl -fL --progress-bar -o "$base.part" "$base_url"
		mv "$base.part" "$base"
	fi
	# The server keeps one file name for the newest snapshot, so a newer one
	# fails here: then update base_revision and base_sha256 above.
	echo "$base_sha256  $base" | sha256sum -c --quiet - ||
		die "$base is not the expected snapshot; delete it, or update base.txz in build/tests.sh"

	say "Unpacking the headers and libraries"
	rm -rf "$sysroot"
	mkdir -p "$sysroot"
	tar -xf "$base" -C "$sysroot" --warning=no-unknown-keyword \
		./usr/include ./usr/lib ./lib
	echo "$base_revision" >"$sysroot/.revision"
}

build() {
	[ -x "$LLVM_BIN/clang" ] || die "$LLVM_BIN/clang is missing; run: sh build/kernel.sh deps"
	sysroot
	rm -rf "$out"
	mkdir -p "$out"
	cp "$tests/run.sh" "$out/run.sh"
	n=0
	for c in "$tests"/*/*.c "$tests"/*/*.cpp "$NEXIT_KERNEL"/tests/*/*.cpp; do
		[ -f "$c" ] || continue
		group=$(basename "$(dirname "$c")")
		name=$(basename "${c%.*}")
		mkdir -p "$out/$group"
		case $c in
		*.cpp) compile=clang++ flags="-stdlib=libc++ -std=c++23 -pthread -Wno-missing-designated-field-initializers" ;;
		*) compile=clang flags=-std=c23 ;;
		esac
		# shellcheck disable=SC2086
		"$LLVM_BIN/$compile" --target="$TARGET_TRIPLE" --sysroot="$sysroot" \
			-fuse-ld=lld -static -O2 -Wall -Wextra -Werror $flags -I "$tests/mach" \
			-idirafter "$NEXIT_KERNEL/src" \
			-o "$out/$group/$name" "$c" ||
			die "$group/$name does not compile"
		n=$((n + 1))
	done
	say "Built $n tests in $out"
}

case ${1:-build} in
sysroot | build) "${1:-build}" ;;
*) die "usage: build/tests.sh sysroot|build" ;;
esac
