/*
 * mach.h -- the part of Mach the tests use, without libmach.
 *
 * The types and constants match the kernel's <sys/mach/message.h> and
 * <sys/mach/port.h> (kernel/nextbsd-kernel/src-overlay/sys/sys/mach) as user
 * space sees them. The kernel picks the system call numbers of the Mach traps
 * when it starts and publishes them as sysctl mach.syscall.<name>.
 */
#ifndef NEXIT_TESTS_MACH_H
#define NEXIT_TESTS_MACH_H

#include <sys/types.h>
#include <sys/sysctl.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef uint32_t mach_port_t;
typedef uint32_t mach_port_name_t;
typedef uint32_t mach_port_right_t;
typedef uint32_t mach_msg_bits_t;
typedef uint32_t mach_msg_size_t;
typedef uint32_t mach_msg_option_t;
typedef uint32_t mach_msg_timeout_t;
typedef uint32_t mach_msg_type_name_t;
typedef int32_t mach_msg_id_t;
typedef int kern_return_t;
typedef kern_return_t mach_msg_return_t;

typedef struct {
	mach_msg_bits_t msgh_bits;
	mach_msg_size_t msgh_size;
	mach_port_t msgh_remote_port;
	mach_port_t msgh_local_port;
	mach_port_name_t msgh_voucher_port;
	mach_msg_id_t msgh_id;
} mach_msg_header_t;

typedef struct {
	mach_msg_size_t msgh_descriptor_count;
} mach_msg_body_t;

typedef struct {
	mach_port_t name;
	mach_msg_size_t pad1;
	unsigned int pad2 : 16;
	mach_msg_type_name_t disposition : 8;
	unsigned int type : 8;
} mach_msg_port_descriptor_t;

typedef struct {
	unsigned char mig_vers, if_vers, reserved1, mig_encoding;
	unsigned char int_rep, char_rep, float_rep, reserved2;
} NDR_record_t;

typedef struct {
	uint32_t msgh_trailer_type;
	uint32_t msgh_trailer_size;
} mach_msg_trailer_t;

/* Room for any trailer the kernel adds to a received message. */
#define	MACH_MSG_TRAILER_MAX	68

#define	KERN_SUCCESS			0
#define	MACH_PORT_NULL			((mach_port_t)0)
#define	MACH_PORT_RIGHT_RECEIVE		((mach_port_right_t)1)

#define	MACH_MSG_TYPE_MOVE_RECEIVE	16
#define	MACH_MSG_TYPE_MOVE_SEND		17
#define	MACH_MSG_TYPE_MOVE_SEND_ONCE	18
#define	MACH_MSG_TYPE_COPY_SEND		19
#define	MACH_MSG_TYPE_MAKE_SEND		20
#define	MACH_MSG_TYPE_MAKE_SEND_ONCE	21
#define	MACH_MSG_PORT_DESCRIPTOR	0

#define	MACH_MSGH_BITS(remote, local)	((remote) | ((local) << 8))
#define	MACH_MSGH_BITS_REMOTE(bits)	((bits) & 0x1f)
#define	MACH_MSGH_BITS_COMPLEX		0x80000000U

#define	MACH_SEND_MSG			0x00000001
#define	MACH_RCV_MSG			0x00000002
#define	MACH_SEND_TIMEOUT		0x00000010
#define	MACH_RCV_TIMEOUT		0x00000100

#define	MACH_MSG_SUCCESS		0x00000000
#define	MACH_SEND_INVALID_DEST		0x10000003
#define	MACH_RCV_TIMED_OUT		0x10004003

#define	TASK_BOOTSTRAP_PORT		4

/* The NDR record of a little-endian machine, as MIG sends it. */
static const NDR_record_t NDR_record = { .int_rep = 1 };

/* ---------------------------------------------------------------- output */

static int test_failures;

#define	PASS(...)	do { printf("ok - "); printf(__VA_ARGS__); printf("\n"); } while (0)
#define	FAIL(...)	do { printf("not ok - "); printf(__VA_ARGS__); printf("\n"); test_failures++; } while (0)

