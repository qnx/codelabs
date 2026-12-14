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
#include <sys/dispatch.h>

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

	/* TODO 2: Fill the tables. */

	/* TODO 3: Set the attributes. */

	/* TODO 4: Register a pathname. */

	/* TODO 5: Wait for messages. */
}
