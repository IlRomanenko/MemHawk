#!/bin/sh

output=$("$@")
status=$?
if [ "$status" -ne 0 ]; then
    printf 'exit_order: workload exited with status %s\n' "$status" >&2
    exit "$status"
fi
if [ "$output" != 'exit_order: needed library finalized' ]; then
    printf 'exit_order: missing or unexpected finalization output: %s\n' "$output" >&2
    exit 1
fi
printf '%s\n' "$output"
