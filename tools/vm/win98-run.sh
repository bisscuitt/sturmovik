#!/usr/bin/env bash
# Win98 SE test VM runner; see vm-run.sh for options.
VM_RUN_OS=win98 exec "$(dirname "$0")/vm-run.sh" "$@"
