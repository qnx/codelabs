id: hot-reloadable-safety-filters-ubpf
title: Hot-Reloadable Safety Filters on QNX 8.0 with uBPF and Resource Managers
summary: Build a resource manager that decides every CAN frame with a small eBPF program, then replace that program while the system runs. You stage it over devctl, the gate proves it against its own test vectors, and a commit swaps it in between two messages.
categories: Real-Time & Safety, Porting & Open Source
tags: advanced
platforms: QEMU
published: 2026-12-09
featured: false
status: published
authors: kketchup777-cpu
feedback_link: https://github.com/qnx/codelabs/issues


# Hot-Reloadable Safety Filters on QNX 8.0 with uBPF and Resource Managers

## Overview
Duration: 3:00

> **How this codelab was checked.** `codelab/test.sh` runs the host walkthrough. The QNX programs (`can-gate`, `cg-ctl`, `cg-send`, `cg-ham-arm`) were compiled from these sources with this tutorial's Makefile and `qcc` from QNX SDP 8.0, for `x86_64` and `aarch64le`, with no compiler warnings. The `aarch64le` build then ran on a QNX 8.0 QEMU `virt` image made with `mkqnximage --type=qemu --arch=aarch64le --secpol=no`. The outputs shown in "Run the gate and reload it live" and "Survive a crash with HAM" are what that run printed, with process IDs replaced by names such as `PID`. In that run the programs and bundles were placed in the image and copied to `/tmp` from there, so the SSH copy commands were not used. The security-policy step was **not** run with the `cg-*` tools.

A vehicle gateway decides which CAN frames get through. Its rules change more often than its code does: a new
steering limit, a new ID to block, or an attack seen last week. On most systems a rule change means a rebuild, a
redeploy and a restart.

In this codelab you build **`can-gate`**, a QNX resource manager that decides every frame with a small **eBPF**
program run by the **uBPF** interpreter (Apache-2.0). You replace that program while the gate runs:

```text
 cg-send (chassis)      ──write()──►  /dev/can-gate/in/chassis       ┐
 cg-send (infotainment) ──write()──►  /dev/can-gate/in/infotainment  ├─►  can-gate ──► uBPF filter ──► PASS / DROP
 cg-ctl stage / commit  ──devctl()─►  /dev/can-gate/ctl              ┘     (one dispatch thread)
```

The steps you'll go through:

1. Write a steering-torque filter in C and compile it to eBPF.
2. Test it on your host with the same interpreter the target will run.
3. Port uBPF to QNX 8.0: one header shim, one generated header and a two-line upstream fix.
4. Write the gate. Each frame arrives as a `write()`, and the path the client opened tells the gate where the frame
   came from.
5. Reload over `devctl()`. **STAGE** checks the bundle and runs its golden test vectors; **COMMIT** swaps the filter between two messages.
6. Set up a **HAM** restart test and check whether the new process restores its filter.
7. Define a **security policy** and test which client types may send, stage or commit.

> aside positive
>
> **Signed gateway evidence, not a `cg-ctl` result.** Here `cg-ctl` stages and commits unsigned `.cgb` bundles using upstream uBPF. The main project's `sgctl` loads signed `SGSEALv1` policies into its own interpreter. In T3, HAM restarted that signed gateway on a copied development guest; it restored the same CAN policy and stayed latched until admin clear. In T4, on a separate enforcing IFS, both producers wrote their own ingress, admin read the control node, and all six forbidden opens returned `EPERM`. A later unified secure-IFS run (T34) put both on one image. The [target evidence](https://github.com/kketchup777-cpu/qnx-bpf-gate/blob/main/tests/target/EVIDENCE.md) describes those runs. None of them used this tutorial's `cg-*` tools. The tools and bundles are not interchangeable; run only one gateway at a time because both attach `/dev/can-gate`.

### What you'll learn

- How a resource manager learns a client's identity from the connection rather than from the data
- How to move a variable-size payload through `devctl()` with `__DIOTF` and `resmgr_msgget()`
- Why one dispatch thread makes a hot swap safe without locks
- How to make a plug-in fail closed: instruction limits, bounds checks, malformed results
- How to restart a service with `ham` and how to gate operations with `secpol_check_permission()`

### What you'll need

