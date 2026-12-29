#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static int run_capture(const char *cmd, char *out, size_t cap)
{
    FILE *p = popen(cmd, "r");
    if (!p) {
        return -1;
    }
    size_t used = 0;
    while (used + 1 < cap) {
        size_t n = fread(out + used, 1, cap - 1 - used, p);
        if (n == 0) {
            break;
        }
        used += n;
    }
    out[used] = '\0';
    int rc = pclose(p);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
}

int main(void)
{
    const char *bin = getenv("WUBUMEMORY_BIN");
    if (!bin || !*bin) {
        bin = "./build/wubumemory";
    }
    char cmd[1200];
    char out[4096];
    snprintf(cmd, sizeof(cmd), "%s health", bin);
    if (run_capture(cmd, out, sizeof(out)) != 0 ||
        strstr(out, "\"service\":\"wubumemory\"") == NULL) {
        fprintf(stderr, "FAIL: cli health output=%s\n", out);
        return 1;
    }
    snprintf(cmd, sizeof(cmd),
             "%s request POST /ns/cli/document '{\"content\":\"cli memory\"}'", bin);
    if (run_capture(cmd, out, sizeof(out)) != 0 ||
        strstr(out, "\"id\":\"doc_") == NULL) {
        fprintf(stderr, "FAIL: cli ingest output=%s\n", out);
        return 1;
    }
    printf("test_cli: ok\n");
    return 0;
}
