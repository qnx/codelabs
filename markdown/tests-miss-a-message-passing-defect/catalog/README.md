# catalog: a small message-passing server

catalogd is the example for the codelab "Would Your Tests Catch It?". It is a QNX 8.0 server that answers
record lookups over QNX message passing, with a test client and a target test. It is about 150 lines of C, small
enough to read in full.

## What catalogd promises

catalogd attaches the name `catalog` (`name_attach()`) and serves a fixed table of three records. A client opens
the name with `name_open()` and sends a `struct cat_req` (src/catalog.h) with `MsgSend()`.

- **Records.** A `CAT_GET` request asks for the record with the given id. The reply is a `struct cat_rec`.
- **Reply size.** The server sizes its reply from the client's reply buffer: a client gets a full record when its
  buffer is large enough, and the bytes past the record are zero. A buffer smaller than the record gets the
  record's first bytes. catalogd never replies more than `CAT_MAX_REPLY` (64) bytes.
- **Return value.** `MsgSend()` returns the length of what was asked for (24 bytes for a record, 4 for a
  priority), whatever the size of the client's reply buffer.
- **Errors.** A request shorter than `struct cat_req` is answered with `EBADMSG`, an id that is not in the table
  with `ENOENT`, and any other request type with `ENOSYS`. An error never ends the server; it goes on serving.
- **Priority.** catalogd never sets its own priority: it serves each request at the priority of the client that
  sent it, and a `CAT_PRIO` request replies with the priority the request was served at (see "Priority
  inheritance and messages" in the QNX documentation).
- **Connections.** When a client's connection goes away, catalogd detaches its side of that connection on the
  `_PULSE_CODE_DISCONNECT` pulse, so a server that runs for a long time does not collect dead connections.

QNX documentation for the calls it uses: `name_attach()`, `name_open()`, `MsgReceive()` (and its
`struct _msg_info`), `MsgReply()`, `MsgError()`, `MsgSend()`, in the QNX 8.0 C Library Reference:
https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html and its neighbours.

## Files

| file | what it is |
|---|---|
| src/catalog.h | the messages |
| src/catalogd.c | the server |
| tests/clients/cat_client.c | the test client: `cat_client get <id>`, `cat_client prio` (one buffer for its request and the reply) |
| tests/target/s01_basic.sh | the target test: two records, and an id that is not there |
| tests/target/lib.sh | what the target tests share (checks, a watchdog, starting catalogd) |
| tests/target/run_all.sh | every target test, in order |
| scripts/env.sh | the QNX SDP, the VM, ssh and the VM's lock, for the scripts |
| scripts/run_target_tests.sh | builds nothing; copies the programs and tests to the target and runs one test or all |
| Makefile | `make` builds both programs for the target with qcc |

## Build and test

    . ~/qnx800/qnxsdp-env.sh
    make
    scripts/run_target_tests.sh            # every test on the target
    scripts/run_target_tests.sh s01_basic  # one test