- QNX SDP 8.0 with a QNX Everywhere licence ([get one here](https://qnx.github.io/codelabs/get-non-commercial-qnx-license/)),
  `qcc` and `mkqnximage`, plus the **Security - Security Policy - Support** package for the last step
- A QNX 8.0 QEMU image from `mkqnximage` (`x86_64` with KVM on Linux, or `aarch64le` on an Arm host); you can log in
  over SSH
- On the host: `git`, `python3`, a C compiler, and **clang with the BPF target**. Ubuntu's `clang` and Homebrew's
  `llvm` include it; Apple's Xcode clang does not. On Debian/Ubuntu install `libssl-dev` for the OpenSSL headers and `libcrypto` used by the host walkthrough.
- About 85 minutes

> aside negative
>
> **About measurements.** Everything this codelab prints is a decision or a count produced by code you wrote: frames
> passed, frames dropped, bundles rejected. It doesn't time anything. If you extend it, keep it that way when you
> publish: the QNX Everywhere licence (section 4.6(i)) doesn't allow publishing performance or functional evaluations
> of QNX software.

## Set up the lab
Duration: 8:00

Create a working folder and get uBPF at a fixed commit, so your build matches this codelab:

```bash
mkdir -p ~/can-gate-lab && cd ~/can-gate-lab
mkdir -p include gate tools host filters compat patches build
git clone https://github.com/iovisor/ubpf
git -C ubpf checkout 59f74ef200ccb346a9d6e0b67bfc361f8afea12e
```

You don't need uBPF's submodules or its CMake build. You'll compile eight of its source files directly.

Check that your clang can produce eBPF:

```bash
clang -print-targets | grep -i bpf
```

```text
    bpf        - BPF (host endian)
    bpfeb      - BPF (big endian)
    bpfel      - BPF (little endian)
```

If nothing is printed on macOS, use `$(brew --prefix llvm)/bin/clang` and `llvm-objcopy` from the same folder, or
run the filter build inside an Ubuntu container (`apt install clang llvm`).

Finally, make sure the SDP environment works in the shell you'll use for target builds:

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V 2>&1 | head -3
```

## Design the contract
Duration: 5:00

Three small structures are the whole interface. Put them in `include/cangate.h`; the gate, the tools **and the
filters** include the same file.

- **`struct cg_frame`** (16 bytes) is what a client writes: CAN ID, length, flags, a sequence number and 8 data
  bytes.
- **`struct cg_ctx`** (32 bytes) is the only memory a filter can read. The gate builds it for each frame. Its
  `ingress` field comes from **the path the client opened**, never from the frame, so a sender can't claim to be the
  chassis by writing a chassis-looking frame.
- **The verdict** is the filter's 64-bit return value: bits 0–7 are `CG_DROP` (0) or `CG_PASS` (1), bits 8–15 are a
  rule number. Any other value is treated as DROP.

A filter reaches the gate inside a **bundle**: a 224-byte header (name, version, SHA-256 of the code and of the
tests, instruction limit), the eBPF code, and **golden vectors**. Each vector is a `cg_ctx` together with the
verdict the author promises for it. The gate runs every vector before the filter sees a real frame.

```c
/* cangate.h - shared by the gate, the tools and the filters (ABI v1). */
#ifndef CANGATE_H
#define CANGATE_H
#include <stdint.h>

#define CG_ABI_VERSION          1u
#define CG_MAX_FRAMES_PER_WRITE 64u
#define CG_MAX_INSN_LIMIT       4096u
#define CG_MAX_CODE             32768u
#define CG_MAX_VECTORS          64u
#define CG_MAX_BUNDLE           65536u

enum { CG_PORT_CHASSIS = 1, CG_PORT_INFOTAINMENT = 2 };
#define CG_FF_RTR 0x01u

struct cg_frame {               /* 16 bytes: what a client write()s */
    uint32_t can_id;
    uint8_t  dlc;
    uint8_t  flags;
    uint16_t seq;
    uint8_t  data[8];
};

struct cg_ctx {                 /* 32 bytes: the only memory a filter can read */
    uint32_t can_id;
    uint8_t  dlc;
    uint8_t  flags;
    uint8_t  ingress;           /* from the path the client opened, never from the frame */
    uint8_t  latched;
    uint8_t  data[8];
    uint32_t seq;
    uint32_t window_count;
    uint64_t filter_version;
};

#define CG_DROP 0u
#define CG_PASS 1u
#define CG_VERDICT(v, rule) ((uint64_t)(v) | ((uint64_t)(rule) << 8))

#ifndef __bpf__                 /* everything below is for the gate and the tools, not for filters */
struct cg_vector { struct cg_ctx ctx; uint64_t expect; };          /* 40 bytes */

struct cg_bundle_hdr {          /* 224 bytes; the first 128 are what a signature covers */
    char     magic[4];          /* "CGB1" */
    uint16_t abi_version;
    uint16_t hdr_len;           /* 128 */
    uint32_t code_len;
    uint16_t vec_count;
    uint16_t vec_len;           /* 40 */
    uint32_t insn_limit;
    uint32_t helper_mask;       /* must be 0 */
    uint64_t filter_version;
    uint8_t  code_sha256[32];
    uint8_t  vec_sha256[32];
    uint8_t  key_id[8];
    char     name[24];
    uint8_t  sig_alg;           /* 0 = unsigned development bundle */
    uint8_t  sig_reserved;
    uint16_t sig_len;
    uint8_t  sig[92];
};

enum cg_reason {
    CG_OK = 0, CG_E_MAGIC, CG_E_ABI, CG_E_LEN, CG_E_DIGEST, CG_E_KEY, CG_E_SIG, CG_E_ROLLBACK,
    CG_E_HELPER, CG_E_LOAD, CG_E_VECTOR_MISMATCH, CG_E_VECTOR_FAULT, CG_E_VECTOR_ONESIDED,
    CG_E_STALE_EPOCH, CG_E_NOT_STAGED, CG_E_NO_FILTER, CG_E_UNSIGNED
};

struct cg_stage_result { uint32_t reason; uint32_t vec_index; uint64_t got; uint64_t expect; };
struct cg_commit       { uint64_t expect_commit_epoch; uint64_t expect_staged_version; };

struct cg_filter_id { uint64_t version; uint8_t code_sha256[32]; uint8_t key_id[8]; char name[24];
                      uint32_t insn_count; uint32_t insn_limit; };
struct cg_info {
    uint32_t abi_version; uint8_t state; uint8_t latch_cause; uint8_t lkg_source; uint8_t build_flags;
    uint64_t boot_epoch; uint64_t commit_epoch;
    struct cg_filter_id active, staged;
    uint32_t gate_pid; uint32_t reserved;
};
enum { CG_S_EMPTY = 0, CG_S_ACTIVE = 1, CG_S_LATCHED = 2 };

enum { CG_C_DECISIONS, CG_C_PASS, CG_C_DROP_FILTER, CG_C_DROP_MALFORMED, CG_C_DROP_RATE, CG_C_DROP_LATCHED,
       CG_C_DROP_VMFAULT, CG_C_DROP_BADVERDICT, CG_C_STAGE_OK, CG_C_STAGE_REJECT, CG_C_COMMIT, CG_C_ROLLBACK,
       CG_C_LATCH, CG_C_UNLATCH, CG_C_EPERM };
struct cg_counters {
    uint32_t abi_version; uint32_t n_global; uint64_t boot_epoch;
    uint64_t g[32];
    uint64_t port[4][4];            /* [ingress][0 rx, 1 pass, 2 drop, 3 reserved] */
    uint64_t stage_reject_by_reason[32];
};

_Static_assert(sizeof(struct cg_frame) == 16, "cg_frame");
_Static_assert(sizeof(struct cg_ctx) == 32, "cg_ctx");
_Static_assert(sizeof(struct cg_vector) == 40, "cg_vector");
_Static_assert(sizeof(struct cg_bundle_hdr) == 224, "cg_bundle_hdr");
_Static_assert(sizeof(struct cg_info) == 192, "cg_info");
_Static_assert(sizeof(struct cg_counters) == 656, "cg_counters");

#ifdef __QNXNTO__
#include <devctl.h>
#define CG_DCMD_GET_INFO     __DIOF (_DCMD_MISC, 0x40, struct cg_info)
#define CG_DCMD_GET_COUNTERS __DIOF (_DCMD_MISC, 0x41, struct cg_counters)
#define CG_DCMD_STAGE        __DIOTF(_DCMD_MISC, 0x43, struct cg_bundle_hdr)
#define CG_DCMD_COMMIT       __DIOTF(_DCMD_MISC, 0x44, struct cg_commit)
#endif
#endif /* !__bpf__ */
#endif
```

> aside positive
>
> **Why no padding, pointers or floats?** The same bytes cross three compilers (`qcc`, host `cc`, `clang -target bpf`)
> and a Python script. Fixed-size little-endian integers lay out the same everywhere, and the `_Static_assert`
> lines make a mistake a compile error instead of a corrupted frame.

## Write a filter and test it on your host
Duration: 10:00

The filter is plain C with one function. `steer_guard` lets only the chassis port command steering torque, and only
within ±3.00 Nm:

```c
#include "cangate.h"
#define STEER_TORQUE_ID   0x120u
#define TORQUE_LIMIT_CNM  300   /* +/-3.00 Nm, centi-newton-metres */
uint64_t steer_guard(const struct cg_ctx *c)
{
    if (c->can_id != STEER_TORQUE_ID)
        return CG_VERDICT(CG_PASS, 0);
    if (c->ingress != CG_PORT_CHASSIS)          /* rule 1: steering torque only from chassis */
        return CG_VERDICT(CG_DROP, 1);
    if (c->dlc < 2)                              /* rule 3: short frame */
        return CG_VERDICT(CG_DROP, 3);
    int16_t t = (int16_t)(c->data[0] | (c->data[1] << 8));
    if (t > TORQUE_LIMIT_CNM || t < -TORQUE_LIMIT_CNM)  /* rule 2: envelope */
        return CG_VERDICT(CG_DROP, 2);
    return CG_VERDICT(CG_PASS, 0);
}
```

There's also an older, more lenient filter, the one you'll replace. It only checks that a steering frame is long
enough:

```c
/* v1, the "legacy" filter: it only checks that a steering frame is long enough. */
#include "cangate.h"
#define STEER_TORQUE_ID 0x120u
uint64_t shape_only(const struct cg_ctx *c)
{
    if (c->can_id == STEER_TORQUE_ID && c->dlc < 2)
        return CG_VERDICT(CG_DROP, 3);
    return CG_VERDICT(CG_PASS, 0);
}
```

Compile both to raw eBPF. `-target bpf` produces an ELF object, and `llvm-objcopy` extracts the instructions:

```bash
for f in shape_only steer_guard; do
  clang -O2 -target bpf -ffreestanding -Iinclude -c filters/$f.c -o build/$f.o
  llvm-objcopy -O binary --only-section=.text build/$f.o build/$f.bin
done
ls -l build/*.bin
```

`steer_guard.bin` is 168 bytes (21 instructions). The bundle carries raw instructions, so the filter must not need
relocations: no global variables, no maps, no helper calls.

The sizes and digests in this codelab are those of the reference bytecode listed in the project's
[`codelab/filters/prebuilt/SHA256SUMS`](https://github.com/kketchup777-cpu/qnx-bpf-gate/blob/main/codelab/filters/prebuilt/SHA256SUMS). Another clang release can emit
different instructions. Homebrew's LLVM 21, for example, emits 19 instructions for `steer_guard` and 7 for
`shape_only`. Your digests then differ from the ones shown here, but the host walkthrough prints the same decisions.

### Golden vectors

Each filter ships with its own tests. Put these in `filters/steer_guard.json`; note that the envelope is tested from
both sides of both edges:

```json
[
  {"note": "+3.00 Nm, inside",            "can_id": "0x120", "dlc": 2, "ingress": 1, "torque_cnm":  300, "expect": "PASS"},
  {"note": "+3.01 Nm, outside",           "can_id": "0x120", "dlc": 2, "ingress": 1, "torque_cnm":  301, "expect": "DROP:2"},
  {"note": "-3.00 Nm, inside",            "can_id": "0x120", "dlc": 2, "ingress": 1, "torque_cnm": -300, "expect": "PASS"},
  {"note": "-3.01 Nm, outside",           "can_id": "0x120", "dlc": 2, "ingress": 1, "torque_cnm": -301, "expect": "DROP:2"},
  {"note": "spoof from infotainment",     "can_id": "0x120", "dlc": 2, "ingress": 2, "torque_cnm":   10, "expect": "DROP:1"},
  {"note": "short steering frame",        "can_id": "0x120", "dlc": 1, "ingress": 1, "torque_cnm":   10, "expect": "DROP:3"},
  {"note": "other ID from infotainment",  "can_id": "0x3E0", "dlc": 8, "ingress": 2,                     "expect": "PASS"}
]
```

And `filters/shape_only.json`:

```json
[
  {"note": "spoof from infotainment passes (v1 does not look at the port)", "can_id": "0x120", "dlc": 2, "ingress": 2, "torque_cnm": 900, "expect": "PASS"},
  {"note": "short steering frame",                                          "can_id": "0x120", "dlc": 1, "ingress": 1, "torque_cnm": 10,  "expect": "DROP:3"}
]
```

The gate refuses a vector set that only expects PASS or only expects DROP. A filter that returns the same answer
every time could never fail its own tests.

### Build the bundles

`host/mkbundle.py` packs code and vectors into a development bundle (unsigned):

```python
#!/usr/bin/env python3
"""mkbundle.py - build an unsigned development bundle (CGB1): header + eBPF code + golden vectors.

usage: mkbundle.py CODE.bin VECTORS.json NAME VERSION OUT.cgb [--insn-limit N]
"""
import argparse, hashlib, json, re, struct, sys

CTX = struct.Struct("<IBBBB8sIIQ")                       # struct cg_ctx, 32 bytes
HDR = struct.Struct("<4sHHIHHIIQ32s32s8s24s")             # signed part of struct cg_bundle_hdr, 128 bytes
SIG = struct.Struct("<BBH92s")                            # signature trailer, 96 bytes

def ctx(v):
    if "torque_cnm" in v:                                 # DemoEV.SteerTorqueReq: int16, little-endian, centi-Nm
        data = struct.pack("<h", v["torque_cnm"])
    else:
        data = bytes(v.get("data", []))
    return CTX.pack(int(str(v["can_id"]), 0), v["dlc"], 0, v["ingress"], 0, data.ljust(8, b"\0"), 0, 0, 0)

def verdict(s):                                           # "PASS" or "DROP:<rule>"
    kind, _, rule = s.partition(":")
    return {"DROP": 0, "PASS": 1}[kind] | (int(rule or 0) << 8)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("code"); ap.add_argument("vectors"); ap.add_argument("name")
    ap.add_argument("version", type=int); ap.add_argument("out")
    ap.add_argument("--insn-limit", type=int, default=1024)
    a = ap.parse_args()
    code = open(a.code, "rb").read()
    vecs = json.load(open(a.vectors))
    if not re.fullmatch(r"[a-z0-9_]{1,23}", a.name):
        sys.exit("name must match [a-z0-9_]{1,23}")
    if len(code) == 0 or len(code) % 8:
        sys.exit("code must be whole eBPF instructions; did llvm-objcopy pick the right section?")
    body = b"".join(ctx(v) + struct.pack("<Q", verdict(v["expect"])) for v in vecs)
    hdr = HDR.pack(b"CGB1", 1, 128, len(code), len(vecs), 40, a.insn_limit, 0, a.version,
                   hashlib.sha256(code).digest(), hashlib.sha256(body).digest(), bytes(8), a.name.encode())
    trailer = SIG.pack(0, 0, 0, bytes(92))                # sig_alg 0: unsigned development bundle
    open(a.out, "wb").write(hdr + trailer + code + body)
    print(f"{a.out}: {a.name} v{a.version}, {len(code)//8} insns, {len(vecs)} vectors, "
          f"code sha256 {hashlib.sha256(code).hexdigest()[:16]}")

if __name__ == "__main__":
    main()
```

```bash
python3 host/mkbundle.py build/shape_only.bin  filters/shape_only.json  shape_only  1 build/shape_only.cgb
python3 host/mkbundle.py build/steer_guard.bin filters/steer_guard.json steer_guard 2 build/steer_guard.cgb
```

```text
build/shape_only.cgb: shape_only v1, 8 insns, 2 vectors, code sha256 d358635170f29620
build/steer_guard.cgb: steer_guard v2, 21 insns, 7 vectors, code sha256 e269ac5b8b6a62d2
```

### The gate's core

The decision logic and the stage/commit protocol live in `gate/gate_core.c`. It uses no QNX headers, so you can run
it on your host first. Read the numbered comments in `cg_core_stage()` from top to bottom: the checks run in that
order, cheapest first, and **no filter code runs until both digests match**. (Number 3, a trusted-key check, arrives
with signatures in "Going further".)

```c
#ifndef GATE_CORE_H
#define GATE_CORE_H
#include <stddef.h>
#include "cangate.h"
int  cg_sha256(const void *p, size_t n, uint8_t out[32]);          /* qcrypto on QNX */
void cg_core_init(void);                                            /* loads the last good bundle, if any */
int  cg_core_stage(const uint8_t *bundle, size_t len, struct cg_stage_result *res);
int  cg_core_commit(const struct cg_commit *c, uint64_t *new_epoch);
uint8_t cg_core_decide(uint8_t ingress, const struct cg_frame *f, uint8_t *rule);
void cg_core_info(struct cg_info *out);
void cg_core_counters(struct cg_counters *out);
void cg_core_count_eperm(void);
#endif
```

```c
/* gate_core.c - the gate's decisions and its stage/commit protocol. No QNX headers: it builds on the host too. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ubpf.h>
#include "gate_core.h"

struct filter {
    struct ubpf_vm *vm;
    struct cg_filter_id id;
    uint8_t *bundle;                /* kept so a commit can save it as the last good bundle */
    size_t   bundle_len;
};

static struct filter active, staged;
static uint64_t commit_epoch, boot_epoch;
static struct cg_counters ctr;

static int quiet(FILE *f, const char *fmt, ...) { (void)f; (void)fmt; return 0; }

static const char *lkg_path(void)
{
    const char *p = getenv("CG_LKG_PATH");
    return p ? p : "/dev/shmem/can-gate.lkg";
}

static void filter_free(struct filter *f)
{
    if (f->vm) ubpf_destroy(f->vm);
    free(f->bundle);
    memset(f, 0, sizeof *f);
}

/* 0 = clean verdict in *out, -1 = VM fault (instruction limit, bounds), -2 = malformed verdict in *out */
static int run(struct ubpf_vm *vm, const struct cg_ctx *c, uint64_t *out)
{
    struct cg_ctx copy = *c;        /* the filter gets a private copy */
    uint64_t r = 0;
    if (ubpf_exec(vm, &copy, sizeof copy, &r) != 0) return -1;
    *out = r;
    if ((r >> 16) != 0 || (r & 0xff) > CG_PASS) return -2;
    return 0;
}

static int name_ok(const char n[24])
{
    if (n[0] == '\0') return 0;
    for (int i = 0; i < 24; i++) {
        if (n[i] == '\0') { for (; i < 24; i++) if (n[i] != '\0') return 0; return 1; }
        if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= '0' && n[i] <= '9') || n[i] == '_')) return 0;
    }
    return 0;                       /* 24 characters and no terminator */
}

