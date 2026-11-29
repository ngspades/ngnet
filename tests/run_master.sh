#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs a test against a local master server: NGNET_MASTER_BIN (a built binary) or `go run` in NGNET_MASTER_DIR (the
# master repository's checkout). Exit 77 (skipped) when neither is there.
export MASTER_ALLOW_PRIVATE_IPS=1 # the test announces from 127.0.0.1
test_bin="$1"
shift
# ports of this run (a master of an earlier run may still be going away on the fixed ones)
port="${NGNET_MASTER_PORT:-$((20000 + $$ % 20000))}"
enet_port="${NGNET_MASTER_ENET_PORT:-$((port + 1))}"
export NGNET_MASTER_ENET_PORT="$enet_port"
log="${TMPDIR:-/tmp}/ngnet-master.$$.log"
if [ -n "$NGNET_MASTER_BIN" ] && [ -x "$NGNET_MASTER_BIN" ]; then
    "$NGNET_MASTER_BIN" -probe=false -listen "127.0.0.1:$port" -enet "127.0.0.1:$enet_port" -geo-url "" >"$log" 2>&1 &
elif [ -n "$NGNET_MASTER_DIR" ] && command -v go >/dev/null 2>&1; then
    (cd "$NGNET_MASTER_DIR" && exec go run . -probe=false -listen "127.0.0.1:$port" -enet "127.0.0.1:$enet_port" -geo-url "") >"$log" 2>&1 &
else
    echo "skipped: set NGNET_MASTER_BIN or NGNET_MASTER_DIR (the master server's checkout) and have Go"
    exit 77
fi
pid=$!
trap 'kill $pid 2>/dev/null; pkill -P $pid 2>/dev/null; rm -f "$log"' EXIT
i=0
while [ $i -lt 100 ]; do
    if curl -fs "http://127.0.0.1:$port/healthz" >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 0.2
done
if ! curl -fs "http://127.0.0.1:$port/healthz" >/dev/null 2>&1; then
    echo "the master did not start:"
    cat "$log"
    exit 1
fi
"$test_bin" "http://127.0.0.1:$port" "$@"
rc=$?
[ $rc -ne 0 ] && { echo "--- master log ---"; tail -20 "$log"; }
exit $rc
