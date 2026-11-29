#!/usr/bin/env bash
# Windows XP SP3 test VM runner; see vm-run.sh for options.
VM_RUN_OS=xp exec "$(dirname "$0")/vm-run.sh" "$@"