static int reject(struct cg_stage_result *res, int code)
{
    res->reason = (uint32_t)code;
    ctr.g[CG_C_STAGE_REJECT]++;
    ctr.stage_reject_by_reason[code & 31]++;
    return code;
}

int cg_core_stage(const uint8_t *buf, size_t len, struct cg_stage_result *res)
{
    const struct cg_bundle_hdr *h = (const struct cg_bundle_hdr *)buf;
    memset(res, 0, sizeof *res);

    /* 1-2: shape. Cheap checks first; nothing runs before the digests match. */
    if (len < sizeof *h)                                    return reject(res, CG_E_LEN);
    if (memcmp(h->magic, "CGB1", 4) != 0)                   return reject(res, CG_E_MAGIC);
    if (h->abi_version != CG_ABI_VERSION)                   return reject(res, CG_E_ABI);
    if (h->hdr_len != 128 || h->vec_len != sizeof(struct cg_vector) || !name_ok(h->name))
                                                            return reject(res, CG_E_LEN);
    if (h->code_len == 0 || h->code_len % 8 || h->code_len > CG_MAX_CODE) return reject(res, CG_E_LEN);
    if (h->vec_count < 2 || h->vec_count > CG_MAX_VECTORS)  return reject(res, CG_E_LEN);
    if (h->insn_limit == 0 || h->insn_limit > CG_MAX_INSN_LIMIT) return reject(res, CG_E_LEN);
    if (len != sizeof *h + h->code_len + (size_t)h->vec_count * sizeof(struct cg_vector))
                                                            return reject(res, CG_E_LEN);

    const uint8_t *code = buf + sizeof *h;
    const struct cg_vector *vec = (const struct cg_vector *)(code + h->code_len);
    uint8_t d[32];

    /* 4: integrity of code and tests */
    if (cg_sha256(code, h->code_len, d) != 0 || memcmp(d, h->code_sha256, 32) != 0) return reject(res, CG_E_DIGEST);
    if (cg_sha256(vec, h->vec_count * sizeof *vec, d) != 0 || memcmp(d, h->vec_sha256, 32) != 0)
                                                            return reject(res, CG_E_DIGEST);
    /* 5: this codelab accepts development bundles only; signatures are in "Going further" */
    if (h->sig_alg != 0)                                    return reject(res, CG_E_SIG);
    /* 6-7: policy */
    if (h->filter_version <= active.id.version)             return reject(res, CG_E_ROLLBACK);
    if (h->helper_mask != 0)                                return reject(res, CG_E_HELPER);

    /* 8: the tests must be able to fail in both directions (checked before a VM is even created) */
    int pass = 0, drop = 0;
    for (unsigned i = 0; i < h->vec_count; i++) {
        if ((vec[i].expect & 0xff) == CG_PASS) pass++; else drop++;
    }
    if (!pass || !drop)                                     return reject(res, CG_E_VECTOR_ONESIDED);

    /* 9: load into a fresh VM, interpreter only */
    struct ubpf_vm *vm = ubpf_create();
    char *err = NULL;
    if (!vm)                                                return reject(res, CG_E_LOAD);
    ubpf_set_error_print(vm, quiet);
    ubpf_set_instruction_limit(vm, h->insn_limit, NULL);
    if (ubpf_load(vm, code, h->code_len, &err) != 0) {
        free(err);
        ubpf_destroy(vm);
        return reject(res, CG_E_LOAD);
    }

    /* 10: every golden vector must give exactly the expected verdict */
    for (unsigned i = 0; i < h->vec_count; i++) {
        struct cg_ctx c = vec[i].ctx;
        uint64_t got = 0;
        c.filter_version = h->filter_version;
        int rc = run(vm, &c, &got);
        if (rc != 0 || got != vec[i].expect) {
            res->vec_index = i;
            res->got = got;
            res->expect = vec[i].expect;
            ubpf_destroy(vm);
            return reject(res, rc == -1 ? CG_E_VECTOR_FAULT : CG_E_VECTOR_MISMATCH);
        }
    }

    /* 11: replace whatever was staged before */
    uint8_t *copy = malloc(len);
    if (!copy) { ubpf_destroy(vm); return reject(res, CG_E_LOAD); }
    memcpy(copy, buf, len);
    filter_free(&staged);
    staged.vm = vm;
    staged.bundle = copy;
    staged.bundle_len = len;
    staged.id.version = h->filter_version;
    memcpy(staged.id.code_sha256, h->code_sha256, 32);
    memcpy(staged.id.key_id, h->key_id, 8);
    memcpy(staged.id.name, h->name, 24);
    staged.id.insn_count = h->code_len / 8;
    staged.id.insn_limit = h->insn_limit;
    ctr.g[CG_C_STAGE_OK]++;
    return CG_OK;
}

