/* A two-slot journal on a raw disk. Each commit goes to the slot that does NOT
 * hold the newest record, so a write cut short can only damage the older one.
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef JOURNAL_H
#define JOURNAL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define SLOT 512 /* one disk sector */
#define MAGIC 0x434f554eu

struct record {
    uint32_t magic;
    uint32_t version;
    uint64_t seq;   /* which write is newer */
    uint32_t count; /* the job's progress */
    uint32_t crc;   /* over everything above */
};

static uint32_t crc32_of(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t c = 0xffffffffu;
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) {
            c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

/* Returns the slot holding the newest valid record, or -1 if there is none. */
static int journal_load(int fd, struct record *out)
{
    int found = -1;
    for (int slot = 0; slot < 2; slot++) {
        uint8_t raw[SLOT];
        struct record r;
        if (pread(fd, raw, SLOT, (off_t)slot * SLOT) != SLOT) {
            continue;
        }
        memcpy(&r, raw, sizeof r);
        if (r.magic != MAGIC || r.crc != crc32_of(&r, offsetof(struct record, crc))) {
            continue; /* empty, or torn: believe the other slot */
        }
        if (found == -1 || (int64_t)(r.seq - out->seq) > 0) {
            *out = r;
            found = slot;
        }
    }
    return found;
}

/* bytes is normally SLOT. A smaller number imitates a write that power cut short. */
static int journal_commit(int fd, uint32_t count, size_t bytes)
{
    struct record old, r;
    int slot = journal_load(fd, &old);
    uint8_t raw[SLOT];
    memset(&r, 0, sizeof r);
    r.magic = MAGIC;
    r.version = 1;
    r.seq = slot == -1 ? 1 : old.seq + 1;
    r.count = count;
    r.crc = crc32_of(&r, offsetof(struct record, crc));
    memset(raw, 0, sizeof raw);
    memcpy(raw, &r, sizeof r);
    if (pwrite(fd, raw, bytes, (off_t)(slot == 0 ? 1 : 0) * SLOT) != (ssize_t)bytes) {
        return -1;
    }
    return fsync(fd); /* on the disk before we act on it */
}

#endif
