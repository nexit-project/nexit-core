/*
 * port_self -- a process sends a Mach message to itself and receives it.
 */
#include "mach.h"

#define	HELLO_ID	0x4e58	/* "NX" */

struct hello {
	mach_msg_header_t header;
	int number;
	char text[32];
};

struct hello_received {
	struct hello msg;
	char trailer[MACH_MSG_TRAILER_MAX];
};

static mach_msg_return_t
send_hello(mach_port_name_t port, int number)
{
	struct hello msg;

	memset(&msg, 0, sizeof(msg));
	msg.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
	msg.header.msgh_size = sizeof(msg);
	msg.header.msgh_remote_port = port;
	msg.header.msgh_id = HELLO_ID;
	msg.number = number;
	strlcpy(msg.text, "hello, mach", sizeof(msg.text));
	return (mach_msg(&msg.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
	    sizeof(msg), 0, MACH_PORT_NULL, 1000));
}

static mach_msg_return_t
receive_hello(mach_port_name_t port, struct hello_received *in,
    mach_msg_timeout_t timeout)
{
	memset(in, 0, sizeof(*in));
	return (mach_msg(&in->msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
	    sizeof(*in), port, timeout));
}

int
main(void)
{
	struct hello_received in;
	mach_port_name_t task, reply, port;

	task = mach_task_self();
	REQUIRE(task != MACH_PORT_NULL, "task_self_trap returns the task port");
	PASS("task_self_trap returns the task port (0x%x)", task);

	reply = mach_reply_port();
	EXPECT(reply != MACH_PORT_NULL, "mach_reply_port returns a port (0x%x)", reply);

	EXPECT_KR(mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &port),
	    KERN_SUCCESS, "mach_port_allocate makes a receive right");
	EXPECT_KR(mach_port_insert_right(task, port, port, MACH_MSG_TYPE_MAKE_SEND),
	    KERN_SUCCESS, "mach_port_insert_right adds a send right");

	EXPECT_KR(send_hello(port, 42), MACH_MSG_SUCCESS, "a message is sent to the port");
	EXPECT_KR(receive_hello(port, &in, 1000), MACH_MSG_SUCCESS,
	    "the message is received");
	EXPECT(in.msg.header.msgh_id == HELLO_ID, "it has the id that was sent");
	EXPECT(in.msg.number == 42 && strcmp(in.msg.text, "hello, mach") == 0,
	    "it has the data that was sent");
	EXPECT(in.msg.header.msgh_local_port == port,
	    "it names the port it came to");

	EXPECT_KR(receive_hello(port, &in, 100), MACH_RCV_TIMED_OUT,
	    "an empty port times out");

	/* Messages queue in order. */
	for (int i = 1; i <= 3; i++)
		send_hello(port, i);
	int order_ok = 1;
	for (int i = 1; i <= 3; i++)
		if (receive_hello(port, &in, 1000) != MACH_MSG_SUCCESS || in.msg.number != i)
			order_ok = 0;
	EXPECT(order_ok, "three queued messages arrive in order");

	/* Without the receive right, the send right names a dead port. */
	EXPECT_KR(mach_port_mod_refs(task, port, MACH_PORT_RIGHT_RECEIVE, -1),
	    KERN_SUCCESS, "the receive right is destroyed");
	EXPECT(send_hello(port, 0) != MACH_MSG_SUCCESS,
	    "a message to the destroyed port is refused");
	mach_port_deallocate(task, port);

	return (test_exit());
}
