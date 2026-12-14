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
#include <errno.h>
#include <string.h>

/* The pathname our resource manager will register. */
#define HELLO_PATH	"/dev/hello"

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

/*
 * The text that clients write and read. It lives in a buffer of
 * HELLO_MAX bytes, and text_len says how many of them are in use.
 */
#define HELLO_MAX	64
#define HELLO_GREETING	"Hello from a QNX resource manager\n"

static char text[HELLO_MAX] = HELLO_GREETING;
static size_t text_len = sizeof(HELLO_GREETING) - 1;

/*
 * hello_write() handles _IO_WRITE messages. It runs each time a client
 * writes to /dev/hello.
 */
static int
hello_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
	size_t nbytes;
	int status;

	/* 1. Check the open, and that this is a plain write. */
	status = iofunc_write_verify(ctp, msg, ocb, NULL);
	if (status != EOK)
		return (status);
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
		return (ENOSYS);

	/* 2. Count the bytes that the client wants to write. */
	nbytes = _IO_WRITE_GET_NBYTES(msg);

	/* 3. Keep the bytes, if they fit with room left for a '\0'. */
	if (nbytes > sizeof(text) - 1)
		return (EFBIG);
	if (resmgr_msgget(ctp, text, nbytes, sizeof(msg->i)) == -1)
		return (errno);
	text_len = nbytes;
	text[text_len] = '\0';

	/* 4. Show the write in terminal 1. */
	fprintf(stderr, "hello: _IO_WRITE message with %zu bytes: %s", nbytes,
	    text);
	if (nbytes == 0 || text[nbytes - 1] != '\n')
		fprintf(stderr, "\n");

	/* 5. Reply with the number of bytes we took. */
	_IO_SET_WRITE_NBYTES(ctp, (long)nbytes);
	return (_RESMGR_NPARTS(0));
}

/*
 * hello_read() handles _IO_READ messages. It runs each time a client
 * reads from /dev/hello.
 */
static int
hello_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
	size_t len = text_len;		/* how much text there is now */
	size_t left, nbytes;
	int status;

	/* 1. Check the open, as in hello_write(), this time for reading. */
	status = iofunc_read_verify(ctp, msg, ocb, NULL);
	if (status != EOK)
		return (status);
	if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
		return (ENOSYS);

	/* 2. Find what's left, and send no more than the client asked for. */
	left = ocb->offset < (off_t)len ? len - (size_t)ocb->offset : 0;
	nbytes = _IO_READ_GET_NBYTES(msg);	/* how many it asked for */
	if (nbytes > left)
		nbytes = left;

	/* 3. Show the read in terminal 1. */
	fprintf(stderr, "hello: _IO_READ message, replying with %zu bytes\n",
	    nbytes);

	/* 4. Reply with the text. */
	MsgReply(ctp->rcvid, (long)nbytes, text + (len - left), nbytes);

	/* 5. Move the offset on. */
	ocb->offset += nbytes;

	return (_RESMGR_NOREPLY);
}

int
main(void)
{
	dispatch_t *dpp;
	dispatch_context_t *ctp;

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
	io_funcs.read = hello_read;
	io_funcs.write = hello_write;
	fprintf(stderr, "hello: tables filled\n");

	/*
	 * 3. Set the I/O attribute structure. /dev/hello is a character
	 *    special file. The two NULLs say that there is no other
	 *    attribute structure to copy, and no client whose information
	 *    to use.
	 */
	iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
	fprintf(stderr, "hello: attributes set\n");

	/*
	 * 4. Register the pathname /dev/hello. If that fails, say why and
	 *    stop.
	 */
	if (resmgr_attach(dpp, NULL, HELLO_PATH, _FTYPE_ANY, 0,
	    &connect_funcs, &io_funcs, &attr) == -1) {
		fprintf(stderr, "hello: resmgr_attach %s: %s\n", HELLO_PATH,
		    strerror(errno));
		if (errno == EPERM)
			fprintf(stderr, "hello: start it as root: sudo ./hello\n");
		return (1);
	}
	fprintf(stderr, "hello: %s registered\n", HELLO_PATH);

	/*
	 * 5. Wait for a message, handle it, and wait again, for ever.
	 */
	ctp = dispatch_context_alloc(dpp);
	if (ctp == NULL) {
		perror("dispatch_context_alloc");
		return (1);
	}
	fprintf(stderr, "hello: waiting for messages\n");
	for (;;) {
		if (dispatch_block(ctp) == NULL) {
			perror("dispatch_block");
			return (1);
		}
		dispatch_handler(ctp);
	}
}
