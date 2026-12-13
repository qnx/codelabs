id: qnx-devcrypto-virtio
title: Write a devcrypto plugin backed by a virtio device on QNX 8.0
summary: Put a virtio-crypto device behind QNX's standard /dev/crypto service by writing a devcrypto plugin, then use it from an unprivileged client through the cryptodev API.
categories: Security, Storage & Hardware
tags: advanced
platforms: QEMU
published: 2026-12-13
featured: false
status: published
authors: Aditya Singh
feedback_link: https://github.com/qnx/codelabs/issues

# Write a devcrypto plugin backed by a virtio device on QNX 8.0

## Overview
Duration: 3:00

QNX 8.0 ships `devcrypto`, a service that offers cryptography to every process through `/dev/crypto` and the standard cryptodev `ioctl()` API. The algorithms come from a **plugin**: a shared object `devcrypto` loads at start-up. In this codelab you write a small plugin that runs AES-CBC on a **virtio-crypto** device (QEMU's `virtio-crypto-pci`), and a client that uses it without knowing anything about the device.

### What you'll build

- `mini-plugin.so`: a devcrypto plugin that registers AES-CBC and runs it on the virtio-crypto device through a small driver library (`libvcrypto`, from the [vHSM for QNX](https://github.com/Aditya2514/vhsm-qnx) project).
- `cbc-client`: a normal, unprivileged program that encrypts and decrypts the NIST SP 800-38A AES-CBC example through `/dev/crypto`.

### What you'll learn

- How a devcrypto plugin is structured: plugin init/uninit, the algorithm table, per-session state.
- How a plugin maps client sessions onto device sessions.
- Why a plugin that owns hardware must claim it **after** `devcrypto` has finished starting.
- How a client uses `CIOCGSESSION` / `CIOCCRYPT` with `libdevcr-ioctl`.

### What you'll need

- A Linux host with QNX SDP 8.0 installed (this codelab assumes `~/qnx800`) and a QNX license.
- QEMU 8 or newer on the host, and a QNX 8.0 x86_64 QEMU image made with `mkqnximage`.
- ssh access to the target as a user that can `sudo` (owning a PCI device needs root).
- C knowledge. You don't need to know virtio: the driver library handles it.

## Give the QEMU target a virtio-crypto device
Duration: 10:00

QEMU's `virtio-crypto-pci` device needs a backend; `cryptodev-backend-builtin` implements the ciphers in software inside QEMU, which is all we need to learn the plugin side.

1. In your `mkqnximage` directory, add the device to `local/snippets/qemu_options.custom` (create the file if needed, keep any options already in it):

   ```
   -object cryptodev-backend-builtin,id=cd0 -device virtio-crypto-pci,cryptodev=cd0
   ```

2. Start the VM the usual way:

   ```bash
   mkqnximage --run
   ```

3. On the target, check that the PCI device is there (vendor `1af4`, device `1054`; `pci-tool` needs root):

   ```bash
   sudo pci-tool -v | grep -B1 1af4/1054
   ```

> **Note:** The builtin backend is a software model of a crypto accelerator. Everything in this codelab applies unchanged to a real virtio-crypto device; only the speed and the trust boundary differ.

## Get the driver library and check the device
Duration: 10:00

The plugin uses `libvcrypto` from the vHSM for QNX project: about 1,100 lines that bring the virtio device up over PCI and run cipher requests on it.

1. Clone the project and build it (QNX tools need bash with the SDP environment sourced):

   ```bash
   git clone https://github.com/Aditya2514/vhsm-qnx.git
   cd vhsm-qnx
   bash -c 'source ~/qnx800/qnxsdp-env.sh && make all'
   ```

2. Run the driver's own test on the target. Replace the address with your VM's:

   ```bash
   make run-vcrypto-test VM=qnxuser@<vm-ip>
   ```

   The last line should be `== 15/15 passed, 0 failed ==`.

The library API you will use is small (`vcrypto.h`):

| Call | What it does |
|---|---|
| `vc_open(flags)` / `vc_close()` | Claim the PCI device and bring it up / destroy our sessions and release it |
| `vc_session_create(algo, op, key, keylen, &sid)` | Create a device session; the device fixes algorithm, key **and direction** per session |
| `vc_cipher(sid, algo, op, iv, iv_len, src, dst, len)` | Encrypt or decrypt up to `VC_MAX_DATA` bytes |
| `vc_session_destroy(sid)` | Free the device session |

Return codes are `VC_OK`, device statuses such as `VC_ERR` / `VC_INVSESS`, or `VC_E_ARG` / `VC_E_IO` from the library.

## How a devcrypto plugin works
Duration: 5:00

`devcrypto` is started as `devcrypto [-D] [-o options] plugin.so`. It loads the plugin and looks up one symbol, `devcrypto_plugin_ops`, with two callbacks:

- **`init(opts)`** runs once at start-up. The plugin registers its algorithms here with `devcrypto_plugin_register_algorithm()`.
- **`uninit()`** runs when `devcrypto` stops (for example when it gets SIGTERM).

Each registered algorithm (`devcrypto_algorithm_t`) has:

- **`.type`**: the cryptodev algorithm id clients ask for, such as `CRYPTO_AES_CBC`. This is what matters; **`.name`** is only a label for logs.
- **`.cipher.params`**: key size range, IV size and block size. `devcrypto` range-checks the key length when a client creates a session.
- **`.cipher.ops`**: `init` (key + IV for a request), `encrypt`, `decrypt`.
- **`.init` / `.uninit`**: called when a client creates and frees a session. They allocate the plugin's per-session state and store it in `s->data` of the `devcrypto_state_ctx_t` that every callback receives.

The API is declared in `$QNX_TARGET/usr/include/crypto/devcrypto_plugin.h`; include it and read it alongside this codelab.

## Write the plugin: claim the device on first use
Duration: 10:00

Make a directory for your work inside the project, so the plugin can find `vcrypto.h` and `vcrypto.c`:

```bash
mkdir -p examples/my-plugin && cd examples/my-plugin
```

Create `mini-plugin.c` and start with the includes and a helper that opens the device **the first time a request needs it**:

<!-- file: mini-plugin.c -->
```c
/* mini-plugin.c - vHSM for QNX codelab: the smallest useful devcrypto plugin.
 *
 * Registers ONE algorithm, AES-CBC (cryptodev id CRYPTO_AES_CBC), and runs it on
 * QEMU's virtio-crypto device through libvcrypto (../../vcrypto.c).
 *
 *   on the target:  sudo devcrypto /tmp/mini-plugin.so
 *
 * Deliberately left out (see ../../devcrypto-virtio.c for the full versions):
 * device-session cache/eviction, recovery after device errors, several threads
 * sharing one client session, CMAC.
 *
 * Copyright 2026 Aditya. SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <crypto/devcrypto_plugin.h>     /* QNX SDP 8.0: the plugin API */
#include "vcrypto.h"

#define AES_BLOCK 16

/* ---- the device: opened on first use ----------------------------------------
 * devcrypto calls plugin_init() and THEN daemonizes; daemonizing closes every
 * file descriptor except stdin/stdout/stderr, including libpci's connection to
 * the PCI server, which then releases our device. So init only checks that the
 * device works; the first request opens it for real. */
static atomic_int dev_ready;

static int ensure_open(void) {
    if (atomic_load(&dev_ready)) return 1;
    if (vc_open(0) != 0) return 0;               /* no-op if already open */
    atomic_store(&dev_ready, 1);
    devcrypto_info("mini: device opened (%s)", vc_irq_mode() ? "MSI-X" : "polling");
    return 1;
}
```

> **Warning:** Common pitfall: claim hardware only after the process has daemonized. `devcrypto` calls your plugin's `init` and *then* turns itself into a daemon. Daemonizing (`procmgr_daemon()`) closes every file descriptor except stdin, stdout and stderr, and libpci's connection to the PCI server is one of them. The PCI server cleans up after a client whose connection closes, so a device attached (and MSI-X enabled) in `init` is silently released a moment later: interrupts stop and another process can attach the device. Check the device in `init`, then claim it on the first request, as `ensure_open()` does. `devcrypto -D` (don't daemonize) keeps an init-time claim, which is a quick way to confirm this cause.

## Write the plugin: per-session state
Duration: 10:00

A client session (`CIOCGSESSION`) gets a `struct ctx`. Because the device fixes the direction per device session, the plugin keeps up to two device sessions per client session, one for encrypting and one for decrypting, and creates each on first use.

Append to `mini-plugin.c`:

<!-- file: mini-plugin.c -->
```c
/* ---- per client session state ------------------------------------------------ */
struct ctx {
    uint8_t  key[32];
    uint32_t keylen;                 /* 0 = no key yet */
    uint8_t  iv[AES_BLOCK];          /* CBC chaining value for the next call */
    int      have[2];                /* device session exists for [encrypt, decrypt]? */
    uint64_t sid[2];
};

static int to_errno(int st) {
    switch (st) {
    case VC_OK:      return EOK;
    case VC_E_ARG:   return EINVAL;
    case VC_ERR:     return EINVAL;
    case VC_INVSESS: return EINVAL;
    default:         return EIO;
    }
}

/* devcrypto calls .init when a client creates a session (CIOCGSESSION) ... */
static int alg_init(devcrypto_state_ctx_t *s) {
    struct ctx *c = calloc(1, sizeof *c);
    if (!c) return ENOMEM;
    s->data = c;
    return EOK;
}

static void drop_sessions(struct ctx *c) {
    for (int d = 0; d < 2; d++)
        if (c->have[d]) { vc_session_destroy(c->sid[d]); c->have[d] = 0; }
}

/* ... and .uninit when the client frees it (or closes /dev/crypto). */
static void alg_uninit(devcrypto_state_ctx_t *s) {
    struct ctx *c = s->data;
    if (!c) return;
    drop_sessions(c);
    memset(c, 0, sizeof *c);         /* wipe key and IV */
    free(c);
    s->data = NULL;
}

/* The device fixes encrypt/decrypt per SESSION: keep one session per direction. */
static int session_for(struct ctx *c, int encrypt, uint64_t *sid) {
    int d = encrypt ? 0 : 1;
    if (!c->have[d]) {
        if (!ensure_open()) return EIO;
        int st = vc_session_create(VC_CIPHER_AES_CBC, encrypt ? VC_OP_ENCRYPT : VC_OP_DECRYPT,
                                   c->key, c->keylen, &c->sid[d]);
        if (st != VC_OK) return to_errno(st);
        c->have[d] = 1;
    }
    *sid = c->sid[d];
    return EOK;
}
```

`alg_init` and `alg_uninit` are the algorithm's `.init` / `.uninit`: `devcrypto` calls them when a client creates and frees a session. Freeing wipes the key from memory.

## Write the plugin: the cipher callbacks
Duration: 15:00

For every `CIOCCRYPT` request, `devcrypto` first calls the cipher `init` with the request's key and IV, then `encrypt` or `decrypt` with the data. CBC chains blocks, so the plugin keeps the last ciphertext block as the IV for the next chunk.

Append to `mini-plugin.c`:

<!-- file: mini-plugin.c -->
```c
/* Cipher init: runs for each CIOCCRYPT request, with its key and IV. */
static int cbc_init(devcrypto_state_ctx_t *s, const uint8_t *key, uint32_t keysize,
                    const uint8_t *iv, uint32_t ivsize, int encrypt) {
    struct ctx *c = s->data;
    if (!c || !key || (keysize != 16 && keysize != 24 && keysize != 32)) return EINVAL;
    if (iv && ivsize != AES_BLOCK) return EINVAL;
    if (keysize != c->keylen || memcmp(key, c->key, keysize) != 0) {   /* new key */
        drop_sessions(c);
        memcpy(c->key, key, keysize);
        c->keylen = keysize;
    }
    if (iv) memcpy(c->iv, iv, AES_BLOCK); else memset(c->iv, 0, AES_BLOCK);
    uint64_t sid;
    return session_for(c, encrypt, &sid);    /* a bad key fails here, not later */
}

static int cbc_run(devcrypto_state_ctx_t *s, int encrypt, const uint8_t *in, uint32_t insize,
                   uint8_t *out, uint32_t *outsize) {
    struct ctx *c = s->data;
    if (!c || !outsize || c->keylen == 0) return EINVAL;
    if (insize % AES_BLOCK || *outsize < insize || (insize && (!in || !out))) return EINVAL;
    uint64_t sid;
    int e = session_for(c, encrypt, &sid);
    if (e != EOK) return e;
    for (uint32_t done = 0; done < insize; ) {
        uint32_t n = insize - done;
        if (n > VC_MAX_DATA) n = VC_MAX_DATA;
        uint8_t last_ct[AES_BLOCK];          /* decrypting in place: save the next IV first */
        if (!encrypt) memcpy(last_ct, in + done + n - AES_BLOCK, AES_BLOCK);
        int st = vc_cipher(sid, VC_CIPHER_AES_CBC, encrypt ? VC_OP_ENCRYPT : VC_OP_DECRYPT,
                           c->iv, AES_BLOCK, in + done, out + done, n);
        if (st != VC_OK) return to_errno(st);
        memcpy(c->iv, encrypt ? out + done + n - AES_BLOCK : last_ct, AES_BLOCK);
        done += n;
    }
    *outsize = insize;
    return EOK;
}

static int cbc_encrypt(devcrypto_state_ctx_t *s, const uint8_t *in, uint32_t insize,
                       uint8_t *out, uint32_t *outsize) {
    return cbc_run(s, 1, in, insize, out, outsize);
}
static int cbc_decrypt(devcrypto_state_ctx_t *s, const uint8_t *in, uint32_t insize,
                       uint8_t *out, uint32_t *outsize) {
    return cbc_run(s, 0, in, insize, out, outsize);
}
```

Two details worth noticing:

- Decrypting can happen **in place** (`in == out`), so the next IV (the last *input* block) is saved before the device overwrites it.
- Large requests are split into chunks of at most `VC_MAX_DATA` bytes, the largest buffer the driver library uses.

## Write the plugin: register the algorithm
Duration: 5:00

Finally, describe the algorithm and export `devcrypto_plugin_ops`. Append to `mini-plugin.c`:

<!-- file: mini-plugin.c -->
```c
/* ---- registration ------------------------------------------------------------
 * .type is the cryptodev algorithm id clients ask for; .name is only a label. */
static const devcrypto_algorithm_t alg = {
    .name = "mini-virtio-aes-cbc", .type = CRYPTO_AES_CBC,
    .cipher = { .params = { .minkeysize = 16, .maxkeysize = 32, .ivsize = AES_BLOCK, .blocksize = AES_BLOCK },
                .ops = { cbc_init, cbc_encrypt, cbc_decrypt } },
    .init = alg_init, .uninit = alg_uninit,
};

static int plugin_init(const char *opts) {
    (void)opts;
    if (vc_open(0) != 0) {                   /* check only: see ensure_open() */
        devcrypto_error("mini: virtio-crypto device not available");
        return EIO;
    }
    vc_close();
    int r = devcrypto_plugin_register_algorithm(&alg);
    if (r != EOK) return r;
    devcrypto_info("mini: registered %s", alg.name);
    return EOK;
}

static void plugin_uninit(void) {
    vc_close();                              /* destroys our device sessions */
}

devcrypto_plugin_ops_t devcrypto_plugin_ops = {
    .version = DEVCRYPTO_PLUGIN_VERSION,
    .init    = plugin_init,
    .uninit  = plugin_uninit,
};
```

`plugin_init` opens and closes the device once, so `devcrypto` fails at start-up with a clear message if the device is missing, but it does not keep the device (see the pitfall box two steps back). `plugin_uninit` calls `vc_close()`, which destroys the device sessions: QEMU's device keeps sessions, keys included, until they are destroyed.

## Write a client
Duration: 10:00

The client knows nothing about virtio: it opens `/dev/crypto`, creates a session for `CRYPTO_AES_CBC` and sends requests. It checks the result against the NIST SP 800-38A F.2.1 / F.2.2 example.

Create `cbc-client.c`:

<!-- file: cbc-client.c -->
```c
/* cbc-client.c - vHSM for QNX codelab: use AES-CBC through /dev/crypto.
 *
 * Encrypts and decrypts the NIST SP 800-38A F.2.1 / F.2.2 example (AES-128-CBC,
 * 4 blocks) with the standard cryptodev ioctls. It does not know or care which
 * plugin devcrypto loaded. Runs as a normal user. Link with -ldevcr-ioctl.
 *
 * Copyright 2026 Aditya. SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <crypto/cryptodev.h>

static const uint8_t key[16] = { 0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                 0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c };
static const uint8_t iv[16]  = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f };
static const uint8_t pt[64] = {
    0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96, 0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
    0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c, 0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
    0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11, 0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef,
    0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17, 0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10 };
static const uint8_t ct[64] = {
    0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46, 0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d,
    0x50, 0x86, 0xcb, 0x9b, 0x50, 0x72, 0x19, 0xee, 0x95, 0xdb, 0x11, 0x3a, 0x91, 0x76, 0x78, 0xb2,
    0x73, 0xbe, 0xd6, 0xb8, 0xe3, 0xc1, 0x74, 0x3b, 0x71, 0x16, 0xe6, 0x9e, 0x22, 0x22, 0x95, 0x16,
    0x3f, 0xf1, 0xca, 0xa1, 0x68, 0x1f, 0xac, 0x09, 0x12, 0x0e, 0xca, 0x30, 0x75, 0x86, 0xe1, 0xa7 };

static int do_crypt(int fd, uint32_t ses, int op, const uint8_t *src, uint8_t *dst, uint32_t len) {
    struct crypt_op c;
    memset(&c, 0, sizeof c);
    c.ses = ses; c.op = (uint16_t)op; c.len = len;
    c.src = (uint8_t *)src; c.dst = dst; c.iv = (uint8_t *)iv;   /* always pass the IV */
    return ioctl(fd, CIOCCRYPT, &c) == -1 ? errno : 0;
}

int main(void) {
    int fd = open("/dev/crypto", O_RDWR);
    if (fd == -1) { perror("open /dev/crypto (is devcrypto running?)"); return 2; }

    struct session_op s;
    memset(&s, 0, sizeof s);
    s.cipher = CRYPTO_AES_CBC;                   /* the id the plugin registered */
    s.key = (uint8_t *)key;
    s.keylen = sizeof key;
    if (ioctl(fd, CIOCGSESSION, &s) == -1) { perror("CIOCGSESSION"); return 1; }

    uint8_t out[64], back[64];
    int e1 = do_crypt(fd, s.ses, COP_ENCRYPT, pt, out, sizeof pt);
    int e2 = do_crypt(fd, s.ses, COP_DECRYPT, ct, back, sizeof ct);
    int ok1 = !e1 && memcmp(out, ct, sizeof ct) == 0;
    int ok2 = !e2 && memcmp(back, pt, sizeof pt) == 0;
    printf("[%s] NIST SP 800-38A F.2.1 AES-128-CBC encrypt%s%s\n", ok1 ? "PASS" : "FAIL",
           e1 ? ": " : "", e1 ? strerror(e1) : "");
    printf("[%s] NIST SP 800-38A F.2.2 AES-128-CBC decrypt%s%s\n", ok2 ? "PASS" : "FAIL",
           e2 ? ": " : "", e2 ? strerror(e2) : "");

    uint32_t ses = s.ses;
    ioctl(fd, CIOCFSESSION, &ses);
    close(fd);
    return ok1 && ok2 ? 0 : 1;
}
```

> **Note:** Always pass an IV in `CIOCCRYPT` for CBC, even when you mean "continue the chain": the request's IV is what the plugin's cipher `init` receives.

## Build
Duration: 5:00

Create a `Makefile` next to the two files:

<!-- file: Makefile -->
```makefile
# vHSM for QNX codelab: a minimal devcrypto plugin + client.
# Run from bash with the SDP environment sourced:
#   bash -c 'source ~/qnx800/qnxsdp-env.sh && make'
CC     = qcc -Vgcc_ntox86_64
CFLAGS = -Wall -Wextra -O2 -g -I../..

all: mini-plugin.so cbc-client

# The plugin: our code + the virtio-crypto driver library, as a shared object devcrypto loads
mini-plugin.so: mini-plugin.c ../../vcrypto.c ../../vcrypto.h
	$(CC) $(CFLAGS) -shared -fPIC -o $@ mini-plugin.c ../../vcrypto.c -lpci

# The client: only the standard cryptodev API (libdevcr-ioctl forwards the ioctls to devcrypto)
cbc-client: cbc-client.c
	$(CC) $(CFLAGS) -o $@ $< -ldevcr-ioctl

clean:
	rm -f mini-plugin.so cbc-client

.PHONY: all clean
```

Build both with the SDP environment:

```bash
bash -c 'source ~/qnx800/qnxsdp-env.sh && make'
```

You should get `mini-plugin.so` and `cbc-client` with no warnings. The client links `libdevcr-ioctl`, which forwards the cryptodev `ioctl()` calls to `devcrypto`.

## Load the plugin and run the client
Duration: 5:00

1. Stop the `devcrypto` you started earlier, if any: it keeps the plugin file mapped, so the copy would fail. The project's helper `tools/vhsm-ctl.sh` records the pid of every `devcrypto` it starts and stops exactly those processes, never others by name. (The first time there is nothing to stop.) Then copy the files and the helper:

   ```bash
   ssh qnxuser@<vm-ip> 'sh /tmp/vhsm-ctl.sh stop 2>/dev/null; true'
   scp mini-plugin.so cbc-client ../../tools/vhsm-ctl.sh qnxuser@<vm-ip>:/tmp/
   ```

2. Start `devcrypto` with your plugin through the helper. It runs `devcrypto` as root (the plugin owns a PCI device) with its stdio detached, so it does not keep your ssh session open, and records its pid:

   ```bash
   ssh qnxuser@<vm-ip> 'sh /tmp/vhsm-ctl.sh start /tmp/mini-plugin.so'
   ```

3. Run the client as the normal user:

   ```bash
   ssh qnxuser@<vm-ip> /tmp/cbc-client
   ```

   ```
   [PASS] NIST SP 800-38A F.2.1 AES-128-CBC encrypt
   [PASS] NIST SP 800-38A F.2.2 AES-128-CBC decrypt
   ```

4. Look at the plugin's log lines:

   ```bash
   ssh qnxuser@<vm-ip> 'sudo slog2info | grep mini:'
   ```

   You should see `mini: registered mini-virtio-aes-cbc` at start-up and `mini: device opened (MSI-X)` after the first client request.

5. Stop your `devcrypto` when you are done (the helper stops the recorded pid and waits until it has exited):

   ```bash
   ssh qnxuser@<vm-ip> 'sh /tmp/vhsm-ctl.sh stop'
   ```

## Troubleshooting
Duration: 5:00

| Symptom | Cause and fix |
|---|---|
| `open /dev/crypto: No such file or directory` | `devcrypto` is not running, or exited at start-up: check `sudo slog2info` for `virtio-crypto device not available`. |
| `devcrypto` exits at once | The device is missing from the VM (check `sudo pci-tool -v`), or `devcrypto` was not started as root. |
| `scp: ... Failure` when copying the plugin | A running `devcrypto` still has it mapped: stop it first with `sh /tmp/vhsm-ctl.sh stop`. |
| `CIOCGSESSION: Invalid argument` | Key length outside 16-32 bytes, or no plugin registered `CRYPTO_AES_CBC`. |
| ssh never returns after starting `devcrypto` | Its stdio is still attached: start it through `vhsm-ctl.sh start` (or yourself with `</dev/null >/dev/null 2>&1`). |
| Another process can attach the device while `devcrypto` runs | The plugin claimed the device in `init`; claim it on first use instead (pitfall box above). |

## Where to go next
Duration: 3:00

The full plugin in the vHSM for QNX project (`devcrypto-virtio.c`) builds on the same structure and adds:

- **AES-ECB and AES-CMAC**: CMAC is built from the device's ECB and CBC.
- **A device-session cache**: the device has a fixed number of sessions, so the plugin evicts the least recently used ones and their owners recreate them transparently.
- **Recovery**: after a device error it resets the device and retries with the key it kept.
- **Threads**: several threads can use one client session safely (per-request state is kept per thread).
- **Supervision**: `devcrypto` under QNX's System Launch and Monitor (SLM), restarted automatically if it dies, with clients reconnecting.

The project's `docs/WALKTHROUGH.md` explains each of these.

### About this codelab

The code and text were developed with help from an AI coding assistant (Claude Code), and every step was dry-run on a QNX 8.0 QEMU target.
