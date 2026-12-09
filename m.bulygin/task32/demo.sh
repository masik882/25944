#!/bin/sh
set -eu

cd "$(dirname "$0")"
for binary in server client1 client2; do
    if [ ! -f "$binary" ] || [ ! -x "$binary" ]; then
        printf 'Не найден исполняемый файл %s. Сначала выполните make в task32.\n' "$binary" >&2
        exit 1
    fi
done

dir=$(mktemp -d /tmp/task32-demo.XXXXXX)
sock=$dir/s
server_pid=
client1_pid=
client2_pid=

cleanup() {
    for pid in "$client1_pid" "$client2_pid" "$server_pid"; do
        if [ -n "$pid" ]; then
            kill -TERM "$pid" 2>/dev/null || :
            wait "$pid" 2>/dev/null || :
        fi
    done
    rm -f "$sock"
    rmdir "$dir"
}
trap cleanup 0
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

monotonic_ms() {
    LC_ALL=C perl -MTime::HiRes=clock_gettime,CLOCK_MONOTONIC -e 'printf "%.0f\n", 1000 * clock_gettime(CLOCK_MONOTONIC)'
}

start_ms=$(monotonic_ms)
./server --demo-bytewise "$sock" &
server_pid=$!

if ! LC_ALL=C perl -MTime::HiRes=sleep -e '
    my ($socket, $pid) = @ARGV;
    for (1 .. 200) {
        exit 1 unless kill 0, $pid;
        exit 0 if -S $socket;
        sleep 0.01;
    }
    exit 1;
' "$sock" "$server_pid"; then
    printf '%s\n' 'Сервер не создал сокет. Если он не распознаёт --demo-bytewise, обновите server.c и выполните make в task32.' >&2
    exit 1
fi

# Оба клиента запускаются параллельно. Сервер завершится после двух EOF.
./client1 "$sock" &
client1_pid=$!
./client2 "$sock" &
client2_pid=$!

wait "$client1_pid"
client1_pid=
wait "$client2_pid"
client2_pid=
wait "$server_pid"
server_pid=
end_ms=$(monotonic_ms)
printf 'Время выполнения: %d мс\n' "$((end_ms - start_ms))"
