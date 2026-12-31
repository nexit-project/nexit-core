#!/bin/sh
# Boots the nexit kernel in QEMU. Usually run through CMake, see CMakeLists.txt.
# The settings are environment variables, with the defaults below.
#
# Two disks:
#  - boot.img is made again on every run: an EFI system partition with FreeBSD's
#    loader, its scripts from the sources the kernel was built from, and the
#    kernel. The loader boots from it, and the kernel mounts its root from:
#  - root.raw, FreeBSD's own VM image of the same branch, used as it is. It keeps
#    what changes in it from run to run; `reset` gives a new one.
#
# `test` also puts the tests built by build/tests.sh on boot.img, logs in on the
# serial console, and runs them.
set -eu

: "${KERNCONF:=NEXIT}" "${TARGET:=amd64}" "${TARGET_ARCH:=amd64}"
: "${KERNEL_BUILD_DIR:=$HOME/nexit-build/kernel}" "${BUILD_DIR:=$HOME/nexit-build/qemu}"
: "${MEM:=2G}" "${CPUS:=2}" "${TIMEOUT:=600}"
: "${TESTS_OUT:=$HOME/nexit-build/tests/out}"
: "${OVMF_CODE:=/usr/share/OVMF/OVMF_CODE_4M.fd}" "${OVMF_VARS:=/usr/share/OVMF/OVMF_VARS_4M.fd}"

# The root file system: a snapshot of FreeBSD stable/15. Old snapshots are taken
# off the server; for a newer one, see
# https://download.freebsd.org/snapshots/VM-IMAGES/15.2-STABLE/amd64/
image_name=FreeBSD-15.2-STABLE-amd64-ufs-20261224-cd903f17443d-287572.raw.xz
image_url=https://download.freebsd.org/snapshots/VM-IMAGES/15.2-STABLE/amd64/20261224/$image_name
image_sha256=994d3276c04498ef862a6118f556e0f527575b243bc24697546a5d76b93a43d2

# As build/kernel.sh lays them out.
src=$KERNEL_BUILD_DIR/src
kernel=$KERNEL_BUILD_DIR/obj$src/$TARGET.$TARGET_ARCH/sys/$KERNCONF/kernel

root=$BUILD_DIR/root.raw
loader=$BUILD_DIR/loader.efi
esp=$BUILD_DIR/esp.fat
boot=$BUILD_DIR/boot.img
vars=$BUILD_DIR/efivars.fd
log=$BUILD_DIR/serial.log
fifo=$BUILD_DIR/serial

# mtools: do not look for a DOS drive configuration.
export MTOOLS_SKIP_CHECK=1

