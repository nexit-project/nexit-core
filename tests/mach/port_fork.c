/*
 * port_fork -- a Mach message and its reply between two processes.
 *
 * A child inherits only the bootstrap port of its parent. So the parent makes
 * a port its bootstrap port and forks; the child reads it, sends a request
 * with a reply port, and the parent answers on that reply port.
 */
#include <sys/wait.h>

#include "mach.h"

#define	REQUEST_ID	0x4e00
#define	REPLY_ID	0x4e01

struct request {
	mach_msg_header_t header;
	int pid;
};

struct reply {
	mach_msg_header_t header;
	int answer;
};

/* The child: exits 0 when the parent answered. */
static int
child(void)
{
	mach_port_name_t task = mach_task_self(), server = MACH_PORT_NULL;
	mach_port_name_t reply_port;
	struct request req;
	struct {
		struct reply msg;
		char trailer[MACH_MSG_TRAILER_MAX];
	} rep;

	if (task_get_special_port(task, TASK_BOOTSTRAP_PORT, &server) != KERN_SUCCESS ||
	    server == MACH_PORT_NULL)
		return (2);

	reply_port = mach_reply_port();
	memset(&req, 0, sizeof(req));
	req.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,
	    MACH_MSG_TYPE_MAKE_SEND_ONCE);
	req.header.msgh_size = sizeof(req);
	req.header.msgh_remote_port = server;
	req.header.msgh_local_port = reply_port;
	req.header.msgh_id = REQUEST_ID;
	req.pid = getpid();
	if (mach_msg(&req.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(req), 0,
	    MACH_PORT_NULL, 5000) != MACH_MSG_SUCCESS)
		return (3);

	memset(&rep, 0, sizeof(rep));
	if (mach_msg(&rep.msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(rep),
	    reply_port, 5000) != MACH_MSG_SUCCESS)
		return (4);
	if (rep.msg.header.msgh_id != REPLY_ID || rep.msg.answer != getpid() * 2)
		return (5);
	return (0);
}

int
main(void)
{
	mach_port_name_t task, port;
	struct {
		struct request msg;
		char trailer[MACH_MSG_TRAILER_MAX];
	} in;
	struct reply out;
	pid_t pid;
	int status;

	task = mach_task_self();
	REQUIRE(task != MACH_PORT_NULL, "task_self_trap returns the task port");
	REQUIRE(make_port(&port) == KERN_SUCCESS, "a port is made");
	REQUIRE(task_set_special_port(task, TASK_BOOTSTRAP_PORT, port) == KERN_SUCCESS,
	    "the port is made the bootstrap port");

	fflush(stdout);
	pid = fork();
	REQUIRE(pid >= 0, "fork");
	if (pid == 0)
		_exit(child());

	memset(&in, 0, sizeof(in));
	EXPECT_KR(mach_msg(&in.msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
	    sizeof(in), port, 10000), MACH_MSG_SUCCESS,
	    "the parent receives the child's request");
	EXPECT(in.msg.header.msgh_id == REQUEST_ID && in.msg.pid == pid,
	    "the request comes from the child (pid %d, expected %d)", in.msg.pid, pid);
	EXPECT(MACH_MSGH_BITS_REMOTE(in.msg.header.msgh_bits) ==
	    MACH_MSG_TYPE_MOVE_SEND_ONCE && in.msg.header.msgh_remote_port != MACH_PORT_NULL,
	    "it carries a send-once right to reply with");

	memset(&out, 0, sizeof(out));
	out.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
	out.header.msgh_size = sizeof(out);
	out.header.msgh_remote_port = in.msg.header.msgh_remote_port;
	out.header.msgh_id = REPLY_ID;
	out.answer = in.msg.pid * 2;
	EXPECT_KR(mach_msg(&out.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(out),
	    0, MACH_PORT_NULL, 5000), MACH_MSG_SUCCESS, "the parent replies");

	REQUIRE(waitpid(pid, &status, 0) == pid, "waitpid");
	EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 0,
	    "the child gets the reply (exit status %d)",
	    WIFEXITED(status) ? WEXITSTATUS(status) : -1);

	return (test_exit());
}
