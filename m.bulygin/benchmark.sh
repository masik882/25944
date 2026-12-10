#!/bin/sh
set -eu

cd "$(dirname "$0")"
LC_ALL=C exec perl - "$@" <<'PERL'
use strict;
use warnings;
use File::Temp qw(tempdir);
use POSIX qw(_exit);
use Time::HiRes qw(clock_gettime CLOCK_MONOTONIC);

$| = 1;
my $buffered = @ARGV == 1 && $ARGV[0] eq '--buffered';
die "Usage: sh benchmark.sh [--buffered]\n" if @ARGV && !$buffered;
my $task32_mode = $buffered ? '--demo' : '--demo-bytewise';

my $input_path = 'test100.txt';
open my $input, '<:raw', $input_path or die "$input_path: $!\n";
my $payload = do { local $/; <$input> };
close $input or die "$input_path: $!\n";
die "$input_path must contain exactly 100 bytes.\n"
    unless defined $payload && length($payload) == 100;

my $dir = tempdir('socket-bench.XXXXXX', DIR => '/tmp', CLEANUP => 1);
my $socket = "$dir/s";
my $output_path = "$dir/output";
# Concurrent clients may have their bytes interleaved by either server.
my $expected = join '', sort split //, uc($payload) x 2;

sub child_error {
    my ($operation) = @_;
    print STDERR "$operation: $!\n";
    _exit(127);
}

sub launch {
    my ($children, $input_file, $output, $errors, $program, @args) = @_;
    my $pid = fork();
    die "fork: $!\n" unless defined $pid;
    if ($pid == 0) {
        open STDIN, '<:raw', $input_file or child_error($input_file)
            if defined $input_file;
        open STDOUT, '>&', $output or child_error('stdout') if defined $output;
        open STDERR, '>&', $errors or child_error('stderr') if defined $errors;
        exec { $program } $program, @args or child_error($program);
    }
    $children->{$pid} = $program;
    return $pid;
}

sub wait_success {
    my ($children, $pid) = @_;
    waitpid($pid, 0) == $pid or die "waitpid: $!\n";
    my $status = $?;
    my $program = delete $children->{$pid};
    die "$program failed (wait status $status).\n" if $status;
}

sub run_test {
    my ($task, $mode) = @_;
    my %children;
    open my $output, '>:raw', $output_path or die "$output_path: $!\n";
    pipe my $log, my $errors or die "pipe: $!\n";
    local $SIG{ALRM} = sub { die "$task: timed out.\n" };
    local $SIG{INT} = local $SIG{TERM} = local $SIG{HUP} =
        sub { die "$task: interrupted.\n" };

    alarm 30;
    my $elapsed = eval {
        my $server = launch(\%children, undef, $output, $errors,
                            "$task/server", $mode, $socket);
        close $errors;
        my $ready = <$log> // '';
        die "$task: server did not start listening. $ready\n"
            unless $ready eq "Listening on $socket\n";

        my $start = clock_gettime(CLOCK_MONOTONIC);
        my $first = launch(\%children, $input_path, undef, undef,
                           "$task/client", $socket);
        my $second = launch(\%children, $input_path, undef, undef,
                            "$task/client", $socket);
        wait_success(\%children, $first);
        wait_success(\%children, $second);
        wait_success(\%children, $server);
        1000 * (clock_gettime(CLOCK_MONOTONIC) - $start);
    };
    my $error = $@;
    alarm 0;
    if ($error ne '') {
        close $errors if defined fileno($errors);
        if (%children) {
            kill 'KILL', keys %children;
            waitpid($_, 0) for keys %children;
        }
        print STDERR $_ while <$log>;
        die $error;
    }

    close $output or die "$output_path: $!\n";
    open my $result, '<:raw', $output_path or die "$output_path: $!\n";
    my $received = do { local $/; <$result> };
    die "$task: output differs from the expected 200 uppercase bytes.\n"
        unless defined $received && (join '', sort split //, $received) eq $expected;

    printf "Client 1 sent: %s\n", $payload;
    printf "Client 2 sent: %s\n", $payload;
    printf "Server output (both clients):\n%s\n", $received;
    return $elapsed;
}

for my $task (qw(task31 task32)) {
    print "\n$task\n";
    chdir $task or die "$task: $!\n";
    system('make', 'server', 'client') == 0 or die "$task: make failed.\n";
    chdir '..' or die "chdir ..: $!\n";

    my $mode = $task eq 'task31' ? '--demo' : $task32_mode;
    my $elapsed = run_test($task, $mode);
    printf "OK, 2 clients x 100 bytes. Time: %.3f ms\n", $elapsed;
}
PERL