static void save_lkg(const struct filter *f)
{
    /* Written in place. A gate killed halfway leaves a torn file, and cg_core_init() rejects it,
       because a saved bundle goes through every stage check again. */
    FILE *fp = fopen(lkg_path(), "wb");
    if (!fp) return;
    if (fwrite(f->bundle, 1, f->bundle_len, fp) != f->bundle_len) {
        fclose(fp);
        remove(lkg_path());
        return;
    }
    fclose(fp);
}

int cg_core_commit(const struct cg_commit *c, uint64_t *new_epoch)
{
    if (!staged.vm) return CG_E_NOT_STAGED;
    if (c->expect_commit_epoch != commit_epoch || c->expect_staged_version != staged.id.version)
        return CG_E_STALE_EPOCH;
    filter_free(&active);
    active = staged;                    /* the swap: one assignment, between two messages */
    memset(&staged, 0, sizeof staged);
    *new_epoch = ++commit_epoch;
    ctr.g[CG_C_COMMIT]++;
    save_lkg(&active);
    return CG_OK;
}

uint8_t cg_core_decide(uint8_t ingress, const struct cg_frame *f, uint8_t *rule)
{
    *rule = 0;
    ctr.g[CG_C_DECISIONS]++;
    ctr.port[ingress & 3][0]++;
    uint8_t v = CG_DROP;
    if (f->dlc > 8 || (f->flags & ~CG_FF_RTR) != 0) {
        ctr.g[CG_C_DROP_MALFORMED]++;
    } else if (!active.vm) {
        ctr.g[CG_C_DROP_LATCHED]++;     /* no filter yet: fail closed */
    } else {
        struct cg_ctx c;
        uint64_t r = 0;
        memset(&c, 0, sizeof c);
        c.can_id = f->can_id;
        c.dlc = f->dlc;
        c.flags = f->flags;
        c.ingress = ingress;
        memcpy(c.data, f->data, 8);
        c.seq = f->seq;
        c.filter_version = active.id.version;
        int rc = run(active.vm, &c, &r);
        if (rc == -1) {
            ctr.g[CG_C_DROP_VMFAULT]++;
        } else if (rc == -2) {
            ctr.g[CG_C_DROP_BADVERDICT]++;
        } else {
            *rule = (uint8_t)(r >> 8);
            v = (uint8_t)(r & 0xff);
            ctr.g[v == CG_PASS ? CG_C_PASS : CG_C_DROP_FILTER]++;
        }
    }
    ctr.port[ingress & 3][v == CG_PASS ? 1 : 2]++;
    return v;
}

void cg_core_init(void)
{
    boot_epoch++;
    FILE *fp = fopen(lkg_path(), "rb");
    if (!fp) return;
    uint8_t *b = malloc(CG_MAX_BUNDLE);
    size_t n = b ? fread(b, 1, CG_MAX_BUNDLE, fp) : 0;
    fclose(fp);
    struct cg_stage_result res;
    struct cg_commit c = { .expect_commit_epoch = commit_epoch };
    uint64_t e;
    /* the saved bundle goes through the same checks as a new one: shared memory is not trusted */
    if (b && cg_core_stage(b, n, &res) == CG_OK) {
        c.expect_staged_version = staged.id.version;
        cg_core_commit(&c, &e);
    }
    free(b);
}

void cg_core_info(struct cg_info *o)
{
    memset(o, 0, sizeof *o);
    o->abi_version = CG_ABI_VERSION;
    o->state = active.vm ? CG_S_ACTIVE : CG_S_EMPTY;
    o->boot_epoch = boot_epoch;
    o->commit_epoch = commit_epoch;
    o->active = active.id;
    o->staged = staged.id;
    o->gate_pid = (uint32_t)getpid();
}

void cg_core_counters(struct cg_counters *o)
{
    *o = ctr;
    o->abi_version = CG_ABI_VERSION;
    o->n_global = CG_C_EPERM + 1;
    o->boot_epoch = boot_epoch;
}

void cg_core_count_eperm(void) { ctr.g[CG_C_EPERM]++; }
```

### Run it on the host

You need a host SHA-256 and a small driver. `host/sha256_host.c`:

```c
/* Host stand-in for gate/sha256_qcrypto.c */
#include <stdint.h>
#include <stddef.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
int cg_sha256(const void *p, size_t n, uint8_t out[32]) { CC_SHA256(p, (CC_LONG)n, out); return 0; }
#else
#include <openssl/sha.h>
int cg_sha256(const void *p, size_t n, uint8_t out[32]) { SHA256(p, n, out); return 0; }
#endif
```

`host/try.c` stages and commits each bundle in turn and shows what happens to a spoofed frame from the
infotainment port (+9.00 Nm on ID `0x120`):

```c
/* try.c - stage and commit bundles in order on the host, and show what happens to a spoofed frame. */
#include <stdio.h>
#include <stdlib.h>
#include "gate_core.h"

static const char *names[] = { "CG_OK", "CG_E_MAGIC", "CG_E_ABI", "CG_E_LEN", "CG_E_DIGEST", "CG_E_KEY",
    "CG_E_SIG", "CG_E_ROLLBACK", "CG_E_HELPER", "CG_E_LOAD", "CG_E_VECTOR_MISMATCH", "CG_E_VECTOR_FAULT",
    "CG_E_VECTOR_ONESIDED", "CG_E_STALE_EPOCH", "CG_E_NOT_STAGED", "CG_E_NO_FILTER", "CG_E_UNSIGNED" };

static void spoof(void)
{
    struct cg_frame f = { .can_id = 0x120, .dlc = 2, .data = { 0x84, 0x03 } };   /* +9.00 Nm */
    uint8_t rule, v = cg_core_decide(CG_PORT_INFOTAINMENT, &f, &rule);
    printf("    spoofed 0x120 from infotainment -> %s (rule %u)\n", v == CG_PASS ? "PASS" : "DROP", rule);
}

int main(int argc, char **argv)
{
    static uint8_t buf[CG_MAX_BUNDLE];
    setenv("CG_LKG_PATH", "build/can-gate.lkg", 1);
    remove("build/can-gate.lkg");
    cg_core_init();
    printf("no filter:\n");
    spoof();
    for (int a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        if (f == NULL) { perror(argv[a]); return 1; }
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        struct cg_stage_result r;
        struct cg_info i;
        uint64_t epoch;
        int rc = cg_core_stage(buf, n, &r);
        printf("%s: stage %s", argv[a], names[rc]);
        if (rc == CG_OK) {
            cg_core_info(&i);
            struct cg_commit c = { i.commit_epoch, i.staged.version };
            printf(", commit %s", names[cg_core_commit(&c, &epoch)]);
        }
        printf("\n");
        spoof();
    }
    return 0;
}
```

uBPF needs two small headers, which you'll reuse on QNX. `compat/endian.h`:

```c
/* compat/endian.h - little-endian targets only (aarch64le, x86_64) */
#pragma once
#include <stdint.h>
#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "can-gate supports little-endian QNX targets only"
#endif
#define htole16(x) ((uint16_t)(x))
#define htole32(x) ((uint32_t)(x))
#define htole64(x) ((uint64_t)(x))
#define htobe16(x) __builtin_bswap16((uint16_t)(x))
#define htobe32(x) __builtin_bswap32((uint32_t)(x))
#define htobe64(x) __builtin_bswap64((uint64_t)(x))
```

and `compat/ubpf_config.h` (uBPF's CMake normally generates it; leaving out `UBPF_HAS_ELF_H` turns off ELF loading,
which the gate doesn't use):

```c
#pragma once
/* no UBPF_HAS_ELF_H: raw bytecode only */
```

Build and run. The second command links OpenSSL on Linux; macOS uses CommonCrypto.

```bash
mkdir -p build/host
host_libs=
if [ "$(uname -s)" = Linux ]; then host_libs=-lcrypto; fi
cc -std=gnu11 -O2 -Icompat -Iubpf/vm/inc -Iubpf/vm -c \
   ubpf/vm/ubpf_vm.c ubpf/vm/ubpf_instruction_valid.c ubpf/vm/ubpf_safe.c ubpf/vm/ubpf_loader.c \
   ubpf/vm/ubpf_jit.c ubpf/vm/ubpf_jit_support.c ubpf/vm/ubpf_jit_x86_64.c ubpf/vm/ubpf_jit_arm64.c
