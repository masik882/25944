#define _POSIX_C_SOURCE 200809L

#include <aio.h>
#include <ctype.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "socket_io.h"

#define MAX_CLIENTS 64
#define BUF_SIZE 256

struct client {
    int fd;
    int first_byte;
    struct aiocb cb;
    unsigned char buffer[BUF_SIZE];
};

static struct client clients[MAX_CLIENTS];
static volatile sig_atomic_t stop;
static volatile sig_atomic_t wake_fd;

static void wake_server(int signal_number)
{
    int saved_errno = errno;
    unsigned char notification = 1;

    (void)signal_number;
    /* A full pipe already has a notification waiting for the main loop. */
    (void)write(wake_fd, &notification, sizeof(notification));
    errno = saved_errno;
}

static void stop_server(int signal_number)
{
    stop = 1;
    wake_server(signal_number);
}

static int set_nonblocking(int fd, int enabled)
{
    int flags = fcntl(fd, F_GETFL);

    if (flags == -1)
        return -1;
    return fcntl(fd, F_SETFL, enabled ? flags | O_NONBLOCK : flags & ~O_NONBLOCK);
}

static int setup_signals(int fd)
{
    struct sigaction action = {0};

    wake_fd = fd;
    action.sa_handler = wake_server;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGRTMIN, &action, NULL) == -1)
        return -1;
    action.sa_handler = stop_server;
    if (sigaction(SIGINT, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1 ||
        sigaction(SIGHUP, &action, NULL) == -1 ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        return -1;
    return 0;
}

static int start_read(struct client *client, size_t read_size)
{
    memset(&client->cb, 0, sizeof(client->cb));
    client->cb.aio_fildes = client->fd;
    client->cb.aio_buf = client->buffer;
    client->cb.aio_nbytes = read_size;
    client->cb.aio_sigevent.sigev_notify = SIGEV_SIGNAL;
    client->cb.aio_sigevent.sigev_signo = SIGRTMIN;
    return aio_read(&client->cb);
}

static void close_client(struct client *client)
{
    close(client->fd);
    client->fd = -1;
}

/* Return 1 at EOF, 0 while the server may continue, and -1 on a fatal error. */
static int finish_read(struct client *client, int demo, size_t read_size)
{
    int error = aio_error(&client->cb);
    ssize_t count;
    size_t start = 0;

    if (error == EINPROGRESS)
        return 0;
    if (error == -1) {
        perror("aio_error");
        return -1;
    }
    count = aio_return(&client->cb);
    if (error != 0 || count < 0) {
        if (error != 0)
            errno = error;
        perror("aio read");
        close_client(client);
        return demo ? -1 : 0;
    }
    if (count == 0) {
        close_client(client);
        return 1;
    }

    if (client->first_byte) {
        unsigned char id = client->buffer[0];

        client->first_byte = 0;
        if (id == 1 || id == 2) {
            fprintf(stderr, "[aio] Client %u connected (fd %d).\n",
                    (unsigned int)id, client->fd);
            start = 1;
        }
    }
    for (size_t i = start; i < (size_t)count; i++)
        client->buffer[i] = (unsigned char)toupper(client->buffer[i]);

    if (write_all(STDOUT_FILENO, client->buffer + start, (size_t)count - start) == -1) {
        perror("write stdout");
        return -1;
    }
    if (start_read(client, read_size) == -1) {
        perror("aio_read");
        close_client(client);
        return demo ? -1 : 0;
    }
    return 0;
}

static int serve(int listener, int notify_fd, int demo, int bytewise)
{
    struct pollfd fds[] = {{listener, POLLIN, 0}, {notify_fd, POLLIN, 0}};
    size_t read_size = bytewise ? 1 : BUF_SIZE;
    struct client *first_client = NULL;
    int accepted = 0;
    int finished = 0;

    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = -1;

    while (!stop) {
        struct client *slot = NULL;

        for (int i = 0; i < MAX_CLIENTS; i++) {
            if (clients[i].fd == -1) {
                slot = &clients[i];
                break;
            }
        }

        /* poll waits for connections and notifications. AIO reads client data. */
        fds[0].events = slot && (!demo || accepted < 2) ? POLLIN : 0;
        if (poll(fds, 2, -1) == -1) {
            if (errno == EINTR)
                continue;
            perror("poll");
            return EXIT_FAILURE;
        }
        if (stop)
            break;

        if (fds[1].revents & POLLIN) {
            unsigned char notifications[128];

            if (read(notify_fd, notifications, sizeof(notifications)) == -1 &&
                errno != EINTR) {
                perror("read AIO notifications");
                return EXIT_FAILURE;
            }
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i].fd != -1) {
                    int result = finish_read(&clients[i], demo, read_size);

                    if (result == -1)
                        return EXIT_FAILURE;
                    if (demo)
                        finished += result;
                }
            }
            if (demo && finished == 2)
                break;
        }

        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "Listening socket failed.\n");
            return EXIT_FAILURE;
        }
        if (slot && (fds[0].revents & POLLIN)) {
            int fd = accept(listener, NULL, NULL);

            if (fd == -1) {
                if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;
                perror("accept");
                return EXIT_FAILURE;
            }
            if (set_nonblocking(fd, 0) == -1) {
                perror("fcntl client");
                close(fd);
                if (demo)
                    return EXIT_FAILURE;
                continue;
            }
            slot->fd = fd;
            slot->first_byte = demo;
            if (demo)
                accepted++;

            /* Let both demo clients connect before reading either stream. */
            if (bytewise && accepted == 1) {
                first_client = slot;
                continue;
            }
            if (bytewise && start_read(first_client, read_size) == -1) {
                perror("aio_read");
                return EXIT_FAILURE;
            }
            if (start_read(slot, read_size) == -1) {
                perror("aio_read");
                close_client(slot);
                if (demo)
                    return EXIT_FAILURE;
            }
        }
    }
    return EXIT_SUCCESS;
}

int main(int argc, char *argv[])
{
    struct sockaddr_un address;
    int bytewise = argc > 1 && strcmp(argv[1], "--demo-bytewise") == 0;
    int demo = bytewise || (argc > 1 && strcmp(argv[1], "--demo") == 0);
    int path_arg = demo ? 2 : 1;
    const char *path = argc > path_arg ? argv[path_arg] : SOCKET_PATH;
    int listener;
    int notification[2];
    int status = EXIT_FAILURE;

    if (argc > path_arg + 1) {
        fprintf(stderr, "Usage: %s [--demo | --demo-bytewise] [socket-path]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (make_address(&address, path) == -1) {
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

    if (pipe(notification) == -1) {
        perror("pipe");
    } else {
        if (set_nonblocking(notification[1], 1) == -1 || set_nonblocking(listener, 1) == -1) {
            perror("fcntl");
        } else if (setup_signals(notification[1]) == -1) {
            perror("signal handler");
        } else if (listen(listener, MAX_CLIENTS) == -1) {
            perror("listen");
        } else {
            fprintf(stderr, "Listening on %s\n", path);
            status = serve(listener, notification[0], demo, bytewise);
        }
        close(notification[1]);
        close(notification[0]);
    }

    close(listener);
    if (unlink(path) == -1) {
        perror("unlink socket");
        return EXIT_FAILURE;
    }
    return status;
}
