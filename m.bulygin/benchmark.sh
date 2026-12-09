#!/bin/sh
set -eu

cd "$(dirname "$0")"
LC_ALL=C exec perl - "$@" <<'PERL'
use strict;
use warnings;
use File::Temp qw(tempdir);
use POSIX qw(_exit);
use Time::HiRes qw(clock_gettime CLOCK_MONOTONIC);

my $kib = shift // 256;
die "Usage: sh benchmark.sh [KiB per client]\n"
    if @ARGV || $kib !~ /\A[1-9][0-9]*\z/;

my @tasks = qw(task31 task32);
for my $task (@tasks) {
    for my $binary (qw(server client)) {
        my $path = "$task/$binary";
        die "Missing $path. Run make in $task first.\n" unless -f $path && -x $path;
    }
}

my $dir = tempdir('socket-bench.XXXXXX', DIR => '/tmp', CLEANUP => 1);
my $input_path = "$dir/input";
my $output_path = "$dir/output";
my $socket = "$dir/s";
my $expected_bytes = 2 * $kib * 1024;
open my $payload, '>', $input_path or die "$input_path: $!\n";
my $block = 'a' x 1024;
for (1 .. $kib) {
    print {$payload} $block or die "$input_path: $!\n";
}
close $payload or die "$input_path: $!\n";

sub child_error {
    my ($operation) = @_;
    print STDERR "$operation: $!\n";
    _exit(127);
}

sub launch {
    my ($children, $input, $output, $errors, $program, @args) = @_;
    my $pid = fork();
    die "fork: $!\n" unless defined $pid;
    if ($pid == 0) {
        open STDIN, '<&', $input or child_error('stdin') if defined $input;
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

sub measure {
    my ($task) = @_;
    my %children;
    open my $output, '>', $output_path or die "$output_path: $!\n";
    pipe my $log, my $errors or die "pipe: $!\n";
    local $SIG{ALRM} = sub { die "$task: timed out.\n" };
    local $SIG{INT} = local $SIG{TERM} = local $SIG{HUP} =
        sub { die "Benchmark interrupted.\n" };

    alarm 60;
    my $seconds = eval {
        my $server = launch(\%children, undef, $output, $errors,
                            "$task/server", '--demo', $socket);
        close $errors;
        my $ready = <$log> // '';
        die "$task did not start listening. $ready\n"
            unless $ready eq "Listening on $socket\n";

        open my $first, '<', $input_path or die "$input_path: $!\n";
        open my $second, '<', $input_path or die "$input_path: $!\n";
        my $start = clock_gettime(CLOCK_MONOTONIC);
        my $client1 = launch(\%children, $first, undef, undef, "$task/client", $socket);
        my $client2 = launch(\%children, $second, undef, undef, "$task/client", $socket);
        wait_success(\%children, $client1);
        wait_success(\%children, $client2);
        wait_success(\%children, $server);
        clock_gettime(CLOCK_MONOTONIC) - $start;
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
    my $bytes = -s $output_path;
    die "$task wrote $bytes bytes. Expected $expected_bytes.\n"
        unless $bytes == $expected_bytes;
    return 1000 * $seconds;
}

printf "Two clients, %d KiB each, 3 runs. Times in ms.\n", $kib;
printf "%4s %12s %12s\n", 'Run', @tasks;
my %times;
for my $run (1 .. 3) {
    my @order = $run == 2 ? reverse @tasks : @tasks;
    my %run_time;
    for my $task (@order) {
        $run_time{$task} = measure($task);
        push @{$times{$task}}, $run_time{$task};
    }
    printf "%4d %12.2f %12.2f\n", $run, @run_time{@tasks};
}

my @median = map { (sort { $a <=> $b } @{$times{$_}})[1] } @tasks;
printf "%4s %12.2f %12.2f\n", 'Median', @median;
if ($median[0] == $median[1]) {
    print "Equal median times.\n";
} else {
    my ($fast, $slow) = $median[0] < $median[1] ? (0, 1) : (1, 0);
    printf "Faster: %s (%.2fx speedup over %s).\n",
        $tasks[$fast], $median[$slow] / $median[$fast], $tasks[$slow];
}
PERL
