/*
 * device_events -- kqueue tells about changes of a device file (EVFILT_VNODE),
 * with which launchd watches the console.
 */
#include <sys/types.h>
#include <sys/event.h>
#include <sys/stat.h>

#include <err.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int
main(void)
{
	struct timespec limit = { .tv_sec = 5 };
	struct kevent change, event;
	struct stat info;
	int fd, queue, n;

	if ((fd = open("/dev/null", O_RDONLY)) < 0 || fstat(fd, &info) != 0)
		err(1, "/dev/null");
	if ((queue = kqueue()) < 0)
		err(1, "kqueue");
	EV_SET(&change, fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_ATTRIB, 0, NULL);
	if (kevent(queue, &change, 1, NULL, 0, NULL) != 0)
		err(1, "EVFILT_VNODE on a device");
	if (chmod("/dev/null", info.st_mode & ALLPERMS) != 0)
		err(1, "chmod");
	n = kevent(queue, NULL, 0, &event, 1, &limit);
	if (n < 0)
		err(1, "kevent");
	if (n == 1 && event.filter == EVFILT_VNODE && (event.fflags & NOTE_ATTRIB)) {
		printf("ok - a change of a device file is announced\n");
		return (0);
	}
	printf("not ok - a change of a device file is announced: %s\n",
	    n == 0 ? "nothing came in 5 seconds" : "another event came");
	return (1);
}
