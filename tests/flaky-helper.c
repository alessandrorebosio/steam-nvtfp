/*
 * Stands between the shim and the real nvtfp-helper (NVTFP_TEST_HELPER) and
 * answers the first SETUP with "out of memory, retry" (see tests/gl.sh).
 */
#define _GNU_SOURCE
#include "../src/nvtfp-proto.h"
#include <fcntl.h>
#include <stdio.h>

int main(void) {
    int sv[2], fd, refused = 0;
    const char *real = getenv("NVTFP_TEST_HELPER");
    if (!real || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) return 1;
    int up = fcntl(NVTFP_SOCK_FD, F_DUPFD_CLOEXEC, 10);
    pid_t p = fork();
    if (p < 0) return 1;
    if (p == 0) {
        dup2(sv[1], NVTFP_SOCK_FD);
        execl(real, "nvtfp-helper", (char *)NULL);
        _exit(1);
    }
    close(sv[1]);
    NvtfpRep r;
    NvtfpReq q;
    if (!nvtfp_recv(sv[0], &r, sizeof(r), &fd)) return 1;
    nvtfp_send(up, &r, sizeof(r), -1);
    while (nvtfp_recv(up, &q, sizeof(q), &fd)) {
        if (q.op == NVTFP_OP_SETUP && !refused++) {
            r = (NvtfpRep){ .status = NVTFP_RETRY };
            if (fd >= 0) close(fd);
            fd = -1;
        } else {
            nvtfp_send(sv[0], &q, sizeof(q), fd);
            if (fd >= 0) close(fd);
            if (!nvtfp_recv(sv[0], &r, sizeof(r), &fd)) return 1;
        }
        nvtfp_send(up, &r, sizeof(r), fd);
        if (fd >= 0) close(fd);
    }
    return 0;
}
