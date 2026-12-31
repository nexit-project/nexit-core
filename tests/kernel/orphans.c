/*
 * orphans -- processes whose parent is gone leave no zombies. They become
 * children of process 1, and launchd waits only for those it started, so the
 * kernel has to reap them. Both ways of losing the parent are tried: it exits,
 * or the last descriptor of the process (pdfork) is closed.
 */
#include <sys/types.h>
#include <sys/param.h>
#include <sys/procdesc.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* The state of a process as ps(1) knows it, or 0 when there is none. */
static int
state(pid_t pid)
{
	int name[] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, pid };
	struct kinfo_proc info;
	size_t size = sizeof(info);

	if (sysctl(name, nitems(name), &info, &size, NULL, 0) != 0) {
		if (errno == ESRCH)
			return (0);
		err(1, "sysctl(KERN_PROC_PID)");
	}
	return (size == 0 ? 0 : info.ki_stat);
}

static bool
goes_away(const char *what, pid_t pid)
{
	int last = 0;

	for (int i = 0; i < 100; i++) {
		if ((last = state(pid)) == 0) {
			printf("ok - %s\n", what);
			return (true);
		}
		usleep(100000);
	}
	printf("not ok - %s: process %d is still there after 10 seconds%s\n", what,
	    (int)pid, last == SZOMB ? ", as a zombie" : "");
	return (false);
}

/* A grandchild that outlives its parent for a moment. */
static bool
parent_exits(void)
{
	pid_t child, grandchild = 0;
	int ends[2];

	if (pipe(ends) != 0)
		err(1, "pipe");
	if ((child = fork()) < 0)
		err(1, "fork");
	if (child == 0) {
		grandchild = fork();
		if (grandchild == 0) {
			usleep(500000);
			_exit(0);
		}
		(void)write(ends[1], &grandchild, sizeof(grandchild));
		_exit(0);
	}
	if (read(ends[0], &grandchild, sizeof(grandchild)) != sizeof(grandchild) || grandchild <= 0)
		errx(1, "the grandchild was not started");
	if (waitpid(child, NULL, 0) != child)
		err(1, "waitpid");
	return (goes_away("a process whose parent exited leaves no zombie", grandchild));
}

/* A process that nobody holds a descriptor of any more, still running. */
static bool
descriptor_closes(void)
{
	pid_t pid;
	int descriptor;

	if ((pid = pdfork(&descriptor, PD_DAEMON)) < 0)
		err(1, "pdfork");
	if (pid == 0) {
		usleep(500000);
		_exit(0);
	}
	if (close(descriptor) != 0)
		err(1, "close");
	return (goes_away("a process whose descriptor was closed leaves no zombie", pid));
}

int
main(void)
{
	bool ok = parent_exits();

	ok = descriptor_closes() && ok;
	return (!ok);
}
