#!/usr/bin/env bash
# Run from the Mac checkout. SSH uses the caller's existing alias and ProxyJump.
set -euo pipefail
if [[ $# -lt 1 || $# -gt 2 || ! $1 =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]*$ ]] ||
   [[ $# == 2 && $2 != --demo ]]; then
    echo "Usage: bash scripts/verify_vm.sh SSH_ALIAS [--demo]" >&2
    exit 2
fi
cd "$(dirname "$0")/.."
target=$1
mode=verify
if [[ ${2:-} == --demo ]]; then mode=demo; fi
remote=$(ssh -o ConnectTimeout=10 "$target" 'set -e
    test "$(uname -s)" = Linux
    for cmd in bash make cc ar tar ps timeout; do
        command -v "$cmd" >/dev/null || { echo "Missing $cmd" >&2; exit 1; }
    done
    mktemp -d TicketRush-check.XXXXXXXX')
if [[ ! $remote =~ ^TicketRush-check\.[[:alnum:]]{8}$ ]]; then
    echo "Unexpected remote directory name" >&2
    exit 1
fi
echo "VM workspace: $target:$remote"
# Use the portable ustar format to omit macOS extended attributes on Linux.
COPYFILE_DISABLE=1 tar --format=ustar -cf - Makefile include/*.h common/*.c client/*.c server/*.c server/*.h \
    tests/*.c tests/*.sh scripts/run_*.sh | ssh "$target" "cd '$remote' && tar -xf -"
mkdir -p results/runs
dest=$(mktemp -d results/runs/vm.XXXXXXXX)
echo "Local results: $dest"
status=0
ssh "$target" "cd '$remote' && bash -s -- $mode" <<'VERIFY' 2>&1 | tee "$dest/verification.log" || status=$?
set -euo pipefail
mkdir -p results/runs
if [[ $1 == demo ]]; then
    make -s demo
    exit 0
fi
uname -smr
cc --version
make -j2
ar t lib/libticketcommon.a
make test
make benchmark
make compare
VERIFY
ssh "$target" "cd '$remote/results/runs' && tar -cf - ." | tar -C "$dest" -xf -
echo "Verification log and data: $dest"
exit "$status"
