#!/usr/bin/env bash
exec python3 -B "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/test_all.py" "$@"
