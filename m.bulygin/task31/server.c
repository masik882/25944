#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "socket_io.h"

#define MAX_CLIENTS 64

static const char *socket_path;

static void stop_server(int signal_number)
{
    (void)unlink(socket_path);
    _exit(128 + signal_number);
}

static int set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);

    if (flags == -1)
        return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

static void accept_client(int listener, struct pollfd *slot)
{
    int fd = accept(listener, NULL, NULL);

    if (fd == -1) {
        if (errno != EINTR && !would_block())
            perror("accept");
        return;
    }
    if (set_nonblocking(fd) == -1) {
        perror("fcntl client");
        close(fd);
        return;
    }
    slot->fd = fd;
    slot->revents = 0;
}

static int handle_client(struct pollfd *slot, int *first_byte)
{
    unsigned char byte;
    ssize_t count = read(slot->fd, &byte, sizeof(byte));

    if (count > 0) {
        if (*first_byte) {
            *first_byte = 0;
            if (byte == 1 || byte == 2) {
                fprintf(stderr, "[poll] Client %u connected (fd %d).\n",
                        (unsigned int)byte, slot->fd);
                return 0;
            }
        }
        byte = (unsigned char)toupper(byte);
        if (write_all(STDOUT_FILENO, &byte, sizeof(byte)) == -1) {
            perror("write stdout");
            return -1;
        }
        return 0;
    }
    if (count < 0) {
        if (errno == EINTR ||
            (would_block() && !(slot->revents & (POLLHUP | POLLERR))))
            return 0;
        if (!would_block())
            perror("read socket");
    }

    close(slot->fd);
    slot->fd = -1;
    return 0;
}

static int serve(int listener, int demo)
{
    struct pollfd fds[MAX_CLIENTS + 1];
    int first_byte[MAX_CLIENTS + 1] = {0};
    int accepted = 0;
    int finished = 0;
    int status = EXIT_FAILURE;

    fds[0] = (struct pollfd){listener, POLLIN, 0};
    for (int i = 1; i <= MAX_CLIENTS; i++)
        fds[i] = (struct pollfd){-1, POLLIN, 0};

    for (;;) {
        int free_slot = 0;

        for (int i = 1; i <= MAX_CLIENTS; i++) {
            if (fds[i].fd == -1) {
                free_slot = i;
                break;
            }
        }
        fds[0].events = free_slot && (!demo || accepted < 2) ? POLLIN : 0;
        if (poll(fds, MAX_CLIENTS + 1, -1) == -1) {
            if (errno == EINTR)
                continue;
            perror("poll");
            break;
        }
        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "Listening socket failed.\n");
            break;
        }
        if (free_slot && (fds[0].revents & POLLIN)) {
            accept_client(listener, &fds[free_slot]);
            if (demo && fds[free_slot].fd != -1) {
                first_byte[free_slot] = 1;
                accepted++;
            }
        }

        /* Read at most one byte from each ready client per poll cycle. */
        for (int i = 1; i <= MAX_CLIENTS; i++) {
            if (fds[i].fd == -1 ||
                !(fds[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
                continue;
            if (handle_client(&fds[i], &first_byte[i]) == -1)
                goto cleanup;
            if (demo && fds[i].fd == -1)
                finished++;
        }
        if (demo && finished == 2) {
            status = EXIT_SUCCESS;
            break;
        }
    }

cleanup:
    for (int i = 1; i <= MAX_CLIENTS; i++) {
        if (fds[i].fd != -1)
            close(fds[i].fd);
    }
    return status;
}

int main(int argc, char *argv[])
{
    struct sockaddr_un address;
    struct sigaction action = {0};
    int demo = argc > 1 && strcmp(argv[1], "--demo") == 0;
    int path_arg = demo ? 2 : 1;
    int listener;
    int status = EXIT_FAILURE;

    if (argc > path_arg + 1) {
        fprintf(stderr, "Usage: %s [--demo] [socket-path]\n", argv[0]);
        return EXIT_FAILURE;
    }
    socket_path = argc > path_arg ? argv[path_arg] : SOCKET_PATH;
    if (make_address(&address, socket_path) == -1) {
        perror("socket path");
        return EXIT_FAILURE;
    }
    listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener == -1) {
        perror("socket");
        return EXIT_FAILURE;
    }
    if (bind(listener, (const struct sockaddr *)&address, sizeof(address)) == -1) {
        perror("bind");
        close(listener);
        return EXIT_FAILURE;
    }

    action.sa_handler = stop_server;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1 ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signal handler");
    } else if (set_nonblocking(listener) == -1) {
        perror("fcntl listener");
    } else if (listen(listener, MAX_CLIENTS) == -1) {
        perror("listen");
    } else {
        fprintf(stderr, "Listening on %s\n", socket_path);
        status = serve(listener, demo);
    }

    close(listener);
    if (unlink(socket_path) == -1) {
        perror("unlink socket");
        return EXIT_FAILURE;
    }
    return status;
}
