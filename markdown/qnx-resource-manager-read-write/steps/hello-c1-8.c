/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * hello.c is a QNX resource manager. It registers the pathname
 * /dev/hello, and then waits for other processes to send it messages.
 * When an _IO_WRITE message arrives, it keeps the text. When an
 * _IO_READ message arrives, it replies with that text.
 */

/* Headers */
#include <stdio.h>
#include <sys/iofunc.h>		/* must come before sys/dispatch.h */
#include <sys/dispatch.h>

/*
 * Two tables of handlers say which function handles which kind of
 * message. The connect table is for connect messages, such as the one
 * open() sends. The I/O table is for I/O messages, such as _IO_READ and
 * _IO_WRITE.
 */
static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;

/*
 * The I/O attribute structure holds what ls -l shows about /dev/hello,
 * such as its type and its permissions.
 */
static iofunc_attr_t attr;

int
main(void)
{
	dispatch_t *dpp;

	/*
	 * 1. Create a channel. The messages that other processes send to
	 *    /dev/hello will arrive on it.
	 */
	dpp = dispatch_create();
	if (dpp == NULL) {
		perror("dispatch_create");
		return (1);
	}
	fprintf(stderr, "hello: channel created\n");

	/*
	 * 2. Fill both tables with QNX's POSIX-layer default functions. They
	 *    already handle open, read, write and close, so the resource
	 *    manager works before we write any handler of our own. Later we
	 *    replace some of them.
	 */
	iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
	    _RESMGR_IO_NFUNCS, &io_funcs);
	fprintf(stderr, "hello: tables filled\n");

	/*
	 * 3. Set the I/O attribute structure. /dev/hello is a character
	 *    special file. The two NULLs say that there is no other
	 *    attribute structure to copy, and no client whose information
	 *    to use.
	 */
	iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
	fprintf(stderr, "hello: attributes set\n");

	/* TODO 4: Register a pathname. */

	/* TODO 5: Wait for messages. */
}
