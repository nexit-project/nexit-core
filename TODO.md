# TODO

## Decisions that may change

- [ ] **Mach comes from NextBSD for now.** We start from the Mach implementation
      in [nextbsd-kernel](https://github.com/nexit-project/nextbsd-kernel) (originally
      OSF Mach, adapted to FreeBSD), and expect to change or replace it later.
  - Keep our own changes separate from the NextBSD code, so that it can be
    replaced.
  - Use `kernel/xnu` as the reference for how Apple's Mach behaves.
  - Revisit once `launchd` runs as the first process.

## Next steps

- [x] Add `nextbsd-kernel` and `nextbsd-userland` (needed for the `mig`
      definitions and `libxpc`) as submodules, pinned to exact commits.
- [ ] Build and boot a plain FreeBSD kernel with our `NEXIT` configuration.
- [ ] Check that the NextBSD patches apply to our `stable/15` commit.
- [ ] Build and boot the kernel with Mach included.
- [ ] Test Mach messages within one process, then between two.
- [ ] Get `libdispatch` to receive Mach messages through `kqueue`.
- [ ] Build `launchd`, then run it as the first process.

## Before real use

- [ ] Move the FreeBSD commit forward. The chosen one (2026-12-09) is missing
      later security fixes, mostly in Kerberos and one in the kernel's System V
      semaphores.