/* Checks a kern_return_t: prints it when it is not what was expected. */
#define	EXPECT_KR(kr, want, what) do {						\
	kern_return_t kr_ = (kr);						\
	if (kr_ == (kern_return_t)(want))					\
		PASS("%s", what);						\
	else									\
		FAIL("%s: returned 0x%x, expected 0x%x", what,			\
		    (unsigned)kr_, (unsigned)(want));				\
} while (0)

#define	EXPECT(cond, ...) do {							\
	if (cond)								\
		PASS(__VA_ARGS__);						\
	else									\
		FAIL(__VA_ARGS__);						\
} while (0)

/* Stops the test: what follows depends on this. */
#define	REQUIRE(cond, ...) do {							\
	if (!(cond)) {								\
		FAIL(__VA_ARGS__);						\
		exit(1);							\
	}									\
} while (0)

static inline int
test_exit(void)
{
	fflush(stdout);
	return (test_failures == 0 ? 0 : 1);
}

/* ----------------------------------------------------------------- traps */

/* The system call number of a Mach trap; exits if the kernel has none. */
static inline int
mach_trap_number(const char *name)
{
	char oid[96];
	int num = -1;
	size_t len = sizeof(num);

	snprintf(oid, sizeof(oid), "mach.syscall.%s", name);
	if (sysctlbyname(oid, &num, &len, NULL, 0) != 0 || num <= 0) {
		printf("not ok - sysctl %s: the kernel has no such Mach trap\n", oid);
		exit(1);
	}
	return (num);
}

#define	TRAP(name)	({						\
	static int num_;						\
	if (num_ == 0)							\
		num_ = mach_trap_number(name);				\
	num_;								\
})

static inline mach_port_name_t
mach_reply_port(void)
{
	return ((mach_port_name_t)syscall(TRAP("mach_reply_port")));
}

static inline mach_port_name_t
mach_task_self(void)
{
	return ((mach_port_name_t)syscall(TRAP("task_self_trap")));
}

static inline kern_return_t
mach_port_allocate(mach_port_name_t task, mach_port_right_t right,
    mach_port_name_t *name)
{
	return (syscall(TRAP("mach_port_allocate"), task, right, name));
}

static inline kern_return_t
mach_port_insert_right(mach_port_name_t task, mach_port_name_t name,
    mach_port_name_t poly, mach_msg_type_name_t poly_poly)
{
	return (syscall(TRAP("mach_port_insert_right"), task, name, poly, poly_poly));
}

static inline kern_return_t
mach_port_deallocate(mach_port_name_t task, mach_port_name_t name)
{
	return (syscall(TRAP("mach_port_deallocate"), task, name));
}

static inline kern_return_t
mach_port_mod_refs(mach_port_name_t task, mach_port_name_t name,
    mach_port_right_t right, int delta)
{
	return (syscall(TRAP("mach_port_mod_refs"), task, name, right, delta));
}

/*
 * mach_msg without its last argument, notify: libc's syscall() passes six
 * arguments, and the kernel sets notify to MACH_PORT_NULL (see libmach's
 * mach_traps.c in lib/nextbsd-userland).
 */
static inline mach_msg_return_t
mach_msg(mach_msg_header_t *msg, mach_msg_option_t option,
    mach_msg_size_t send_size, mach_msg_size_t rcv_size,
    mach_port_name_t rcv_name, mach_msg_timeout_t timeout)
{
	return (syscall(TRAP("mach_msg_trap"), msg, option, send_size, rcv_size,
	    rcv_name, timeout));
}

/* A receive right with a send right of the same name. */
static inline kern_return_t
make_port(mach_port_name_t *port)
{
	mach_port_name_t task = mach_task_self();
	kern_return_t kr;

	kr = mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, port);
	if (kr != KERN_SUCCESS)
		return (kr);
	return (mach_port_insert_right(task, *port, *port, MACH_MSG_TYPE_MAKE_SEND));
}

/* ------------------------------------------- MIG calls to the task port */

/*
 * The messages of the kernel's task subsystem (MIG base 3400), laid out as
 * the server generated from task.defs expects them (task_server.c).
 */
#define	TASK_GET_SPECIAL_PORT_ID	3409
#define	TASK_SET_SPECIAL_PORT_ID	3410

