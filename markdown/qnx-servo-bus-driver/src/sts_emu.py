#!/usr/bin/env python3
"""sts_emu.py - byte-level emulator of a Feetech STS servo bus (no hardware needed).

It is a TCP server. A host program connects to it directly; QEMU connects to it
as the back end of a guest UART (-serial tcp:127.0.0.1:5555), so the QNX driver
sees real serial bytes. Python 3.8+ standard library only.

Servos are deterministic: every time the bus handles a packet, each servo with
torque on moves up to --step ticks toward its goal. There is no wall clock, so
the same requests always give the same answers.

Faults (for the "break the bus" steps):
  --corrupt-every N   flip the checksum of every Nth status reply
  --noise-every N     send 3 garbage bytes before every Nth status reply
  --silent ID         servo ID never answers (as if unplugged)

SPDX-License-Identifier: Apache-2.0
"""
import argparse
import socket
import sys

PING, READ, WRITE, SYNC_READ, SYNC_WRITE = 0x01, 0x02, 0x03, 0x82, 0x83
REG_TORQUE, REG_GOAL, REG_POS, REG_SPEED, REG_LOAD, REG_STATUS = 0x28, 0x2A, 0x38, 0x3A, 0x3C, 0x41
BROADCAST = 0xFE


def checksum(body):
    return (~sum(body)) & 0xFF


def packet(sid, code, params=b""):
    body = bytes([sid, len(params) + 2, code]) + bytes(params)
    return b"\xff\xff" + body + bytes([checksum(body)])


class Servo:
    def __init__(self, sid, step):
        self.id = sid
        self.step = step
        self.mem = bytearray(0x50)
        self.set16(REG_POS, 2048)
        self.set16(REG_GOAL, 2048)
        self.mem[REG_TORQUE] = 1

    def get16(self, a):
        return self.mem[a] | (self.mem[a + 1] << 8)

    def set16(self, a, v):
        self.mem[a] = v & 0xFF
        self.mem[a + 1] = (v >> 8) & 0xFF

    def advance(self):
        pos, goal = self.get16(REG_POS), self.get16(REG_GOAL)
        if not self.mem[REG_TORQUE]:
            self.set16(REG_SPEED, 0)
            self.set16(REG_LOAD, 0)
            return
        d = max(-self.step, min(self.step, goal - pos))
        self.set16(REG_POS, pos + d)
        speed = abs(d) * 20  # ticks per simulated second at a 20 Hz bus cycle
        self.set16(REG_SPEED, speed | (0x8000 if d < 0 else 0))
        load = min(1000, abs(goal - pos))  # toy load: grows with the remaining error
        self.set16(REG_LOAD, load | (0x400 if d < 0 else 0))
        self.mem[REG_STATUS] = 0

    def write(self, addr, data):
        if addr + len(data) > len(self.mem):
            return 0x08  # range error bit
        self.mem[addr:addr + len(data)] = data
        self.set16(REG_GOAL, min(4095, self.get16(REG_GOAL)))  # the servo clamps its goal
        return 0

    def read(self, addr, n):
        if addr + n > len(self.mem):
            return None
        return bytes(self.mem[addr:addr + n])


