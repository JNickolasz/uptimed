#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "server.h"

int main(void) {
    uint16_t port = 8080;
    const char *env = getenv("UPTIMED_PORT");
    
    if (env != NULL && env[0] != '\0') {
        errno = 0;
        char *end = NULL;
        unsigned long val = strtoul(env, &end, 10);

        if (errno != 0 || *end != '\0' || val < 1 || val > 65535) {
            fprintf(stderr, "UPTIMED_PORT inválida\n");
            return 1;
        } else {
            port = (uint16_t)val;
        }
    }

    if (server_run(port) < 0) {
        return 1;
    }
    return 0;
}