/*
 * hold: places a fault by kernel state instead of by time (step 9).
 *
 *   hold kill NAME     report what its first thread is doing as the kernel
 *                        sees it, stop the process, then SIGKILL it
 *   hold hold NAME     stop it, report, and keep it stopped until this tool
 *                        ends (the host resets the machine while it is held)
 *
 * Root only: it opens /proc/<pid>/as. A test tool, not part of the product.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <devctl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <unistd.h>

static int open_named(const char *name, pid_t *found)
{
    DIR *dir = opendir("/proc");
    struct dirent *e;
    while (dir && (e = readdir(dir)) != NULL) {
        pid_t pid = (pid_t)atoi(e->d_name);
        if (pid <= 0 || pid == getpid()) {
            continue;
        }
        char path[64];
        snprintf(path, sizeof path, "/proc/%d/as", (int)pid);
        int fd = open(path, O_RDWR);
        if (fd == -1) {
            continue;
        }
        struct {
            procfs_debuginfo info;
            char buffer[512];
        } map;
        if (devctl(fd, DCMD_PROC_MAPDEBUG_BASE, &map, sizeof map, NULL) == EOK) {
            const char *slash = strrchr(map.info.path, '/');
            if (strcmp(slash ? slash + 1 : map.info.path, name) == 0) {
                closedir(dir);
                *found = pid;
                return fd;
            }
        }
        close(fd);
    }
    if (dir) {
        closedir(dir);
    }
    return -1;
}

int main(int argc, char **argv)
{
    if (argc != 3 || (strcmp(argv[1], "kill") != 0 && strcmp(argv[1], "hold") != 0)) {
        fprintf(stderr, "usage: hold kill|hold NAME\n");
        return 2;
    }
    pid_t pid = 0;
    int fd = open_named(argv[2], &pid);
    if (fd == -1) {
        fprintf(stderr, "hold: no process named %s\n", argv[2]);
        return 1;
    }
    procfs_status status;
    memset(&status, 0, sizeof status);
    /* Read the state first: stopping the process would change what it reports. */
    status.tid = 1;
    int rc = devctl(fd, DCMD_PROC_TIDSTATUS, &status, sizeof status, NULL);
    if (rc != EOK) {
        fprintf(stderr, "hold: no thread status: %s\n", strerror(rc));
        return 1;
    }
    procfs_status stopped;
    memset(&stopped, 0, sizeof stopped);
    rc = devctl(fd, DCMD_PROC_STOP, &stopped, sizeof stopped, NULL);
    if (rc != EOK) {
        fprintf(stderr, "hold: cannot stop %s: %s\n", argv[2], strerror(rc));
        return 1;
    }
    printf("hold: %s thread 1 held in ", argv[2]);
    switch (status.state) {
    case STATE_RECEIVE:
        printf("STATE_RECEIVE, waiting for a message or pulse on its own channel %d\n",
               status.blocked.channel.chid);
        break;
    case STATE_REPLY:
        printf("STATE_REPLY, waiting for process %d to answer\n", (int)status.blocked.connect.pid);
        break;
    case STATE_SEND:
        printf("STATE_SEND, waiting for process %d to take its message\n", (int)status.blocked.connect.pid);
        break;
    case STATE_NANOSLEEP:
        printf("STATE_NANOSLEEP, asleep between two steps\n");
        break;
    case STATE_READY:
    case STATE_RUNNING:
        printf("%s\n", status.state == STATE_READY ? "STATE_READY" : "STATE_RUNNING");
        break;
    default:
        printf("state %d\n", (int)status.state);
        break;
    }
    fflush(stdout);
    if (strcmp(argv[1], "kill") == 0) {
        if (kill(pid, SIGKILL) == -1) {
            perror("hold: kill");
            return 1;
        }
        printf("hold: SIGKILL sent to %s\n", argv[2]);
        return 0;
    }
    printf("hold: holding\n");
    fflush(stdout);
    sleep(600);
    return 0;
}