#pragma pack(push, 4)
typedef struct {
	mach_msg_header_t Head;
	NDR_record_t NDR;
	kern_return_t RetCode;
} mig_reply_error_t;

typedef struct {
	mach_msg_header_t Head;
	NDR_record_t NDR;
	int which_port;
} task_get_special_port_request_t;

typedef struct {
	mach_msg_header_t Head;
	mach_msg_body_t msgh_body;
	mach_msg_port_descriptor_t special_port;
} task_get_special_port_reply_t;

typedef struct {
	mach_msg_header_t Head;
	mach_msg_body_t msgh_body;
	mach_msg_port_descriptor_t special_port;
	NDR_record_t NDR;
	int which_port;
} task_set_special_port_request_t;
#pragma pack(pop)

/* Sends a request to a kernel object and waits for the reply. */
static inline kern_return_t
mig_call(mach_msg_header_t *msg, mach_msg_size_t send_size,
    mach_msg_size_t rcv_size)
{
	mach_port_name_t reply = mach_reply_port();
	mach_msg_return_t mr;

	msg->msgh_local_port = reply;
	msg->msgh_bits |= MACH_MSGH_BITS(0, MACH_MSG_TYPE_MAKE_SEND_ONCE);
	mr = mach_msg(msg, MACH_SEND_MSG | MACH_RCV_MSG | MACH_RCV_TIMEOUT,
	    send_size, rcv_size, reply, 5000);
	mach_port_mod_refs(mach_task_self(), reply, MACH_PORT_RIGHT_RECEIVE, -1);
	return (mr);
}

static inline kern_return_t
task_set_special_port(mach_port_name_t task, int which, mach_port_name_t port)
{
	union {
		task_set_special_port_request_t req;
		mig_reply_error_t rep;
		char buf[sizeof(mig_reply_error_t) + MACH_MSG_TRAILER_MAX];
	} m;
	kern_return_t kr;

	memset(&m, 0, sizeof(m));
	m.req.Head.msgh_bits = MACH_MSGH_BITS_COMPLEX |
	    MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
	m.req.Head.msgh_size = sizeof(m.req);
	m.req.Head.msgh_remote_port = task;
	m.req.Head.msgh_id = TASK_SET_SPECIAL_PORT_ID;
	m.req.msgh_body.msgh_descriptor_count = 1;
	m.req.special_port.name = port;
	m.req.special_port.disposition = MACH_MSG_TYPE_COPY_SEND;
	m.req.special_port.type = MACH_MSG_PORT_DESCRIPTOR;
	m.req.NDR = NDR_record;
	m.req.which_port = which;

	kr = mig_call(&m.req.Head, sizeof(m.req), sizeof(m));
	if (kr != MACH_MSG_SUCCESS)
		return (kr);
	if (m.rep.Head.msgh_id != TASK_SET_SPECIAL_PORT_ID + 100)
		return (-1);
	return (m.rep.RetCode);
}

static inline kern_return_t
task_get_special_port(mach_port_name_t task, int which, mach_port_name_t *port)
{
	union {
		task_get_special_port_request_t req;
		task_get_special_port_reply_t rep;
		mig_reply_error_t err;
		char buf[sizeof(task_get_special_port_reply_t) + MACH_MSG_TRAILER_MAX];
	} m;
	kern_return_t kr;

	memset(&m, 0, sizeof(m));
	m.req.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
	m.req.Head.msgh_size = sizeof(m.req);
	m.req.Head.msgh_remote_port = task;
	m.req.Head.msgh_id = TASK_GET_SPECIAL_PORT_ID;
	m.req.NDR = NDR_record;
	m.req.which_port = which;

	kr = mig_call(&m.req.Head, sizeof(m.req), sizeof(m));
	if (kr != MACH_MSG_SUCCESS)
		return (kr);
	if (m.rep.Head.msgh_id != TASK_GET_SPECIAL_PORT_ID + 100)
		return (-1);
	/* An error comes back as a plain reply with only a return code. */
	if ((m.rep.Head.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0)
		return (m.err.RetCode);
	*port = m.rep.special_port.name;
	return (KERN_SUCCESS);
}

#endif /* NEXIT_TESTS_MACH_H */