say() { printf '==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

deps() {
	command -v apt-get >/dev/null ||
		die "only apt is supported here; install QEMU for x86_64, OVMF, curl, xz, mtools and dosfstools"
	sudo apt-get update
	sudo apt-get install -y --no-install-recommends \
		qemu-system-x86 ovmf curl xz-utils mtools dosfstools fdisk
}

check() {
	for tool in qemu-system-x86_64 curl xz sha256sum sfdisk mkfs.fat mmd mcopy; do
		command -v "$tool" >/dev/null || die "$tool is missing; run: sh build/qemu.sh deps"
	done
	for f in "$OVMF_CODE" "$OVMF_VARS"; do
		[ -f "$f" ] || die "$f is missing; run: sh build/qemu.sh deps"
	done
	[ -f "$kernel" ] || die "there is no kernel $KERNCONF in $KERNEL_BUILD_DIR; build it first"
	mkdir -p "$BUILD_DIR"
}

# Where a partition of a GPT disk image starts, in bytes: $1 the image, $2 the
# partition type GUID.
part_offset() {
	sfdisk -d "$1" | awk -v type="$2" '
		toupper($0) ~ "TYPE=" toupper(type) {
			sub(/.*start= */, ""); sub(/,.*/, ""); print $0 * 512; exit
		}'
}

image() {
	[ -f "$root" ] && [ -f "$loader" ] && return
	mkdir -p "$BUILD_DIR"
	xz=$BUILD_DIR/$image_name
	if [ ! -f "$xz" ]; then
		say "Downloading $image_name"
		curl -fL --progress-bar -o "$xz.part" "$image_url"
		mv "$xz.part" "$xz"
	fi
	echo "$image_sha256  $xz" | sha256sum -c --quiet - ||
		die "$xz is not the expected image; delete it to download it again"

	say "Unpacking the root disk"
	xz -dc "$xz" | cp --sparse=always /dev/stdin "$root.part"
	# The loader from the image's own EFI partition.
	offset=$(part_offset "$root.part" C12A7328-F81F-11D2-BA4B-00A0C93EC93B)
	[ -n "$offset" ] || die "the image has no EFI system partition"
	mcopy -n -i "$root.part@@$offset" ::/EFI/BOOT/BOOTX64.EFI "$loader"
	mv "$root.part" "$root"
}

# boot.img, with the kernel built last; with the tests in /tests when $1 is
# "tests".
boot_disk() {
	say "Making the boot disk with $kernel"
	# Room for the kernel, the tests and 32 MiB more, at least 64 MiB.
	mib=$(( $(stat -c %s "$kernel") / 1048576 + 32 ))
	[ "${1:-}" != tests ] || mib=$((mib + $(du -sm "$TESTS_OUT" | cut -f1)))
	[ "$mib" -ge 64 ] || mib=64

	rm -f "$esp" "$boot"
	mkfs.fat -F 32 -n NEXITESP -C "$esp" $((mib * 1024)) >/dev/null
	mmd -i "$esp" ::/EFI ::/EFI/BOOT ::/boot ::/boot/defaults ::/boot/lua ::/boot/kernel
	mcopy -i "$esp" "$loader" ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i "$esp" "$src/stand/defaults/loader.conf" ::/boot/defaults/loader.conf
	mcopy -i "$esp" "$src"/stand/lua/*.lua ::/boot/lua/
	mcopy -i "$esp" "$src/sys/$TARGET/conf/GENERIC.hints" ::/boot/device.hints
	mcopy -i "$esp" "$kernel" ::/boot/kernel/kernel
	if [ "${1:-}" = tests ]; then
		mmd -i "$esp" ::/tests
		mcopy -s -i "$esp" "$TESTS_OUT"/* ::/tests/
	fi
	printf '%s\n' \
		'# Made by build/qemu.sh' \
		'vfs.root.mountfrom="ufs:/dev/gpt/rootfs"' \
		'console="comconsole"' \
		'autoboot_delay="3"' >"$BUILD_DIR/loader.conf"
	mcopy -i "$esp" "$BUILD_DIR/loader.conf" ::/boot/loader.conf

	# A GPT disk with the EFI partition at 1 MiB.
	truncate -s $(( (mib + 2) * 1048576 )) "$boot"
	printf 'label: gpt\nstart=2048, size=%d, type=uefi, name=nexitesp\n' $((mib * 2048)) |
		sfdisk -q "$boot"
	dd if="$esp" of="$boot" bs=1M seek=1 conv=notrunc,sparse status=none
	rm -f "$esp"

	# Fresh EFI variables, so that no boot entry of an earlier run gets in the way.
	cp "$OVMF_VARS" "$vars"
}

# The QEMU command line, less where the serial console goes.
set_qemu() {
	if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
		accel="-accel kvm -cpu host"
	else
		say "No access to /dev/kvm: emulating the processor, which is slow"
		accel="-accel tcg -cpu max"
	fi
	# shellcheck disable=SC2086
	set -- qemu-system-x86_64 -machine q35 $accel -smp "$CPUS" -m "$MEM" \
		-drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" \
		-drive if=pflash,format=raw,file="$vars" \
		-drive if=none,id=boot,format=raw,file="$boot" \
		-device virtio-blk-pci,drive=boot,bootindex=0 \
		-drive if=none,id=root,format=raw,file="$root" \
		-device virtio-blk-pci,drive=root \
		-netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
		-display none ${QEMU_ARGS:-}
	qemu="$*"
}

run() {
	check; image; boot_disk; set_qemu
	say "Booting $KERNCONF; log in as root without a password; quit QEMU with Ctrl-A X"
	# shellcheck disable=SC2086
	exec $qemu -serial mon:stdio
}

# Boots without a terminal and waits for the login prompt.
smoke() {
	check; image; boot_disk; set_qemu
	say "Booting $KERNCONF until the login prompt, for at most $TIMEOUT seconds"
	rm -f "$log"
	# shellcheck disable=SC2086
	$qemu -serial file:"$log" -monitor none </dev/null &
	pid=$!
	result=timeout
	i=0
	while [ "$i" -lt "$TIMEOUT" ]; do
		if ! kill -0 "$pid" 2>/dev/null; then result=exited; break; fi
		if grep -q -E 'panic:|Fatal trap' "$log" 2>/dev/null; then result=panic; break; fi
		if grep -q 'login:' "$log" 2>/dev/null; then result=ok; break; fi
		sleep 1
		i=$((i + 1))
	done
	kill "$pid" 2>/dev/null || :
	wait "$pid" 2>/dev/null || :
	case $result in
	ok) say "Reached the login prompt in about $i seconds; the console is in $log" ;;
	panic) tail -n 40 "$log" >&2; die "the kernel panicked; the console is in $log" ;;
	exited) tail -n 40 "$log" >&2; die "QEMU stopped; the console is in $log" ;;
	*) tail -n 40 "$log" >&2; die "no login prompt after $TIMEOUT seconds; the console is in $log" ;;
	esac
}

# Waits until the console shows $1, for at most $2 seconds. Stops at a panic
# or when QEMU stops.
wait_for() {
	i=0
	while [ "$i" -lt "$2" ]; do
		grep -q -- "$1" "$log" 2>/dev/null && return 0
		grep -q -E 'panic:|Fatal trap' "$log" 2>/dev/null && { stop_qemu; die "the kernel panicked; the console is in $log"; }
		kill -0 "$pid" 2>/dev/null || die "QEMU stopped; the console is in $log"
		sleep 1
		i=$((i + 1))
	done
	stop_qemu
	tail -n 30 "$log" >&2
	die "the console did not show '$1' within $2 seconds; it is in $log"
}

stop_qemu() {
	exec 3>&- 2>/dev/null || :
	kill "$pid" 2>/dev/null || :
	wait "$pid" 2>/dev/null || :
	kill "$reader" 2>/dev/null || :
	rm -f "$fifo.in" "$fifo.out"
}

# Boots with the tests, runs them from the serial console, and exits 0 when they
# all pass.
test() {
	check
	[ -f "$TESTS_OUT/run.sh" ] || die "there are no tests in $TESTS_OUT; run: sh build/tests.sh"
	image; boot_disk tests; set_qemu
	say "Booting $KERNCONF to run the tests"
	rm -f "$log" "$fifo.in" "$fifo.out"
	mkfifo "$fifo.in" "$fifo.out"
	# shellcheck disable=SC2086
	$qemu -chardev pipe,id=console,path="$fifo" -serial chardev:console \
		-monitor none </dev/null &
	pid=$!
	cat "$fifo.out" >"$log" &
	reader=$!
	# QEMU opens both ends of the pipe; this blocks until it has.
	exec 3>"$fifo.in"

	wait_for 'login:' "$TIMEOUT"
	printf 'root\r' >&3
	wait_for 'root@' 60
	# The quotes keep the typed command from matching what is waited for.
	printf '%s\r' "mount_msdosfs -o ro -m 755 /dev/gpt/nexitesp /mnt && sh /mnt/tests/run.sh; echo NEXIT-TESTS-''END" >&3
	wait_for 'NEXIT-TESTS-END' "$TIMEOUT"
	# A clean shutdown, so that the next boot needs no fsck.
	printf 'poweroff\r' >&3
	i=0
	while kill -0 "$pid" 2>/dev/null && [ "$i" -lt 60 ]; do sleep 1; i=$((i + 1)); done
	stop_qemu

	# What the tests printed, from the first one to the summary.
	tr -d '\r' <"$log" | sed -n '/^--- /,/^nexit-tests:/p'
	summary=$(tr -d '\r' <"$log" | grep '^nexit-tests:' | tail -n 1)
	[ -n "$summary" ] || die "the tests did not finish; the console is in $log"
	case $summary in
	*" 0 failed") say "All tests passed" ;;
	*) die "some tests failed; the console is in $log" ;;
	esac
}

reset() {
	rm -f "$root" "$root.part" "$loader"
	say "Deleted the root disk; the next run makes a new one"
}

case ${1:-run} in
deps | image | run | smoke | test | reset) "${1:-run}" ;;
*) die "usage: build/qemu.sh deps|image|run|smoke|test|reset" ;;
esac