mv *.o build/host/
cc -std=gnu11 -Wall -O2 -Iinclude -Igate -Icompat -Iubpf/vm/inc \
   host/try.c gate/gate_core.c host/sha256_host.c build/host/*.o -o build/try $host_libs
cp build/steer_guard.cgb build/tampered.cgb
printf '\001' | dd of=build/tampered.cgb bs=1 seek=232 conv=notrunc 2>/dev/null   # overwrite one code byte
cmp -s build/steer_guard.cgb build/tampered.cgb || echo "tampered copy differs"
./build/try build/shape_only.cgb build/steer_guard.cgb build/tampered.cgb
```

The `cmp` line must print `tampered copy differs`. Byte 232 is the first byte of the second instruction, an opcode
that is never `0x01`. If you change the filter, check that your tampering actually changed something.

```text
no filter:
    spoofed 0x120 from infotainment -> DROP (rule 0)
build/shape_only.cgb: stage CG_OK, commit CG_OK
    spoofed 0x120 from infotainment -> PASS (rule 0)
build/steer_guard.cgb: stage CG_OK, commit CG_OK
    spoofed 0x120 from infotainment -> DROP (rule 1)
build/tampered.cgb: stage CG_E_DIGEST
    spoofed 0x120 from infotainment -> DROP (rule 1)
```

Read it line by line. With no filter the gate fails closed. The lenient v1 lets the spoof through. v2 drops it with
rule 1. The tampered bundle is refused before any of its code runs, and v2 stays active.

> aside positive
>
> **Try to break it.** Change one expectation in `steer_guard.json` from `"DROP:1"` to `"PASS"`, rebuild the bundle
> with version 3 and stage it: you get `CG_E_VECTOR_MISMATCH`. Then build `filters/spin.c` (below) into a version 3
> bundle with the same vectors: you get `CG_E_VECTOR_FAULT`. The interpreter stops at the bundle's instruction limit,
> and the gate treats that as a failure, not a verdict. The `volatile` counter matters: C11 lets a compiler delete a
> side-effect-free loop like `while (c->dlc != 0xff);`, and then there would be no loop left to stop.

```c
/* A broken filter for the fail-closed test: it never returns on its own. */
#include "cangate.h"
uint64_t spin(const struct cg_ctx *c)
{
    volatile uint32_t i = 0;
    while (c->dlc != 0xff) i++;
    return CG_VERDICT(CG_PASS, 0);
}
```

## Build uBPF for QNX 8.0
Duration: 8:00

Two things stand between uBPF and `qcc`:

1. **`<endian.h>`.** uBPF uses `htole16()` and friends. `compat/endian.h` from the previous step provides them for
   little-endian targets (`aarch64le` and `x86_64`). It refuses to compile anywhere else.
2. **A seeding call in the generic POSIX branch.** At commit `59f74ef`, `ubpf_jit_support.c` calls
   `ensure_seed_initialized()` on platforms that are neither Linux, Apple nor Windows. With GCC or clang that
   function doesn't exist: those compilers get a constructor named `init_seed()` instead. `qcc` is GCC-based, so the
   build stops with an implicit-declaration error. The fix guards the call:

```diff
--- a/vm/ubpf_jit_support.c
+++ b/vm/ubpf_jit_support.c
@@ -196,7 +196,9 @@
     arc4random_buf(&random_value, sizeof(random_value));
 #else
     // Generic fallback: use standard rand (not cryptographically secure)
+#if !(defined(__GNUC__) || defined(__clang__))
     ensure_seed_initialized();
+#endif
     random_value = ((uint64_t)rand() << 32) | (uint64_t)rand();
 #endif
 
```

Save it as `patches/0001-ubpf-generic-posix-seed.patch` and apply it:

```bash
git -C ubpf apply ../patches/0001-ubpf-generic-posix-seed.patch
git -C ubpf diff --stat
```

```text
 vm/ubpf_jit_support.c | 2 ++
 1 file changed, 2 insertions(+)
```

> aside positive
>
> This is a real upstream bug for every GCC/clang platform that is neither Linux nor Apple. Consider sending the two
> lines to `iovisor/ubpf`. That's a better home for the fix than your local tree.

uBPF's CMake files only recognise Windows, Darwin and Linux, so you compile the sources directly. The JIT files are
compiled because the library refers to them, but the gate never calls the JIT. Nothing asks for executable memory,
and every filter runs in the interpreter, where instruction limits and bounds checks apply.

Create the `Makefile` (recipe lines start with a tab):

```make
# Makefile - cross-compile for QNX 8.0 from a shell where qnxsdp-env.sh is sourced.
# make ARCH=x86_64   or   make ARCH=aarch64le
ARCH ?= x86_64
CC = qcc -Vgcc_nto$(ARCH)
CFLAGS = -std=gnu11 -O2 -Wall -Iinclude -Igate -Icompat -Iubpf/vm/inc -Iubpf/vm
OUT = build/$(ARCH)
UBPF_SRC = ubpf_vm.c ubpf_instruction_valid.c ubpf_safe.c ubpf_loader.c \
           ubpf_jit.c ubpf_jit_support.c ubpf_jit_x86_64.c ubpf_jit_arm64.c
UBPF_OBJ = $(addprefix $(OUT)/ubpf/,$(UBPF_SRC:.c=.o))

all: $(OUT)/can-gate $(OUT)/cg-ctl $(OUT)/cg-send

ham: $(OUT)/cg-ham-arm

$(OUT)/ubpf/%.o: ubpf/vm/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT)/can-gate: gate/can-gate.c gate/gate_core.c gate/sha256_qcrypto.c $(UBPF_OBJ)
	$(CC) $(CFLAGS) $^ -o $@ -lsecpol -lqcrypto

$(OUT)/cg-ctl: tools/cg-ctl.c
	$(CC) $(CFLAGS) $< -o $@

$(OUT)/cg-send: tools/cg-send.c
	$(CC) $(CFLAGS) $< -o $@

$(OUT)/cg-ham-arm: tools/cg-ham-arm.c
	$(CC) $(CFLAGS) $< -o $@ -lham

clean:
	rm -rf build/x86_64 build/aarch64le
```

You'll build it once the gate's sources are in place.

## Write the resource manager
Duration: 12:00

`gate/can-gate.c` is a resource manager with three paths. Each path has its own attribute structure, and the
structure carries the ingress port. When `io_write()` runs, `ocb->attr` says which path the client opened, and so
which port the frames came from.

```c
/* can-gate.c - a resource manager that decides every CAN frame with a uBPF filter. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>
#include <secpol/secpol.h>
#include "gate_core.h"

/* One attribute per path. iofunc_attr_t must be the first member: the library hands us a pointer to it. */
struct gate_attr {
    iofunc_attr_t attr;
    uint8_t       port;             /* CG_PORT_* for ingress paths, 0 for ctl */
};

static struct gate_attr a_chassis  = { .port = CG_PORT_CHASSIS };
static struct gate_attr a_infotain = { .port = CG_PORT_INFOTAINMENT };
static struct gate_attr a_ctl      = { .port = 0 };

static secpol_permission_t *p_send_chassis, *p_send_infotain, *p_observe, *p_stage, *p_commit;

static int allowed(resmgr_context_t *ctp, const secpol_permission_t *perm)
{
    /* a NULL handle (lookup failed) is a refusal, never a pass */
    if (perm != NULL && secpol_check_permission(&ctp->info, secpol_type_id(), perm) == 0)
        return 1;
    cg_core_count_eperm();
    return 0;
}

static int io_open(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra)
{
    struct gate_attr *ga = (struct gate_attr *)handle;
    int rd = (msg->connect.ioflag & _IO_FLAG_RD) != 0;
    int wr = (msg->connect.ioflag & _IO_FLAG_WR) != 0;

    if (ga->port != 0) {            /* ingress: write-only, and only for the right sender */
        if (rd || !wr) return EACCES;
        if (!allowed(ctp, ga->port == CG_PORT_CHASSIS ? p_send_chassis : p_send_infotain)) return EPERM;
    } else {                        /* ctl: read-only; what you may change is checked per devctl */
        if (wr) return EACCES;
        if (!allowed(ctp, p_observe)) return EPERM;
    }
    return iofunc_open_default(ctp, msg, &ga->attr, extra);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    struct cg_frame frames[CG_MAX_FRAMES_PER_WRITE];
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    if (nbytes == 0 || nbytes % sizeof frames[0] != 0 || nbytes > sizeof frames) return EINVAL;
    if (resmgr_msgget(ctp, frames, nbytes, sizeof msg->i) != (ssize_t)nbytes) return EIO;

    uint8_t port = ((struct gate_attr *)ocb->attr)->port;
    for (size_t i = 0; i < nbytes / sizeof frames[0]; i++) {
        uint8_t rule;
        cg_core_decide(port, &frames[i], &rule);   /* dropping a frame is a decision, not an error */
    }
    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    return EOK;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;
    if (((struct gate_attr *)ocb->attr)->port != 0) return ENOSYS;

    void  *data  = _IO_INPUT_PAYLOAD(msg);
    size_t in    = msg->i.nbytes;
    size_t out   = 0;
    int    reason = CG_OK;

    switch (msg->i.dcmd) {
    case CG_DCMD_GET_INFO:
        cg_core_info(data);
        out = sizeof(struct cg_info);
        break;
    case CG_DCMD_GET_COUNTERS:
        cg_core_counters(data);
        out = sizeof(struct cg_counters);
        break;
    case CG_DCMD_STAGE: {
        if (!allowed(ctp, p_stage)) return EPERM;          /* checked on every message, not at open */
        if (in > CG_MAX_BUNDLE) return E2BIG;
        if (in < sizeof(struct cg_bundle_hdr)) return EINVAL;
        uint8_t *bundle = malloc(in);                      /* bigger than the receive buffer: fetch it */
        if (bundle == NULL) return ENOMEM;
        if (resmgr_msgget(ctp, bundle, in, sizeof msg->i) != (ssize_t)in) { free(bundle); return EIO; }
        struct cg_stage_result res;
        reason = cg_core_stage(bundle, in, &res);
        free(bundle);
        memcpy(_IO_OUTPUT_PAYLOAD(msg), &res, sizeof res);
        out = sizeof res;
        break;
    }
    case CG_DCMD_COMMIT: {
        if (!allowed(ctp, p_commit)) return EPERM;
        if (in < sizeof(struct cg_commit)) return EINVAL;
        struct cg_commit c;
        uint64_t epoch = 0;
        memcpy(&c, data, sizeof c);
        reason = cg_core_commit(&c, &epoch);
        memcpy(_IO_OUTPUT_PAYLOAD(msg), &epoch, sizeof epoch);
        out = sizeof epoch;
        break;
    }
    default:
        return ENOSYS;
    }

    memset(&msg->o, 0, sizeof msg->o);   /* the payload sits after msg->o, so this keeps it */
    msg->o.ret_val = reason;             /* the gate's verdict reaches the client as dev_info */
    return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + out);
}

