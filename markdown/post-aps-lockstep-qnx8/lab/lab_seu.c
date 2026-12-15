#define _POSIX_C_SOURCE 200809L

#include "lab_proto.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int find_target(uint32_t lane_id, pid_t *out_pid, uint64_t *out_vaddr) {
    FILE *fp = fopen(LAB_MAP_FILE, "r");
    if (!fp) return -1;
    uint32_t id = 0U;
    int pid = 0;
    unsigned long long vaddr = 0ULL;
    while (fscanf(fp, "%u %d 0x%llx", &id, &pid, &vaddr) == 3) {
        if (id == lane_id && pid > 0 && vaddr != 0ULL) {
            fclose(fp);
            *out_pid   = (pid_t)pid;
            *out_vaddr = (uint64_t)vaddr;
            return 0;
        }
    }
    fclose(fp);
    return -1;
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <sdc|sefi|crash> <lane_id 0..2>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char *mode = argv[1];
    uint32_t lane_id = (uint32_t)strtoul(argv[2], NULL, 10);
    uint32_t offset = 0U;
    uint8_t mask = 0U;

    if (strcmp(mode, "sdc") == 0) {
        offset = LAB_OFF_INTEG_EXP;
        mask   = LAB_MASK_INTEG_EXP;
    } else if (strcmp(mode, "sefi") == 0) {
        offset = LAB_OFF_FILTER_ITERS;
        mask   = LAB_MASK_FILTER_ITERS;
    } else if (strcmp(mode, "crash") == 0) {
        offset = LAB_OFF_GUARD_PTR;
        mask   = LAB_MASK_GUARD_PTR;
    } else {
        fprintf(stderr, "Unknown mode '%s' (expected sdc | sefi | crash)\n", mode);
        return EXIT_FAILURE;
    }

    pid_t pid = 0;
    uint64_t base = 0ULL;
    if (find_target(lane_id, &pid, &base) != 0) {
        fprintf(stderr, "Lane %u not found in %s (start lab-arbiter first)\n", lane_id, LAB_MAP_FILE);
        return EXIT_FAILURE;
    }

    char as_path[64];
    snprintf(as_path, sizeof(as_path), "/proc/%d/as", (int)pid);
    int fd = open(as_path, O_RDWR);
    if (fd == -1) {
        fprintf(stderr, "open(%s, O_RDWR) failed: %s (check --secure-procfs=no)\n",
                as_path, strerror(errno));
        return EXIT_FAILURE;
    }

    off_t addr = (off_t)(base + (uint64_t)offset);
    uint8_t old_b = 0U;
    if (lseek(fd, addr, SEEK_SET) == (off_t)-1 || read(fd, &old_b, 1) != 1) {
        perror("read /proc/<pid>/as");
        close(fd);
        return EXIT_FAILURE;
    }

    uint8_t new_b = (uint8_t)(old_b ^ mask);
    if (lseek(fd, addr, SEEK_SET) == (off_t)-1 || write(fd, &new_b, 1) != 1) {
        perror("write /proc/<pid>/as");
        close(fd);
        return EXIT_FAILURE;
    }
    close(fd);

    printf("lab-seu [%s] -> Lane %u (pid=%d) @ 0x%llx : 0x%02x -> 0x%02x (XOR 0x%02x)\n",
           mode, lane_id, (int)pid, (unsigned long long)addr,
           (unsigned)old_b, (unsigned)new_b, (unsigned)mask);
    return EXIT_SUCCESS;
}
