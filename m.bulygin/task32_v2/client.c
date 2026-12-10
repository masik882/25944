#define _POSIX_C_SOURCE 200809L

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "socket_io.h"

static int connect_server(const struct sockaddr_un *address, int demo)
{
    for (int attempt = 0; ; attempt++) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        int error;

        if (fd == -1)
            return -1;
        if (connect(fd, (const struct sockaddr *)address, sizeof(*address)) == 0)
            return fd;

        error = errno;
        close(fd);
        if (!demo || attempt == 20 ||
            (error != ENOENT && error != ECONNREFUSED && error != EINTR)) {
            errno = error;
            return -1;
        }
        (void)poll(NULL, 0, 100);
    }
}

static int send_demo(int fd, unsigned char id)
{
    static const char first[] = "test1 test2 test3\n";
    static const char second[] = "test4 test5 test6\n";

    if (write_all(fd, &id, sizeof(id)) == -1)
        return -1;

    for (int line = 0; line < 5; line++) {
        if (id == 1) {
            for (size_t i = 0; i < sizeof(first) - 1; i++) {
                if (write_all(fd, first + i, 1) == -1)
                    return -1;
            }
        } else {
            if (write_all(fd, second, sizeof(second) - 1) == -1)
                return -1;
        }
    }
    return 0;
}

static int send_input(int fd)
{
    char buffer[256];

    for (;;) {
        ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));

        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0) {
            perror("read stdin");
            return EXIT_FAILURE;
        }
        if (count == 0)
            return EXIT_SUCCESS;
        if (write_all(fd, buffer, (size_t)count) == -1) {
            perror("write socket");
            return EXIT_FAILURE;
        }
    }
}

int main(int argc, char *argv[])
{
    struct sockaddr_un address;
    const char *name = strrchr(argv[0], '/');
    unsigned char id = 0;
    int fd;
    int status;

    name = name == NULL ? argv[0] : name + 1;
    if (strcmp(name, "client1") == 0)
        id = 1;
    else if (strcmp(name, "client2") == 0)
        id = 2;

    if (argc > 2) {
        fprintf(stderr, "Usage: %s [socket-path]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (make_address(&address, argc == 2 ? argv[1] : SOCKET_PATH) == -1) {
        perror("socket path");
        return EXIT_FAILURE;
    }
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signal");
        return EXIT_FAILURE;
    }
    fd = connect_server(&address, id != 0);
    if (fd == -1) {
        perror("connect");
        return EXIT_FAILURE;
    }

    if (id == 0) {
        status = send_input(fd);
    } else if (send_demo(fd, id) == -1) {
        perror("write socket");
        status = EXIT_FAILURE;
    } else {
        status = EXIT_SUCCESS;
    }
    close(fd);
    return status;
}