static dispatch_t *dpp;
static resmgr_attr_t rattr;
static resmgr_connect_funcs_t cfuncs;
static resmgr_io_funcs_t iofuncs;

static void attach(const char *path, struct gate_attr *ga, mode_t mode)
{
    iofunc_attr_init(&ga->attr, mode, NULL, NULL);
    if (secpol_resmgr_attach(NULL, dpp, &rattr, path, _FTYPE_ANY, 0, &cfuncs, &iofuncs, &ga->attr, NULL) == -1) {
        perror(path);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    p_send_chassis  = secpol_get_permission(NULL, "can_gate", "send_chassis", 0);
    p_send_infotain = secpol_get_permission(NULL, "can_gate", "send_infotain", 0);
    p_observe       = secpol_get_permission(NULL, "can_gate", "observe", 0);
    p_stage         = secpol_get_permission(NULL, "can_gate", "stage", 0);
    p_commit        = secpol_get_permission(NULL, "can_gate", "commit", 0);

    cg_core_init();                      /* last good filter first, then open for business */

    if ((dpp = dispatch_create()) == NULL) { perror("dispatch_create"); return EXIT_FAILURE; }
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cfuncs, _RESMGR_IO_NFUNCS, &iofuncs);
    cfuncs.open    = io_open;
    iofuncs.write  = io_write;
    iofuncs.devctl = io_devctl;

    attach("/dev/can-gate/in/chassis",      &a_chassis,  S_IFCHR | 0222);
    attach("/dev/can-gate/in/infotainment", &a_infotain, S_IFCHR | 0222);
    attach("/dev/can-gate/ctl",             &a_ctl,      S_IFCHR | 0444);

    /* One thread: a write and a commit never run at the same time, so a commit is a plain swap. */
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); return EXIT_FAILURE; }
        dispatch_handler(ctp);
    }
}
```

What to notice:

- **`io_open()`** only accepts the expected direction: ingress paths are write-only, `ctl` is read-only. It then
  asks the security policy whether this client may use this path. You'll write the policy in the last step. Without
  one, `secpol_check_permission()` falls back to environment variables and then to "the client is root" (see
  [Checking custom permissions when no policy is used](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/check_custom_permissions.html)),
  so run the tools as root until then.
- **`io_write()`** accepts whole frames only, up to 64 per message. It fetches them with `resmgr_msgget()` and
  reports every byte as consumed. A dropped frame is a decision the gate made, not a write error.
- **`io_devctl()`** puts the gate's answer in `msg->o.ret_val`, so the client gets it as `dev_info`. `errno` is left
  for transport problems and refusals (`EPERM`, `EINVAL`, `E2BIG`). A rejected bundle is a successful call with a
  non-zero reason, so scripts never parse text.
- **STAGE** is defined with `__DIOTF` (to *and from* the device). With `__DIOT` the stage result could never come
  back to the client.
- **One thread.** `dispatch_block()` + `dispatch_handler()` with no thread pool means `io_write()` and
  `io_devctl()` never run at the same time. The commit in `gate_core.c` is a single assignment between two
  messages, so no frame can see half a filter. If you add a thread pool, you must add a lock around `active`.

The SHA-256 comes from the QNX cryptography library, `gate/sha256_qcrypto.c`:

```c
/* sha256_qcrypto.c - SHA-256 with the QNX cryptography library. */
#include <qcrypto/qcrypto.h>
#include "gate_core.h"

int cg_sha256(const void *p, size_t n, uint8_t out[32])
{
    static qcrypto_ctx_t *ctx;
    size_t len = 32;

    if (ctx == NULL) {
        if (qcrypto_init(QCRYPTO_INIT_LAZY, NULL) != QCRYPTO_R_EOK) return -1;
        if (qcrypto_digest_request("sha256", NULL, 0, &ctx) != QCRYPTO_R_EOK) return -1;
    }
    /* qcrypto_digest() initializes, updates and finalizes in one call */
    if (qcrypto_digest(ctx, p, n, out, &len) != QCRYPTO_R_EOK || len != 32) return -1;
    return 0;
}
```

## Write the two tools
Duration: 6:00

`tools/cg-send.c` writes steering-torque frames to a path:

```c
/* cg-send.c - write steering-torque frames (ID 0x120): cg-send PATH TORQUE_CNM [COUNT] */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cangate.h"

int main(int argc, char **argv)
{
    struct cg_frame f[CG_MAX_FRAMES_PER_WRITE];
    if (argc < 3) {
        fprintf(stderr, "usage: cg-send PATH TORQUE_CNM [COUNT]\n");
        return 2;
    }
    int fd = open(argv[1], O_WRONLY);
    if (fd == -1) { perror(argv[1]); return 1; }
    int16_t torque = (int16_t)strtol(argv[2], NULL, 0);
    int count = argc > 3 ? atoi(argv[3]) : 1;

    for (int sent = 0; sent < count;) {
        int n = count - sent;
        if (n > (int)CG_MAX_FRAMES_PER_WRITE) n = CG_MAX_FRAMES_PER_WRITE;
        memset(f, 0, sizeof f);
        for (int i = 0; i < n; i++) {
            f[i].can_id  = 0x120;                       /* DemoEV.SteerTorqueReq */
            f[i].dlc     = 2;
            f[i].seq     = (uint16_t)(sent + i);
            f[i].data[0] = (uint8_t)((uint16_t)torque & 0xff);
            f[i].data[1] = (uint8_t)((uint16_t)torque >> 8);
        }
        if (write(fd, f, n * sizeof f[0]) != (ssize_t)(n * sizeof f[0])) { perror("write"); return 1; }
        sent += n;
    }
    printf("sent %d frame(s), torque %d cNm, to %s\n", count, torque, argv[1]);
    close(fd);
    return 0;
}
```

`tools/cg-ctl.c` reads the gate's state and stages and commits bundles. Note how `commit` reads the current commit
epoch and the staged version first, and sends both back. If another administrator staged or committed in between,
the gate answers `CG_E_STALE_EPOCH` instead of committing something you didn't check.

```c
/* cg-ctl.c - inspect and reload the gate: cg-ctl info | counters | stage FILE | commit */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cangate.h"

static const char *names[] = { "CG_OK", "CG_E_MAGIC", "CG_E_ABI", "CG_E_LEN", "CG_E_DIGEST", "CG_E_KEY",
    "CG_E_SIG", "CG_E_ROLLBACK", "CG_E_HELPER", "CG_E_LOAD", "CG_E_VECTOR_MISMATCH", "CG_E_VECTOR_FAULT",
    "CG_E_VECTOR_ONESIDED", "CG_E_STALE_EPOCH", "CG_E_NOT_STAGED", "CG_E_NO_FILTER", "CG_E_UNSIGNED" };

static const char *reason_name(int r)
{
    return (r >= 0 && r < (int)(sizeof names / sizeof names[0])) ? names[r] : "unknown";
}

static void print_id(const char *label, const struct cg_filter_id *id)
{
    printf("%s %.24s v%llu  sha256 %02x%02x%02x%02x  %u insns (limit %u)\n", label, id->name,
           (unsigned long long)id->version, id->code_sha256[0], id->code_sha256[1], id->code_sha256[2],
           id->code_sha256[3], id->insn_count, id->insn_limit);
}

static int get_info(int fd, struct cg_info *i)
{
    int err = devctl(fd, CG_DCMD_GET_INFO, i, sizeof *i, NULL);
    if (err != EOK) fprintf(stderr, "info: %s\n", strerror(err));
    return err;
}

