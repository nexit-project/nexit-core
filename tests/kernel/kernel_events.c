/*
 * kernel_events -- Apple's kernel events (the socket family PF_SYSTEM): a new
 * network interface is announced, and so is its removal. configd depends on it.
 */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/kern_event.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <net/if.h>
#include <net/net_kev.h>

#include <err.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Reads events until the one asked for comes, or none for ten seconds. */
static bool
wait_for(int s, const char *name, unsigned int code)
{
	union {
		struct kern_event_msg msg;
		char space[2048];
	} in;
	struct net_event_data data;
	char interface[IFNAMSIZ + 16];
	ssize_t n;

	for (;;) {
		n = recv(s, &in, sizeof(in), 0);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			warn("no event %u for %s", code, name);
			return (false);
		}
		if ((size_t)n < KEV_MSG_HEADER_SIZE + sizeof(data) ||
		    in.msg.total_size != (size_t)n)
			continue;
		memcpy(&data, in.msg.event_data, sizeof(data));
		snprintf(interface, sizeof(interface), "%.*s%u",
		    (int)sizeof(data.if_name), data.if_name, data.if_unit);
		printf("# event %u: %s\n", in.msg.event_code, interface);
		if (in.msg.event_code == code && strcmp(interface, name) == 0)
			return (true);
	}
}

int
main(void)
{
	struct kev_request filter = { KEV_VENDOR_APPLE, KEV_NETWORK_CLASS, KEV_DL_SUBCLASS };
	struct timeval limit = { .tv_sec = 10 };
	struct ifreq request;
	int control, s;
	bool attached, detached;

	if ((s = socket(PF_SYSTEM, SOCK_RAW, SYSPROTO_EVENT)) < 0)
		err(1, "socket(PF_SYSTEM)");
	if (ioctl(s, SIOCSKEVFILT, &filter) != 0)
		err(1, "SIOCSKEVFILT");
	if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) != 0)
		err(1, "SO_RCVTIMEO");
	if ((control = socket(AF_INET, SOCK_DGRAM, 0)) < 0)
		err(1, "socket(AF_INET)");

	memset(&request, 0, sizeof(request));
	strlcpy(request.ifr_name, "lo77", sizeof(request.ifr_name));
	if (ioctl(control, SIOCIFCREATE, &request) != 0)
		err(1, "creating lo77");
	attached = wait_for(s, "lo77", KEV_DL_IF_ATTACHED);
	if (ioctl(control, SIOCIFDESTROY, &request) != 0)
		err(1, "removing lo77");
	detached = wait_for(s, "lo77", KEV_DL_IF_DETACHED);

	printf("%s - a new interface is announced\n", attached ? "ok" : "not ok");
	printf("%s - its removal is announced\n", detached ? "ok" : "not ok");
	return (!(attached && detached));
}
