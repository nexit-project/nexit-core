/*
 * task_special_port -- MIG calls to a kernel object: a process sets the
 * bootstrap port of its own task and reads it back.
 */
#include "mach.h"

int
main(void)
{
	mach_port_name_t task, port, got = MACH_PORT_NULL;

	task = mach_task_self();
	REQUIRE(task != MACH_PORT_NULL, "task_self_trap returns the task port");
	REQUIRE(make_port(&port) == KERN_SUCCESS, "a port is made");

	EXPECT_KR(task_set_special_port(task, TASK_BOOTSTRAP_PORT, port),
	    KERN_SUCCESS, "task_set_special_port sets the bootstrap port");
	EXPECT_KR(task_get_special_port(task, TASK_BOOTSTRAP_PORT, &got),
	    KERN_SUCCESS, "task_get_special_port reads it back");
	EXPECT(got == port, "it is the same port (set 0x%x, got 0x%x)", port, got);

	EXPECT(task_get_special_port(task, 9999, &got) != KERN_SUCCESS,
	    "an unknown special port is refused");

	return (test_exit());
}