int main(int argc, char **argv)
{
    static uint8_t buf[CG_MAX_BUNDLE];
    struct cg_info info;
    int fd, err, reason = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: cg-ctl info | counters | stage FILE | commit\n");
        return 2;
    }
    if ((fd = open("/dev/can-gate/ctl", O_RDONLY)) == -1) { perror("/dev/can-gate/ctl"); return 1; }

    if (strcmp(argv[1], "info") == 0) {
        if (get_info(fd, &info) != EOK) return 1;
        printf("gate pid %u  commit epoch %llu  state %s\n", info.gate_pid,
               (unsigned long long)info.commit_epoch, info.state == CG_S_ACTIVE ? "ACTIVE" : "EMPTY (drops all)");
        if (info.active.version) print_id("active:", &info.active);
        if (info.staged.version) print_id("staged:", &info.staged);
    } else if (strcmp(argv[1], "counters") == 0) {
        struct cg_counters k;
        if ((err = devctl(fd, CG_DCMD_GET_COUNTERS, &k, sizeof k, NULL)) != EOK) {
            fprintf(stderr, "counters: %s\n", strerror(err));
            return 1;
        }
        printf("chassis       rx %llu  pass %llu  drop %llu\n", (unsigned long long)k.port[1][0],
               (unsigned long long)k.port[1][1], (unsigned long long)k.port[1][2]);
        printf("infotainment  rx %llu  pass %llu  drop %llu\n", (unsigned long long)k.port[2][0],
               (unsigned long long)k.port[2][1], (unsigned long long)k.port[2][2]);
        printf("stage ok %llu  rejected %llu  commits %llu  refused (secpol) %llu\n",
               (unsigned long long)k.g[CG_C_STAGE_OK], (unsigned long long)k.g[CG_C_STAGE_REJECT],
               (unsigned long long)k.g[CG_C_COMMIT], (unsigned long long)k.g[CG_C_EPERM]);
    } else if (strcmp(argv[1], "stage") == 0 && argc == 3) {
        FILE *f = fopen(argv[2], "rb");
        if (f == NULL) { perror(argv[2]); return 1; }
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        /* STAGE is __DIOTF: the bundle goes in, the stage result comes back over the start of buf */
        if ((err = devctl(fd, CG_DCMD_STAGE, buf, n, &reason)) != EOK) {
            fprintf(stderr, "stage: %s\n", strerror(err));
            return 1;
        }
        if (reason != CG_OK) {
            struct cg_stage_result r;
            memcpy(&r, buf, sizeof r);
            printf("REJECTED %s", reason_name(reason));
            if (reason == CG_E_VECTOR_MISMATCH || reason == CG_E_VECTOR_FAULT)
                printf(" at vector %u (got %#llx, expected %#llx)", r.vec_index,
                       (unsigned long long)r.got, (unsigned long long)r.expect);
            printf("\n");
            return 3;
        }
        printf("staged %s\n", argv[2]);
    } else if (strcmp(argv[1], "commit") == 0) {
        union { struct cg_commit in; uint64_t new_epoch; } u;
        if (get_info(fd, &info) != EOK) return 1;
        u.in.expect_commit_epoch   = info.commit_epoch;
        u.in.expect_staged_version = info.staged.version;
        if ((err = devctl(fd, CG_DCMD_COMMIT, &u, sizeof u, &reason)) != EOK) {
            fprintf(stderr, "commit: %s\n", strerror(err));
            return 1;
        }
        if (reason != CG_OK) { printf("REJECTED %s\n", reason_name(reason)); return 3; }
        printf("committed: commit epoch %llu, gate pid %u unchanged\n", (unsigned long long)u.new_epoch, info.gate_pid);
    } else {
        fprintf(stderr, "unknown command\n");
        return 2;
    }
    close(fd);
    return 0;
}
```

Build the gate and the two tools for your target:

```bash
make ARCH=x86_64          # or ARCH=aarch64le
ls build/x86_64
```

You should see `can-gate`, `cg-ctl` and `cg-send`. (`cg-ham-arm` gets its own target in the HAM step.)

## Run the gate and reload it live
Duration: 10:00

From the host project directory, copy the programs and bundles to `/tmp` on a disposable tutorial guest. This example assumes a verified SSH host key, an authorized key for the guest login, and loopback forwarding on port 2222. Keep `tutorial_guest` in the same host Bash session for the HAM step:

```bash
tutorial_guest() {
  perl -e 'alarm 20; exec @ARGV' -- ssh -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=2 \
    -o StrictHostKeyChecking=yes -o BatchMode=yes -p 2222 root@127.0.0.1 "$@"
}
set -o pipefail
COPYFILE_DISABLE=1 tar -cf - -C "$PWD/build/x86_64" can-gate cg-ctl cg-send \
    -C "$PWD/build" shape_only.cgb steer_guard.cgb tampered.cgb | tutorial_guest 'cd /tmp && tar -xf -'
```

At the target console, as root, start the gate. The text blocks in this step are the output of the verification run
on QEMU `aarch64le`. `PID` stands for the gate's process ID, which is different on every run.

```bash
cd /tmp && export PATH=/tmp:$PATH
can-gate &
waitfor /dev/can-gate/ctl
ls /dev/can-gate/in
cg-ctl info
```

```text
chassis
infotainment
gate pid PID  commit epoch 0  state EMPTY (drops all)
```

Send a spoof before any filter is loaded. The gate fails closed:

```bash
cg-send /dev/can-gate/in/infotainment 900 10
cg-ctl counters
```

```text
sent 10 frame(s), torque 900 cNm, to /dev/can-gate/in/infotainment
chassis       rx 0  pass 0  drop 0
infotainment  rx 10  pass 0  drop 10
stage ok 0  rejected 0  commits 0  refused (secpol) 0
```

Load the lenient v1 filter and send the spoof again:

```bash
cg-ctl stage shape_only.cgb && cg-ctl commit
cg-send /dev/can-gate/in/infotainment 900 10
cg-ctl counters
```

```text
staged shape_only.cgb
committed: commit epoch 1, gate pid PID unchanged
sent 10 frame(s), torque 900 cNm, to /dev/can-gate/in/infotainment
chassis       rx 0  pass 0  drop 0
infotainment  rx 20  pass 10  drop 10
stage ok 1  rejected 0  commits 1  refused (secpol) 0
```

Those 10 spoofed frames got through. Now replace the filter **without stopping anything**:

```bash
cg-ctl stage steer_guard.cgb && cg-ctl commit
cg-send /dev/can-gate/in/infotainment 900 10
cg-send /dev/can-gate/in/chassis 250 10
cg-ctl counters
cg-ctl info
```

```text
staged steer_guard.cgb
committed: commit epoch 2, gate pid PID unchanged
sent 10 frame(s), torque 900 cNm, to /dev/can-gate/in/infotainment
sent 10 frame(s), torque 250 cNm, to /dev/can-gate/in/chassis
chassis       rx 10  pass 10  drop 0
infotainment  rx 30  pass 10  drop 20
stage ok 2  rejected 0  commits 2  refused (secpol) 0
gate pid PID  commit epoch 2  state ACTIVE
active: steer_guard v2  sha256 e269ac5b  21 insns (limit 1024)
```

Check that the PID stays the same while the decision changes. Now try to load the tampered bundle and the older v1 again.
Each refusal also makes `cg-ctl` exit with status 3:

```bash
cg-ctl stage tampered.cgb
cg-ctl stage shape_only.cgb
cg-ctl info
```

```text
REJECTED CG_E_DIGEST
REJECTED CG_E_ROLLBACK
gate pid PID  commit epoch 2  state ACTIVE
active: steer_guard v2  sha256 e269ac5b  21 insns (limit 1024)
```

The tutorial checks the incoming version against the currently active filter. This does not protect against replacing the stored bundle between process starts and is not a feature of the main signed-policy format.

## Survive a crash with HAM
Duration: 8:00

Every commit also writes the bundle to `/dev/shmem/can-gate.lkg`. The file is written in place. A gate killed halfway
through leaves a torn file, and the next start rejects it, as explained next. Objects in `/dev/shmem` outlive a
process but not a reboot. That covers the case HAM handles:
the gate dies, HAM starts it again, and `cg_core_init()` puts the saved bundle through **the same checks as a new
one** before using it. A file in shared memory is not trusted just because the gate wrote it.

`tools/cg-ham-arm.c` tells HAM to restart the gate when it dies, using the pattern from the
[HAM simple-restart example](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.ham/topic/examples_SIMPLE.html):

```c
/* cg-ham-arm.c - ask HAM to restart can-gate whenever it dies: cg-ham-arm PID [COMMAND] */
#include <stdio.h>
#include <stdlib.h>
#include <sys/netmgr.h>
#include <ha/ham.h>

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) { fprintf(stderr, "usage: cg-ham-arm PID [COMMAND]\n"); return 2; }
    pid_t pid = (pid_t)atoi(argv[1]);
    /* the full command HAM spawns on restart: a path plus arguments */
    const char *cmd = argc == 3 ? argv[2] : "/system/bin/can-gate";

    if (ham_connect(0) == -1) { perror("ham_connect"); return 1; }
    ham_entity_t *e = ham_attach("can-gate", ND_LOCAL_NODE, pid, cmd, 0);
    if (e == NULL) { perror("ham_attach"); return 1; }
    ham_condition_t *c = ham_condition(e, CONDDEATH, "death", HREARMAFTERRESTART);
    if (c == NULL) { perror("ham_condition"); return 1; }
    if (ham_action_restart(c, "restart", cmd, HREARMAFTERRESTART) == NULL) {
        perror("ham_action_restart");
        return 1;
    }
    printf("HAM will restart can-gate (pid %d) with: %s\n", (int)pid, cmd);
    ham_disconnect(0);
    return 0;
}
```

Make sure HAM runs on your image. The file lists built into `mkqnximage` don't include it, so add the program and
its library to the image. In your image folder, put these lines in `local/snippets/ifs_files.custom`, then rebuild
the image with the `mkqnximage` command you used before (add `--build`):

```text
[uid=0 gid=0 perms=0555] usr/sbin/ham
[uid=0 gid=0 perms=0555] usr/lib/libham.so.2
```

On the target, start HAM if `pidin -f an | grep -w ham` prints nothing. `-t none` and `-d` keep HAM's own log free of
timestamps and routine messages:

```bash
ham -t none -d >/dev/null 2>&1 &
waitfor /proc/ham
```

Save the program as `tools/cg-ham-arm.c`, build it and copy it over:

```bash
make ARCH=x86_64 ham
COPYFILE_DISABLE=1 tar -cf - -C build/x86_64 cg-ham-arm | tutorial_guest 'cd /tmp && tar -xf -'
```

On the target, hand HAM the running gate's PID and the exact command to restart it with:

```bash
cg-ham-arm $(cg-ctl info | awk '/gate pid/ {print $3}') /tmp/can-gate
slay -s KILL can-gate
# When the control node is available again:
cg-ctl info
cg-send /dev/can-gate/in/infotainment 900 10
cg-ctl counters
```

```text
HAM will restart can-gate (pid PID) with: /tmp/can-gate
gate pid NEW_PID  commit epoch 1  state ACTIVE
active: steer_guard v2  sha256 e269ac5b  21 insns (limit 1024)
sent 10 frame(s), torque 900 cNm, to /dev/can-gate/in/infotainment
chassis       rx 0  pass 0  drop 0
infotainment  rx 10  pass 0  drop 10
stage ok 1  rejected 0  commits 1  refused (secpol) 0
```

Nobody started the replacement gate by hand: HAM did, under a new PID. The new process put the saved bundle through
stage and commit before it opened its paths, so it reports commit epoch 1 and `stage ok 1  commits 1`, with the
same filter digest as before. Its frame counters start from zero, and the spoofed frames are dropped.

> aside negative
>
> Now corrupt the saved file (the same code byte as before) and kill the gate again. HAM re-arms after each restart,
> so it starts another gate:
>
> ```bash
> printf '\001' | dd of=/dev/shmem/can-gate.lkg bs=1 seek=232 conv=notrunc 2>/dev/null
> slay -s KILL can-gate
> cg-ctl info
> cg-send /dev/can-gate/in/infotainment 900 10
> cg-ctl counters
> ```
>
> ```text
> gate pid NEWER_PID  commit epoch 0  state EMPTY (drops all)
> sent 10 frame(s), torque 900 cNm, to /dev/can-gate/in/infotainment
> chassis       rx 0  pass 0  drop 0
> infotainment  rx 10  pass 0  drop 10
> stage ok 0  rejected 1  commits 0  refused (secpol) 0
> ```
>
> The new gate rejected the saved bundle at start-up and stays EMPTY, so every frame is dropped. The host test covers
> the torn-file case. A production gate would fall back to a default bundle stored in the read-only image.

## Decide who may send and reload
Duration: 12:00

So far any root process can stage a filter, and any process that can open the infotainment path could also open the
chassis path. The following exercise is meant to restrict those operations. `can-gate.c` checks the relevant permission in its handlers; this tutorial policy still needs an enforcing target test.

The policy gives the gate its own **permission class** and one type per role. Save it as `~/can-gate-lab/can-gate.pol`:

```text
# can-gate.pol - append to your image's policy
type can_gate_t;
type cg_admin_t;
type cg_chassis_t;
type cg_infotain_t;

