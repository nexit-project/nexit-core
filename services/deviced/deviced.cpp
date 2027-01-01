// deviced: tells programs which devices come and go.
//
// The kernel announces them on /dev/devctl, which a single program can read. In
// FreeBSD that is devd, which also passes every message on to the programs
// connected to its sockets; libudev, and with it every Wayland compositor, learns
// of a new keyboard that way. nexit has no devd: kextd loads the drivers and
// IOKit keeps the registry. What is left of its work is passing the messages on,
// unchanged and through the same sockets, so nothing that uses them differs.
//
// launchd makes the sockets and holds them, so that a program which connects
// before this one runs, or while it is started again, waits instead of failing.
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <syslog.h>
#include <unistd.h>

#include <launch.h>

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

namespace {

// As in devd: what a program may leave unread before it is let go.
constexpr int unread_limit = 50000;
// Connections take memory of the kernel, and anyone may make them.
constexpr std::size_t most_programs = 200;

struct Program {
	int fd;
	bool packets; // the messages are kept apart (SOCK_SEQPACKET)
};

[[noreturn]] void fail(const char *what, int error) {
	syslog(LOG_ERR, "%s: %s", what, std::strerror(error));
	std::exit(1); // launchd starts it again
}

void take_sockets(const char *name, std::vector<pollfd> &to) {
	int *fds = nullptr;
	std::size_t count = 0;
	if (const int error = launch_activate_socket(name, &fds, &count)) fail(name, error);
	for (const int fd : std::span(fds, count)) {
		fcntl(fd, F_SETFD, FD_CLOEXEC);
		fcntl(fd, F_SETFL, O_NONBLOCK);
		to.push_back({fd, POLLIN, 0});
	}
	std::free(fds);
}

void welcome(int listener, std::vector<Program> &programs) {
	const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) {
		if (errno == EAGAIN || errno == ECONNABORTED || errno == EINTR) return;
		fail("accept", errno);
	}
	int type = 0;
	socklen_t size = sizeof type;
	if (programs.size() >= most_programs || getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) != 0) {
		syslog(LOG_WARNING, "a program is turned away, %zu are connected", programs.size());
		close(fd);
		return;
	}
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &unread_limit, sizeof unread_limit);
	shutdown(fd, SHUT_RD); // they have nothing to say
	programs.push_back({fd, type == SOCK_SEQPACKET});
}

// Passes the message on. Who does not read, or is gone, is let go.
void tell(std::vector<Program> &programs, std::span<const char> message) {
	std::erase_if(programs, [&](const Program &p) {
		const int flags = MSG_NOSIGNAL | (p.packets ? MSG_EOR : 0);
		if (send(p.fd, message.data(), message.size(), flags) == static_cast<ssize_t>(message.size())) return false;
		if (errno != EPIPE && errno != ECONNRESET) syslog(LOG_WARNING, "a program that does not read is let go");
		close(p.fd);
		return true;
	});
}

} // namespace

int main() {
	openlog("deviced", LOG_PID, LOG_DAEMON);
	const int kernel = open("/dev/devctl", O_RDONLY | O_CLOEXEC);
	if (kernel < 0) fail("/dev/devctl", errno);

	std::vector<pollfd> watched{{kernel, POLLIN, 0}};
	take_sockets("Packets", watched);
	take_sockets("Stream", watched);
	const std::size_t own = watched.size();

	std::vector<Program> programs;
	char message[8192]; // the kernel's are at most about 1 KB, and come one at a time
	for (;;) {
		watched.resize(own);
		for (const Program &p : programs) watched.push_back({p.fd, 0, 0});
		if (poll(watched.data(), static_cast<nfds_t>(watched.size()), -1) < 0) {
			if (errno == EINTR) continue;
			fail("poll", errno);
		}

		// First those that left, by their place in the list.
		std::size_t place = own;
		std::erase_if(programs, [&](const Program &p) {
			if (!(watched[place++].revents & (POLLHUP | POLLERR | POLLNVAL))) return false;
			close(p.fd);
			return true;
		});
		for (std::size_t i = 1; i < own; ++i)
			if (watched[i].revents) welcome(watched[i].fd, programs);
		if (watched[0].revents) {
			const ssize_t size = read(kernel, message, sizeof message);
			if (size > 0) tell(programs, std::span(message, static_cast<std::size_t>(size)));
			else if (size == 0 || errno != EINTR) fail("reading /dev/devctl", size == 0 ? EIO : errno);
		}
	}
}
