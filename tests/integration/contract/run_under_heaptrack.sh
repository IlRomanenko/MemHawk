#!/bin/sh
# Runs a command under heaptrack's preload library.
#
# Without its collector the library writes one text dump per process,
# heaptrack.<pid>, into the working directory. Every run gets a directory
# of its own here, and the directory is removed afterwards: after the run,
# and also when a TERM, INT or HUP reaches the wrapper during it. A KILL
# leaves it behind.
set -u
output_dir="$1"
shift
mkdir -p "$output_dir" || exit 97
dir=$(mktemp -d "$output_dir/run.XXXXXXXXXX") || exit 97
cd "$dir" || exit 97

# Removes the directory from outside of it, then exits with the status given.
finish() {
    rc=$1
    trap - TERM INT HUP
    cd /
    rm -rf "$dir"
    exit "$rc"
}

# The command runs in the background and the wrapper waits for it, so that a
# signal interrupts the wait and its trap runs at once; with a foreground
# command the trap would wait for the command to end first. The run is over
# all the same: the command gets TERM - not the signal received, which a
# background command may ignore - the wrapper waits until it is gone, and
# leaves with the status a death by the signal received would give.
on_signal() {
    signum=$1
    trap - TERM INT HUP
    kill -TERM "$child" 2>/dev/null
    wait "$child" 2>/dev/null
    finish $((128 + signum))
}

"$@" &
child=$!
trap 'on_signal 15' TERM
trap 'on_signal 2' INT
trap 'on_signal 1' HUP
wait "$child"
rc=$?
finish "$rc"