class can_gate { send_chassis send_infotain observe stage commit };

allow_attach can_gate_t /dev/can-gate/ctl;
allow_attach can_gate_t /dev/can-gate/in/chassis;
allow_attach can_gate_t /dev/can-gate/in/infotainment;

allow { cg_admin_t cg_chassis_t cg_infotain_t } can_gate_t:channel connect;

allow cg_chassis_t  can_gate_t:can_gate { send_chassis };
allow cg_infotain_t can_gate_t:can_gate { send_infotain };
allow cg_admin_t    can_gate_t:can_gate { observe stage commit };
```

The object type in each `allow` rule is the gate's own type. That is the "check by operation" pattern from
[Customizing permissions using a security policy](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/restrict_permissions_by_object.html),
and it's why `can-gate.c` passes `secpol_type_id()` as `otype`.

A whole system needs more rules than these: SSH, networking, HAM and your login shell all need their own. Don't write
those by hand. Let `mkqnximage` build an image in policy-generation mode, run this codelab's commands once, and read
the policy the system wrote down (see
[Secpol and policy options](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.security.system/topic/manual/mkqnximage_secpol.html)):

```bash
mkdir -p ~/can-gate-lab/image && cd ~/can-gate-lab/image
cp ../can-gate.pol .            # the policy above
mkdir -p local/snippets
cat > local/snippets/system_files.custom <<'EOF'
[uid=0 gid=0 perms=0555] bin/can-gate=../build/x86_64/can-gate
[uid=0 gid=0 perms=0555] bin/cg-ctl=../build/x86_64/cg-ctl
[uid=0 gid=0 perms=0555] bin/cg-send=../build/x86_64/cg-send
EOF
cat > local/snippets/post_start.custom <<'EOF'
START_P(can_gate_t) can-gate &
waitfor /dev/can-gate/ctl
EOF
mkqnximage --help | grep -A3 -- --secpol        # check the mode names your version accepts
mkqnximage --type=qemu --arch=x86_64 --secpol=open --policy=can-gate.pol --build
```

Boot it and copy the bundles to `/tmp` again (a new image starts empty). In this learning image, run **only what each
role is supposed to do**. The learning run writes down everything that happens, so an attack you try now would be
recorded as allowed:

```bash
on -T cg_admin_t    cg-ctl stage /tmp/steer_guard.cgb
on -T cg_admin_t    cg-ctl commit
on -T cg_chassis_t  cg-send /dev/can-gate/in/chassis 250
on -T cg_infotain_t cg-send /dev/can-gate/in/infotainment 10
on -T cg_admin_t    cg-ctl counters
```

The infotainment line is there on purpose. Sending on its own path is legitimate. It also makes the learning run
record that your login may start processes as `cg_infotain_t`, which the refusal tests below depend on.

Copy `/dev/secpolgenerate/policy` back to the host and review it. Keep what these commands needed, and delete any
rule you can't explain. Rebuild with `--secpol=secure --policy=<reviewed file>`, boot the secure image and copy the bundles to `/tmp`
once more.

Now run the same roles again, plus two things the infotainment process must not be able to do:

```bash
on -T cg_admin_t    cg-ctl stage /tmp/steer_guard.cgb
on -T cg_admin_t    cg-ctl commit
on -T cg_chassis_t  cg-send /dev/can-gate/in/chassis 250
on -T cg_infotain_t cg-send /dev/can-gate/in/chassis 250
on -T cg_infotain_t cg-ctl stage /tmp/steer_guard.cgb
on -T cg_admin_t    cg-ctl counters
```

**Not run with the `cg-*` tools.** This codelab's verification did not build or boot a policy image for
`can-gate`, so this step has no recorded output. For a policy enforced on a target with the main project's signed
gateway instead, see its [target evidence](https://github.com/kketchup777-cpu/qnx-bpf-gate/blob/main/tests/target/EVIDENCE.md). When you run the step: first verify that
the admin operations and the chassis sender succeed. The infotainment client should be refused at `open()` on the chassis path and on `ctl` (it lacks `observe`). Confirm that the refused operations did not change the frame or commit counters. Failure to start *any* typed process is a setup error, not evidence that the gate denied a request.

> aside negative
>
> `on -T` needs the `settypeid` ability for the target type. In a secure image, the type your root SSH login runs
> as must be granted it for these three types. Find that type with `pidin -f a_n` and add a rule like
> `allow <login type> self:ability { settypeid:cg_admin_t,cg_chassis_t,cg_infotain_t };`. When HAM restarts the gate,
> it must also start it as `can_gate_t`, or a restarted gate would run without its type. Give HAM the full command,
> `cg-ham-arm <pid> "on -T can_gate_t /system/bin/can-gate"`. For the learning run to record the `settypeid` rule
> HAM needs, add `cg-ham-arm` to `system_files.custom`, arm HAM during the learning run and kill the gate once.

## Clean up and going further
Duration: 3:00

If you armed HAM, reboot the image to end the restart experiment. Otherwise stop the gate
and remove the files you copied:

```bash
slay can-gate
rm -f /dev/shmem/can-gate.lkg /tmp/*.cgb
```

What you built:

- a resource manager whose decisions come from a filter you can replace while it runs
- a stage/commit protocol that checks integrity, versions and the author's own tests before a filter goes live,
  and refuses a commit that races another administrator
- a filter host that fails closed: no filter, a VM fault or a malformed verdict all mean DROP
- a crash path that brings back the last good filter only after checking it again
- per-operation permissions that come from the connection, not from the data

Where to take it next:

- **Signatures.** The bundle header already reserves room for one. Sign the first 128 bytes on the host and verify
  them in `cg_core_stage()` with the `qcrypto` signature functions, after the digests and before anything runs.
- **A latched state.** Instead of EMPTY after a failed restart, fall back to a small native rule (chassis only,
  tighter limit) and wait for an administrator to unlatch.
- **Priorities.** Run the control chain above priority 63, where an unprivileged process can't follow it, and let
  QNX's message-driven priority inheritance carry each client's priority into the gate.
- **Upstream.** Send the uBPF fix to `iovisor/ubpf`, and package uBPF in
  [qnx-ports/build-files](https://github.com/qnx-ports/build-files).

The full project, Sealed-SDV, is at <https://github.com/kketchup777-cpu/qnx-bpf-gate>. It adds Ed25519-signed policies with SBOM attestations, a
static verifier that refuses loops before a policy ever runs, a latched safe state, and a tool that generates
steering and throttle attack traffic to test a policy against.
