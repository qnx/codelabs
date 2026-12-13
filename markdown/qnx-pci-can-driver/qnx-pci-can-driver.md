id: qnx-pci-can-driver
title: Write a Real QNX 8.0 PCI Hardware Driver in QEMU (No Physical Board Required)
summary: Discover a PCI CAN card with <pci/pci.h>, map BAR registers with mmap_device_io(), handle shared PCI IRQs with InterruptAttachEvent() + a SCHED_FIFO IST, and expose /dev/can0 and /dev/can1 on QNX OS 8.0 in stock QEMU.
categories: Storage & Hardware
tags: intermediate
platforms: QEMU
published: 2026-12-13
featured: false
status: published
authors: Himanshu Kumar
feedback_link: https://github.com/himanshu748/dev-can-pci/issues

# Write a Real QNX 8.0 PCI Hardware Driver in QEMU (No Physical Board Required)

## Overview
Duration: 2:00

Most introductory QNX tutorials stop at in-memory resource managers like `/dev/hello` or software simulators. Real embedded work on QNX OS 8.0 means talking to silicon: discovering a PCI card through the QNX PCI server, mapping its BAR registers into user space, attaching a real hardware IRQ with `InterruptAttachEvent()`, and publishing a POSIX device under `/dev/`.

You do not need a physical CAN card or dev board to practice that entire path. Stock `qemu-system-x86_64` already emulates real Philips/NXP SJA1000 PeliCAN PCI controllers (`mioe3680_pci` and `kvaser_pci`) wired onto a virtual CAN bus. In this codelab you build, understand, and verify [`dev-can-pci` (IronBus)](https://github.com/himanshu748/dev-can-pci), a hardware-register QNX 8.0 PCI CAN driver that publishes `/dev/can0` and `/dev/can1` on stock QEMU with zero QEMU patches.

### What you'll build and verify

| Step | What you build or verify | Time |
|---|---|---|
| 1 | Boot stock QEMU with `mioe3680_pci` / `kvaser_pci` CAN hardware | 6 min |
| 2 | Confirm PCI BARs and IRQs inside QNX 8.0 with `pci-tool` | 4 min |
| 3 | Discover and claim the card in C using `<pci/pci.h>` | 6 min |
| 4 | Map hardware BARs safely (`ThreadCtl`, `mmap_device_io`, stride & S5920) | 6 min |
| 5 | Handle shared PCI interrupts with `InterruptAttachEvent` + `SCHED_FIFO` IST | 8 min |
| 6 | Publish `/dev/can0` and `/dev/can1` with `resmgr_attach` and `devctl()` | 6 min |
| 7 | Unit-test the SJA1000 register core on macOS/Linux (`make -C qnx test`) | 4 min |
| 8 | Verify frames, hardware acceptance filters, and Bus-Off recovery on QNX 8.0 | 5 min |

### What you'll need

- A Linux x86_64 host (KVM recommended) with stock `qemu-system-x86_64`, `curl`, and `python3`
- QNX Software Development Platform (SDP) 8.0 (free for non-commercial use via [QNX Everywhere](https://www.qnx.com/products/everywhere))
- A checkout of [`himanshu748/dev-can-pci`](https://github.com/himanshu748/dev-can-pci)

Negative
: If you are on macOS or a Linux box without QNX SDP 8.0 installed yet, you can still run the portable SJA1000 register and hardware-emulator tests in Step 7 (`make -C qnx test`).

## Boot Stock QEMU with PCI CAN Hardware
Duration: 6:00

Stock QEMU ships two SJA1000-based PCI CAN adapters in `hw/net/can/`:

| Card | PCI VID:DID | Channels | BAR Layout | Register Stride | Bridge IRQ Gate |
|---|---|---|---|---|---|
| **Advantech MIOe-3680** (`mioe3680_pci`, default) | `0x13FE:0xC302` | 2 (`/dev/can0`, `/dev/can1`) | BAR0 = ch0 (`IO`, 1024 B), BAR1 = ch1 (`IO`, 1024 B) | **4 bytes** (`reg * 4`) | None (shared PCI INTx) |
| **Kvaser PCICANx** (`kvaser_pci`) | `0x10E8:0x8406` | 1 per card | BAR0 = S5920 (`IO`, 128 B), BAR1 = SJA1000 (`IO`, 128 B), BAR2 = Xilinx (`IO`, 8 B) | **1 byte** (`reg * 1`) | Required: `S5920 INTCSR \|= 0x2000` |

`mioe3680_pci` is the ideal default because one PCI slot gives you two independent SJA1000 chips wired to the same virtual CAN bus. Anything you transmit on `/dev/can0` travels through QEMU's CAN bus and raises a real PCI interrupt on `/dev/can1`.

### Avoid the QEMU QOM `can-bus` ID collision

Do **not** name your QEMU CAN bus object `id=canbus0`. `mioe3680_pci` declares QOM link properties named `canbus0` and `canbus1`, so passing `-object can-bus,id=canbus0` collides with the property namespace in some QEMU builds. Name the bus object `id=bus0` instead:

```bash
# Dual-port Advantech MIOe-3680 (both channels on shared bus0)
-object can-bus,id=bus0 \
-device mioe3680_pci,canbus0=bus0,canbus1=bus0

# Or two single-port Kvaser PCICANx cards on shared bus0
-object can-bus,id=bus0 \
-device kvaser_pci,canbus=bus0 \
-device kvaser_pci,canbus=bus0
```

### Build the QNX 8.0 image and boot QEMU

```bash
source ~/qnx800/qnxsdp-env.sh
./scripts/build-image.sh
./scripts/run.sh
```

To test the Kvaser card instead, override `CAN_CARD`:

```bash
CAN_CARD=kvaser_pci ./scripts/run.sh
```

Inside `scripts/build-image.sh`, the boot hook (`local/snippets/post_start.custom`) starts the QNX PCI server with address-space allocation enabled, launches `dev-can-pci`, and starts `can_gateway`:

```bash
if [ ! -e /dev/pci ]; then
  pci-server --aspace-enable &
  sleep 1
fi
/system/pcican/dev-can-pci -b 500000 -v >/dev/console 2>&1 &
sleep 1
/system/pcican/can_gateway 8080 >/dev/console 2>&1 &
```

## Verify Hardware Visibility with pci-tool
Duration: 4:00

Before debugging PCI driver code, confirm that QNX's `pci-server` sees the card, assigned its I/O BARs, and routed an IRQ line. Inside the QNX guest shell, run:

```bash
ls -l /dev/pci
pci-tool -vvv
```

Look for the Advantech MIOe-3680 entry (`VID = 0x13FE`, `DID = 0xC302`, class `0x000C09`):

- **BAR0** and **BAR1**: I/O space (`IO`), size `0x400` (1024 bytes), non-zero base addresses (for example `0xC000` and `0xC400`).
- **IRQ**: a valid INTx vector (for example IRQ `11`).
- **Command register**: I/O space enable bit (`0x0001`).

If BAR addresses read back as `0x0` or `pci-tool` reports disabled address spaces, confirm `pci-server` was started with `--aspace-enable`.

## Discover and Claim the PCI Device in C
Duration: 6:00

QNX 8.0 replaces legacy `pci_attach_device()` workflows with the typed `<pci/pci.h>` library (`-lpci`). In [`qnx/dev_can_pci.c`](https://github.com/himanshu748/dev-can-pci/blob/main/qnx/dev_can_pci.c), discovery has five steps:

1. Find matching BDFs with `pci_device_find(idx, vid, did, PCI_CCODE_ANY)`.
2. Claim exclusive ownership with `pci_device_attach(bdf, pci_attachFlags_EXCLUSIVE_OWNER, &perr)`.
3. Read BAR descriptors with `pci_device_read_ba()`.
4. Read the routed IRQ with `pci_device_read_irq()`.
5. Enable I/O (or MEM) decoding and unmask INTx in the PCI command register (`PCI_CMD_IO_EN | PCI_CMD_MEM_EN`, clearing `PCI_CMD_INTX_DIS` `0x0400`).

```c
for (uint_t idx = 0; ; idx++) {
    pci_bdf_t bdf = pci_device_find(idx, PCI_VID_MIOE3680, PCI_DID_MIOE3680, PCI_CCODE_ANY);
    if (bdf == PCI_BDF_NONE) break;
    (void)attach_pci_card(bdf, PCI_VID_MIOE3680, PCI_DID_MIOE3680, false, default_bitrate);
}
```

Inside `attach_pci_card()`:

```c
pci_err_t perr = PCI_ERR_OK;
pci_devhdl_t hdl = pci_device_attach(bdf, pci_attachFlags_EXCLUSIVE_OWNER, &perr);
if (hdl == NULL) return -1;

pci_ba_t bars[6];
int_t nba = 6;
perr = pci_device_read_ba(hdl, &nba, bars, pci_reqType_e_UNSPECIFIED);

pci_irq_t irq = 0;
int_t nirq = 1;
perr = pci_device_read_irq(hdl, &nirq, &irq);

pci_cmd_t cmd = 0;
if (pci_device_read_cmd(bdf, &cmd) == PCI_ERR_OK) {
    pci_cmd_t enable_bits = 0;
    for (int i = 0; i < valid_bars; i++) {
        if (bars[i].type == pci_asType_e_IO)  enable_bits |= PCI_CMD_IO_EN;
        if (bars[i].type == pci_asType_e_MEM) enable_bits |= PCI_CMD_MEM_EN;
    }
    pci_cmd_t want = (pci_cmd_t)((cmd | enable_bits) & ~PCI_CMD_INTX_DIS);
    if (want != cmd) {
        pci_cmd_t actual = 0;
        (void)pci_device_write_cmd(hdl, want, &actual);
    }
}
```

Link with `-lpci` in `qnx/Makefile`:

```makefile
$(OUT)/dev-can-pci: dev_can_pci.c sja1000.c can_ring.c can_abi.h sja1000.h can_ring.h
	qcc -Vgcc_ntox86_64 -std=gnu11 -O2 -Wall -Wextra -Werror -o $@ dev_can_pci.c sja1000.c can_ring.c -lpci
```

## Map Hardware BAR Registers Safely
Duration: 6:00

### Request hardware I/O privileges

On QNX 8.0 x86_64, calling `in8()`/`out8()` or `InterruptAttachEvent()` without I/O privileges kills the thread with `SIGSEGV`. Request level-1 I/O privileges with inheritance at startup and in the IST thread:

```c
if (ThreadCtl(_NTO_TCTL_IO_LEVEL,
              (void *)(uintptr_t)(_NTO_IO_LEVEL_1 | _NTO_TCTL_IO_LEVEL_INHERIT)) == -1) {
    return 1;
}
```

### Map PCI I/O vs MMIO BARs

```c
if (ba->type == pci_asType_e_IO) {
    ch->is_io = true;
    ch->io_handle = mmap_device_io((size_t)ba->size, ba->addr);
    if (ch->io_handle == (uintptr_t)MAP_DEVICE_FAILED) return -1;
} else if (ba->type == pci_asType_e_MEM) {
    ch->is_io = false;
    void *p = mmap_device_memory(NULL, (size_t)ba->size,
                                 PROT_READ | PROT_WRITE | PROT_NOCACHE,
                                 0, ba->addr);
    if (p == MAP_FAILED) return -1;
    ch->mmio_base = (volatile uint8_t *)p;
}
```

### Handle card-specific hardware quirks

1. **4-byte register stride on `mioe3680_pci`:** QEMU's `can_mioe3680_pci.c` shifts incoming I/O addresses right by 2 (`addr >> 2`), so register `r` lives at `BAR + (r * 4)` on `mioe3680_pci` and `BAR + (r * 1)` on `kvaser_pci`. Parameterize `ch->reg_stride`:

```c
static uint8_t qnx_sja_read_reg(void *ctx, uint8_t reg)
{
    struct can_channel *ch = (struct can_channel *)ctx;
    size_t off = (size_t)reg * (size_t)ch->reg_stride;
    return ch->is_io ? in8(ch->io_handle + off) : ch->mmio_base[off];
}
```

2. **S5920 bridge interrupt gate on `kvaser_pci`:** On `kvaser_pci`, the SJA1000 sits behind an AMCC S5920 PCI bridge on BAR0. Set bit 13 (`S5920_INTCSR_ADDON_INT_EN = 0x2000`) in `BAR0 + 0x38`:

```c
if (is_kvaser) {
    card->s5920_io = mmap_device_io((size_t)b0->size, b0->addr);
    uint32_t intcsr = in32(card->s5920_io + S5920_REG_INTCSR);
    intcsr |= S5920_INTCSR_ADDON_INT_EN; /* 0x00002000 */
    out32(card->s5920_io + S5920_REG_INTCSR, intcsr);
}
```

## Handle Shared PCI Interrupts with InterruptAttachEvent
Duration: 8:00

QNX 8.0 favors `InterruptAttachEvent()` over in-kernel ISR callbacks. When the PCI IRQ asserts:

1. The QNX kernel masks the interrupt line and enqueues a `SIGEV_PULSE` onto your driver's private channel.
2. Your dedicated `SCHED_FIFO` Interrupt Service Thread (priority 55) wakes from `MsgReceivePulse()`.
3. The IST drains the hardware, pushes frames into the per-channel RX ring buffer, wakes blocked readers and `poll()`/`select()` waiters, and calls `InterruptUnmask()`.

```c
g_ist_chid = ChannelCreate(_NTO_CHF_PRIVATE);
g_ist_coid = ConnectAttach(0, 0, g_ist_chid, _NTO_SIDE_CHANNEL, 0);

struct sigevent ev;
SIGEV_PULSE_INIT(&ev, g_ist_coid, PRIO_IST_THREAD,
                 (short)(PULSE_IRQ_BASE + card->card_idx), (int)card->card_idx);
card->iid = InterruptAttachEvent((int)card->irq, &ev, 0);
```

### Three real-world interrupt pitfalls

1. **Drain every shared channel before calling `InterruptUnmask()`:** On `mioe3680_pci`, ch0 and ch1 share one level-triggered PCI INTx pin. Unmasking before draining both causes an interrupt storm.
2. **Loop on `SJA_SR & SJA_SR_RBS`, not `SJA_RMC`:** QEMU's `can_sja1000.c` returns `0xFF` for `SJA_RMC` (`0x1D`). Polling `SJA_SR & SJA_SR_RBS` (`0x01`) and writing `SJA_CMR = SJA_CMR_RRB` (`0x04`) works on both QEMU and real SJA1000 silicon.
3. **Never read `SJA_IR` (`0x03`) inside diagnostic register dumps:** Reading `SJA_IR` clears pending hardware interrupt flags. `sja1000_dump_regs()` explicitly skips `SJA_IR`.

## Expose /dev/can0 and /dev/can1 with resmgr_attach and devctl()
Duration: 6:00

Wrap each channel as a standard QNX character device so any process can use `open()`, `read()`, `write()`, `poll()`, and `devctl()`:

```c
dispatch_t *dpp = dispatch_create();

static resmgr_connect_funcs_t cf;
static resmgr_io_funcs_t iof;
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
iof.read      = io_read;
iof.write     = io_write;
iof.devctl    = io_devctl;
iof.notify    = io_notify;
iof.unblock   = io_unblock;
iof.close_ocb = io_close_ocb;

for (uint32_t i = 0; i < g_channel_count; i++) {
    struct can_channel *ch = &g_channels[i];
    iofunc_attr_init(&ch->attr, S_IFCHR | 0666, NULL, NULL);
    resmgr_attach(dpp, &ra, ch->pci_info.dev_path, _FTYPE_ANY, 0, &cf, &iof, ch);
}
```

### Enforcing driver trust boundaries

| Violation | Entry Point | Returned `errno` | Counter |
|---|---|---|---|
| `dlc > 8`, SFF `id > 0x7FF`, EFF `id > 0x1FFFFFFF`, bad TX flags, or non-multiple write size | `write()` | `EINVAL` | `invalid_rejected` |
| Unsupported bitrate (anything other than 125k / 250k / 500k / 1M bps) | `DCMD_CAN_SET_BITRATE` | `EINVAL` | `invalid_rejected` |
| TX attempted while channel is in `CAN_MODE_LISTEN_ONLY` | `write()` | `EPERM` | `listen_only_rejected` |
| TX attempted while controller is in `CAN_STATE_BUS_OFF` | `write()` | `ENETDOWN` | `bus_off_rejected` |
| Non-blocking `read()` with empty RX ring | `read()` | `EAGAIN` | (normal flow) |
| Unknown `devctl()` command | `devctl()` | `ENOTTY` | (normal flow) |

## Test SJA1000 Register Logic on macOS/Linux
Duration: 4:00

`dev-can-pci` isolates SJA1000 PeliCAN register sequencing in [`qnx/sja1000.c`](https://github.com/himanshu748/dev-can-pci/blob/main/qnx/sja1000.c) behind a 2-function hardware interface (`read_reg`, `write_reg`). On macOS/Linux, `qnx/test/sja1000_emu.c` implements a register-faithful fake SJA1000 chip bank (including MIOe-3680 stride-4 addressing, Kvaser S5920 `INTCSR` bit-13 gating, and `SJA_RMC == 0xFF`).

Run the host suite anywhere with a C11 compiler:

```bash
make -C qnx test
```

All 8 unit/emulator tests pass (`test_bitrate_table_and_validation`, `test_boundary_frame_rejection`, `test_dual_mioe3680_sff_eff_rtr_roundtrip`, `test_hardware_acceptance_filter_sff_and_eff`, `test_kvaser_s5920_irq_gating`, `test_listen_only_and_bus_off_recovery`, `test_ring_overflow_and_latency_percentiles`, `test_register_dump_does_not_clear_ir`).

## Verify Frames, Filters, and Bus-Off Recovery on QNX 8.0
Duration: 5:00

Inside the booted QNX 8.0 guest:

```bash
/system/pcican/canstat /dev/can0 -r
/system/pcican/canstat /dev/can1

/system/pcican/candump /dev/can1 -n 3 &
/system/pcican/cansend /dev/can0 123#DEADBEEF01020304
/system/pcican/cansend /dev/can0 18DAF110#02010D00 -e
/system/pcican/cansend /dev/can0 3A5#R4
```

### Hardware acceptance filter gotcha (`AMR2 = 0xFF`, `AMR3 = 0xFF`)

In SJA1000 PeliCAN Single Filter Mode (`MOD.AFM = 1`) for 11-bit Standard frames, `ACR0..1`/`AMR0..1` filter the 11-bit ID and RTR bit, while **`ACR2..3`/`AMR2..3` filter payload bytes `data[0]` and `data[1]`**. Setting `AMR2 = 0xFF` and `AMR3 = 0xFF` enables ID-only SFF filtering. Test it via `can_gateway`:

```bash
curl -fsS -X POST http://127.0.0.1:8080/api/test/filter
```

### Automated 7-check QNX 8.0 verifier

From the host against a fresh QNX boot:

```bash
capture=$(mktemp -d)
./scripts/verify-qnx.sh "$capture/run.json"
```

Verified on QNX OS 8.0.0 x86_64 in QEMU on 2026-12-08 for both `mioe3680_pci` (7/7 checks, 100/100 burst frames, p50 83 µs / p99 358 µs IRQ latency, 63 µs Bus-Off recovery) and `kvaser_pci` (7/7 checks, 100/100 burst frames, 66 µs Bus-Off recovery). See the [live offline evidence viewer](https://himanshu748.github.io/dev-can-pci/).

## Where to Go Next
Duration: 2:00

- Inspect the full driver source in [`himanshu748/dev-can-pci`](https://github.com/himanshu748/dev-can-pci): `qnx/dev_can_pci.c`, `qnx/sja1000.c`, and `qnx/can_abi.h`.
- Boot with `CAN_CARD=kvaser_pci ./scripts/run.sh` to verify Kvaser PCICANx (`VID=0x10E8 DID=0x8406`, `stride=1`, `S5920 INTCSR` bit 13).
- [QNX 8.0 PCI Server & `<pci/pci.h>` Reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.pci/topic/about.html)
- [`InterruptAttachEvent()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/i/interruptattachevent.html)
- [Writing a Resource Manager](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.resmgr/topic/about.html)
- [`mmap_device_io()`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/mmap_device_io.html)
