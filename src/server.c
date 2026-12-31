#include "server.h"
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

static volatile sig_atomic_t g_shutdown = 0;
static void on_signal(int sig) { (void)sig; g_shutdown = 1; }

static int send_all(int fd, const char *p, size_t n) {
    while (n > 0) {
        ssize_t sent = send(fd, p, n, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) { continue; }
            return -1;
        } else if (sent >= 0) {
            p += sent;
            n -= (size_t)sent;
        }
    }
    return 0;
}

static void handle_client(int client_fd) {
    char buf[8192];
    size_t len = 0;

    while (len < sizeof(buf) -1) {
        ssize_t n = recv(client_fd, buf + len, sizeof(buf) - 1 - len, 0);
        
        if (n == 0) { return; }
        
        else if (n < 0) {
            
            if (errno == EINTR) {
                continue;
            } else {
                perror("recv");
                return;
            }
        }
        
        if (n > 0) {
            len += (size_t)n;
            buf[len] = '\0';
            
            if (strstr(buf, "\r\n\r\n") != NULL) { break; } 
        } 
    }

    printf("--- REQUEST ---\n%s----------------\n", buf);
    const char *resp = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 3\r\nConnection: close\r\n\r\nok\n";
    send_all(client_fd, resp, strlen(resp));
}

int server_run(uint16_t port) {

    struct sigaction sa = {0};
    sa.sa_handler = on_signal;
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return -1;
    }

    int opt =1;
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt");
        close(listen_fd);
        return -1;
    }

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, 128) < 0) {
        perror("listen");
        close(listen_fd);
        return -1;
    }

    printf("ouvindo na porta %u...\n", port);
    while(!g_shutdown) {
        int client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR && g_shutdown) {
                break;
            }
            perror("accept");
            continue;
        }

        printf("cliente conectado!\n");
        
        handle_client(client_fd);
        close(client_fd);
    }
    printf("servidor encerrado.\n");
    close(listen_fd);
    return 0;
}