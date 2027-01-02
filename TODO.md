# TODO

## Plan

nexit is a modern, fast desktop system: the FreeBSD kernel, Apple's system layer
in place of the legacy parts, and a desktop on Wayland.
`amd64` only for now.

1. Kernel: `NEXIT` boots in QEMU
2. Mach: processes exchange messages
3. Libraries: libdispatch, libxpc, CoreFoundation
4. `launchd` as the first process, up to a login
5. Services: network, logs, devices
6. Live system: an ISO that runs from USB
7. Desktop: it starts in the live system
8. Installer: our own screens over NextBSD's install scripts
9. Apple applications: command-line programs first, graphical ones later

## Decisions

- **Desktop:** Wayland.
- **Patches:** changes to Apple and FreeBSD code are kept as patches. We use
  NextBSD's for now and add our own later.
- **Live system first,** then the installer, which copies the live system to disk
  (`src/nextbsd-installer` in `lib/nextbsd-userland`).

- **Nothing from NextBSD.** In the end nexit depends only on FreeBSD, xnu and
  Apple's services. We write what NextBSD gives us now again, in C++23, in
  repositories of our own: `nexit-kernel`, later `nexit-userland`. Apple's own
  code comes from Apple, with our patches.
  - One part at a time: tests first, then the new part, and the system must still
    boot and start its services.
  - Use `nexit-kernel/external/xnu` as the reference for how Apple's Mach behaves.

## Decisions that may change

- [ ] **D-Bus: keep it, or replace it with Apple's way?** To be thought over.
  - Apple's layer has no D-Bus. It does the same job with XPC and Mach messages
    through `launchd`, which we already have; our own services and the shell can
    use only those.
  - Programs from elsewhere (Firefox, KDE, GTK) need D-Bus for notifications, tray
    icons, file dialogs, media keys and accessibility.
  - Option 1, proposed: keep it only for those programs, started by `launchd`
    when one asks for it.
  - Option 2: the same, with a bridge later, so that for example a notification
    over D-Bus appears as one of nexit.
  - Option 3: remove it. Qt has to be built again without it (`FEATURE_dbus` in
    `nexit-qt/build/qt.sh`), and many programs from elsewhere will not work fully.
  - Now: the image has D-Bus because Qt is built with it, but nothing starts it.

- [x] **A keyboard or mouse plugged in while nexit runs: who tells the compositor?**
      Our own `deviced` (`services/deviced`), under `launchd`.
  - `libudev` hears of new devices only from FreeBSD's `devd`, through
    `/var/run/devd.seqpacket.pipe`, and Apple's services replaced `devd`. `deviced`
    passes the kernel's messages on unchanged through the same sockets, which
    `launchd` holds. Apple's code and the packages stay as they are.
  - The other way, changing `libudev` to ask IOKit, would mean maintaining that
    package ourselves. It stays possible later.

## Next steps

- [x] Add `nextbsd-kernel` and `nextbsd-userland` (needed for the `mig`
      definitions and `libxpc`) as submodules, pinned to exact commits.
- [x] Add CMake targets and a script in `build` that cross-compile the kernel on
      Linux.
- [x] Build a plain FreeBSD kernel with our `NEXIT` configuration, and boot it in
      QEMU.
- [x] Check that the NextBSD patches apply to our `stable/15` commit: 149 of 157
      do.
- [x] Add the patches that Mach needs (0001, 0002, 0003, 0061, 0080), with
      NextBSD's Mach sources and generated MIG servers (`kernel/mach/patches`,
      `build/kernel.sh`).
- [x] Add the patches for `launchd` (0029, 0035, 0036 and others, see
      `kernel/mach/patches`; 0037 is replaced by ours).
- [x] Add NextBSD's 0120 to our patch 0001: a process that is already exiting
      while its last descriptor is closed can stay a zombie of `launchd` (rare:
      NextBSD saw it once in 50 tries).
- [x] Build the kernel with Mach included (`options COMPAT_MACH`).
- [x] Boot the kernel with Mach included in QEMU (`build/qemu.sh`).
- [x] Test Mach messages within one process, then between two (`tests/mach`,
      run with `cmake --build --preset qemu-test`).
- [x] Get `libdispatch` to receive Mach messages through `kqueue`.
- [x] Build `launchd`, then run it as the first process.

## Without NextBSD

- [x] The kernel: Mach, the kernel events, IOKit and the patches for FreeBSD are in
      `nexit-kernel`, in C++23.
- [x] `kernel/nextbsd-kernel` is gone; FreeBSD and xnu are in `nexit-kernel/external`.
- [x] Test it: 13 programs pass with `NEXIT` and with `NEXIT-DEBUG`.
- [ ] The whole system with it: it boots, and its services start.
- [ ] `libmach`, from xnu's `libsyscall`. It then uses the semaphores of the kernel
      instead of its own, which work within one process only.
- [ ] `libxpc`, our own.
- [ ] The services, from Apple's sources; `launchd` last. Then
      `lib/nextbsd-userland` and `lib/nextbsd-contrib` go.

## For the desktop

- [x] Write a `launchd` service for `seatd` (`session` in `nexit-wayland`).
- [ ] Write a `launchd` service for D-Bus, if it stays (see above).
- [ ] Build `drm-kmod` (graphics drivers) against our kernel.
- [ ] Keep FreeBSD's version numbers, so that its packages still install.

## Before real use

- [ ] Move the FreeBSD commit forward. The chosen one (2026-12-09) is missing
      later security fixes, mostly in Kerberos and one in the kernel's System V
      semaphores.