class Bus:
    def __init__(self, ids, step, corrupt_every, noise_every, silent, verbose):
        self.servos = {i: Servo(i, step) for i in ids}
        self.corrupt_every = corrupt_every
        self.noise_every = noise_every
        self.silent = set(silent)
        self.verbose = verbose
        self.replies = 0
        self.buf = bytearray()

    def log(self, *a):
        if self.verbose:
            print("sts-emu:", *a, flush=True)

    def reply(self, sid, err, params=b""):
        if sid in self.silent:
            self.log(f"id {sid} is silent (fault)")
            return b""
        self.replies += 1
        out = b""
        if self.noise_every and self.replies % self.noise_every == 0:
            out += b"\x00\xff\x13"  # garbage: a NUL, a lone FF, a stray byte
            self.log("injecting 3 noise bytes")
        p = bytearray(packet(sid, err, params))
        if self.corrupt_every and self.replies % self.corrupt_every == 0:
            p[-1] ^= 0x5A
            self.log("corrupting checksum of this reply")
        return out + bytes(p)

    def handle(self, sid, instr, params):
        for s in self.servos.values():
            s.advance()
        if instr == PING and sid in self.servos:
            return self.reply(sid, 0)
        if instr == READ and sid in self.servos and len(params) == 2:
            data = self.servos[sid].read(params[0], params[1])
            return self.reply(sid, 0x08 if data is None else 0, data or b"")
        if instr == WRITE and len(params) >= 2:
            if sid == BROADCAST:
                for s in self.servos.values():
                    s.write(params[0], params[1:])
                return b""
            if sid in self.servos:
                return self.reply(sid, self.servos[sid].write(params[0], params[1:]))
        if instr == SYNC_WRITE and sid == BROADCAST and len(params) >= 2:
            addr, ln = params[0], params[1]
            rest = params[2:]
            for k in range(0, len(rest) - ln, ln + 1):
                tid = rest[k]
                if tid in self.servos:
                    self.servos[tid].write(addr, rest[k + 1:k + 1 + ln])
            return b""
        if instr == SYNC_READ and sid == BROADCAST and len(params) >= 2:
            out = b""
            for tid in params[2:]:
                if tid in self.servos:
                    data = self.servos[tid].read(params[0], params[1]) or b""
                    out += self.reply(tid, 0, data)
            return out
        return b""  # unknown id or instruction: a real bus stays silent

    def feed(self, data):
        """Consume bytes; return the bytes to send back."""
        self.buf += data
        out = b""
        while True:
            i = self.buf.find(b"\xff\xff")
            if i < 0:
                self.buf = self.buf[-1:] if self.buf[-1:] == b"\xff" else bytearray()
                return out
            del self.buf[:i]
            while len(self.buf) > 2 and self.buf[2] == 0xFF:
                del self.buf[0]
            if len(self.buf) < 4:
                return out
            sid, ln = self.buf[2], self.buf[3]
            if ln < 2:
                del self.buf[:2]
                continue
            total = 4 + ln
            if len(self.buf) < total:
                return out
            pkt = bytes(self.buf[:total])
            del self.buf[:total]
            body = pkt[2:-1]
            if checksum(body) != pkt[-1]:
                self.log("dropped request with bad checksum")
                continue
            instr, params = pkt[4], pkt[5:-1]
            self.log(f"req id={sid} instr=0x{instr:02X} params={params.hex()}")
            out += self.handle(sid, instr, params)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5555)
    ap.add_argument("--ids", default="1,2,3,4,5,6", help="servo ids on the bus")
    ap.add_argument("--step", type=int, default=40, help="max ticks a servo moves per bus packet")
    ap.add_argument("--corrupt-every", type=int, default=0)
    ap.add_argument("--noise-every", type=int, default=0)
    ap.add_argument("--silent", default="", help="comma-separated ids that never answer")
    ap.add_argument("--once", action="store_true", help="exit after the first client disconnects")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    ids = [int(x) for x in a.ids.split(",") if x]
    silent = [int(x) for x in a.silent.split(",") if x]
    bus = Bus(ids, a.step, a.corrupt_every, a.noise_every, silent, a.verbose)

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((a.host, a.port))
    srv.listen(1)
    print(f"sts-emu listening on {a.host}:{srv.getsockname()[1]} servos={ids}", flush=True)
    try:
        while True:
            conn, peer = srv.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            bus.log(f"client connected from {peer[0]}:{peer[1]}")
            bus.buf = bytearray()
            with conn:
                while True:
                    data = conn.recv(4096)
                    if not data:
                        break
                    out = bus.feed(data)
                    if out:
                        conn.sendall(out)
            bus.log("client disconnected")
            if a.once:
                return 0
    except KeyboardInterrupt:
        return 0
    finally:
        srv.close()


if __name__ == "__main__":
    sys.exit(main())
