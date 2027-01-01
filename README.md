# nexit-core

The core of nexit: an operating system that aims to run Apple's open source
system layer (Mach IPC, `launchd`, `configd` and the services around them) on
top of FreeBSD.

> **Status:** early. The kernel builds with Mach, kernel events and IOKit, and
> boots in QEMU. In the image that the repository
> [nexit](https://github.com/nexit-project/nexit) builds, `launchd` is the first
> process and starts Apple's services and our own. There are no graphics drivers,
> live system or installer yet, see [TODO.md](TODO.md).

## Getting the code

All upstream sources are git submodules, so clone with:

```sh
git clone --recurse-submodules https://github.com/nexit-project/nexit-core.git
```

If you have already cloned without them:

```sh
git submodule update --init
```

## Building the kernel

nexit is built on Linux with CMake and LLVM 21, the version that FreeBSD
`stable/15` comes with. On Windows, use WSL 2.

```sh
sh build/kernel.sh deps          # once: packages for Debian and Ubuntu, uses sudo
cmake --preset default
cmake --build --preset kernel    # or kernel-debug, with extra checks
```

If your system has no LLVM 21 packages, add the repository from
[apt.llvm.org](https://apt.llvm.org) first.

The build goes to `~/nexit-build`. The committed FreeBSD sources are copied there
before the patches in `kernel/patches` and the configurations in `kernel/config`
are added, so the submodules stay unmodified.

Our own code uses C23 and C++23. FreeBSD and Apple code keeps the standards it
was written for.

## Running the kernel in QEMU

```sh
sh build/qemu.sh deps            # once: QEMU, OVMF and mtools, uses sudo
cmake --build --preset qemu      # builds the kernel if needed, then boots it
```

The kernel boots with UEFI from a small disk made on every run, and mounts its
root file system from FreeBSD's own 15.2-STABLE VM image, which is downloaded
once (about 650 MB) to `~/nexit-build/qemu`. The console is the terminal: log in
as `root` without a password, and quit QEMU with Ctrl-A X. `qemu-smoke` boots
without a terminal and only checks that the login prompt comes.

QEMU uses KVM when it can open `/dev/kvm`, and is much slower without it.

## Tests

```sh
cmake --build --preset qemu-test   # builds the kernel and the tests, boots, runs them
```

Each `tests/<group>/<name>.c` is a program cross-compiled for nexit
(`build/tests.sh`), against the C library of FreeBSD's base system, which is
downloaded once (about 160 MB). `qemu-test` puts the programs on the boot disk,
logs in on the serial console and runs `tests/run.sh`, which counts a program
that exits 0 as passed. The tests in `tests/mach` exercise Mach IPC: messages
within one process, MIG calls to the kernel, and a request and its reply between
two processes.

## Layout

| Path | Contents |
|---|---|
| `kernel/freebsd-src` | FreeBSD, the kernel and base system we build on |
| `kernel/nextbsd-kernel` | Mach, kernel events and IOKit for the FreeBSD kernel, from NextBSD |
| `kernel/mach` | Which of NextBSD's patches we use |
| `kernel/xnu` | Apple's kernel sources, the reference for Mach and IOKit |
| `kernel/patches` | Our patches to FreeBSD |
| `kernel/config` | Our kernel configuration |
| `tools` | Tools used only at build time |
| `lib` | Libraries |
| `services` | `launchd` and the system services; our own are `services/deviced` and `services/loginwindow` |
| `commands` | Command-line tools |
| `compat/include` | macOS headers that FreeBSD does not have |
| `system` | What of FreeBSD Apple's layer replaces, our `launchd` services and settings, and our patches to Apple's layer |
| `build` | Build scripts |
| `tests` | Tests |

Directories that contain only a `.gitkeep` file are placeholders.

## Upstream sources

Each submodule points to a fork in
[nexit-project](https://github.com/nexit-project), pinned to an exact commit. The
Apple and Swift sources are at released versions.

| Path | Fork | Version |
|---|---|---|
| `kernel/freebsd-src` | [freebsd-src](https://github.com/nexit-project/freebsd-src) | `stable/15` at `664324825e59` (2026-12-09) |
| `kernel/nextbsd-kernel` | [nextbsd-kernel](https://github.com/nexit-project/nextbsd-kernel) | `adca4e0f3d2f` (2026-12-29) |
| `lib/nextbsd-userland` | [nextbsd-userland](https://github.com/nexit-project/nextbsd-userland) | `dc4f325de83b` (2026-12-29) |
| `lib/nextbsd-contrib` | [nextbsd-contrib](https://github.com/nextbsd/nextbsd-contrib) | `b0fa6699ff14` (2026-12-21), for `sudo` and `zsh` |
| `kernel/xnu` | [xnu](https://github.com/nexit-project/xnu) | 12377.121.6 |
| `tools/mig` | [bootstrap_cmds](https://github.com/nexit-project/bootstrap_cmds) | 138 |
| `lib/libdispatch` | [swift-corelibs-libdispatch](https://github.com/nexit-project/swift-corelibs-libdispatch) | Swift 6.4.4 |
| `lib/CoreFoundation` | [swift-corelibs-foundation](https://github.com/nexit-project/swift-corelibs-foundation) | Swift 6.4.4 |
| `lib/icu` | [swift-foundation-icu](https://github.com/nexit-project/swift-foundation-icu) | Swift 6.4.4 |
| `lib/IOKit` | [IOKitUser](https://github.com/nexit-project/IOKitUser) | 100231.120.3 |
| `lib/pam_modules` | [pam_modules](https://github.com/nexit-project/pam_modules) | 217.100.6 |
| `services/launchd` | [launchd](https://github.com/nexit-project/launchd) | 842.92.1 |
| `services/configd` | [configd](https://github.com/nexit-project/configd) | 1405.120.5 |
| `services/ipconfiguration` | [bootp](https://github.com/nexit-project/bootp) | 534.120.2 |
| `services/mdnsresponder` | [mDNSResponder](https://github.com/nexit-project/mDNSResponder) | 2881.120.11 |
| `services/notifyd` | [Libnotify](https://github.com/nexit-project/Libnotify) | 348.120.4 |
| `services/syslogd` | [syslog](https://github.com/nexit-project/syslog) | 406 |
| `services/diskarbitration` | [DiskArbitration](https://github.com/nexit-project/DiskArbitration) | 535.120.1.0.1 |
| `services/powermanagement` | [PowerManagement](https://github.com/nexit-project/PowerManagement) | 1846.120.8.0.1 |
| `commands/iokit` | [IOKitTools](https://github.com/nexit-project/IOKitTools) | 125 |
| `commands/kext_tools` | [kext_tools](https://github.com/nexit-project/kext_tools) | 779 |
| `commands/system_cmds` | [system_cmds](https://github.com/nexit-project/system_cmds) | 1042.120.1 |

842.92.1 is the last version of `launchd` that Apple published.

From `nextbsd-userland` we need `libxpc`, which Apple never published, and the
`mig` definitions used to build Mach. Using NextBSD's Mach is a starting point
that may change, see [TODO.md](TODO.md).

## Working in this repository

- **Upstream sources stay unmodified.** Do not commit changes inside a submodule.
- **Our code lives outside the submodules**, in the directories listed above.
- **Changes to FreeBSD are patches** in `kernel/patches`, applied to a copy of the
  sources at build time.

## License

nexit's own code is under the BSD 3-Clause License, see [LICENSE](LICENSE).

The submodules keep their own licenses, mainly the Apple Public Source License
2.0, the Apache License 2.0 and BSD licenses. See the license files and source headers in each
submodule.

nexit is not affiliated with or endorsed by Apple.
