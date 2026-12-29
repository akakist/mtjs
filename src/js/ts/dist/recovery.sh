#!/bin/bash
# Recovery scenario with sequential outages and sequential catch-up.
#
# Ten separate node processes are started.  Nodes are stopped one at a time
# (the current leader is kept alive if it is known) until the chain stops
# producing blocks: with six live nodes no block can be finalized.  Then the
# stopped nodes are started one at a time.  The first returned node must bring
# the quorum back, and every subsequent node must catch up with the live chain.
#
# Run from the test root with: pipeline.sh --suite recovery
set -u

ROOT="${MTJS_RECOVERY_ROOT:-$(pwd)}"
MTJS_BIN="${MTJS_BIN:-$HOME/mtjs/src/build/bin/mtjs}"
NODES=10

cd "$ROOT" || exit 1

PIDS=()
TX_PID=""
cleanup() {
    trap - EXIT INT TERM HUP
    local i p
    for i in $(seq 0 $((NODES - 1))); do
        p="${PIDS[$i]:-}"
        if [ -n "$p" ]; then
            kill "$p" 2>/dev/null || true
        fi
    done
    if [ -n "$TX_PID" ]; then
        kill "$TX_PID" 2>/dev/null || true
    fi
}
trap cleanup EXIT INT TERM HUP

start_node() {
    local i="$1"
    MTJS_NODE_IDX="$i" MTJS_KEYS_PATH=keys_test.json MTJS_JOURNAL_TRACE=1 \
        "$MTJS_BIN" b_run-node.js >> "node_${i}.log" 2>&1 &
    PIDS[$i]=$!
}

stop_node() {
    local i="$1" p
    p="${PIDS[$i]:-}"
    [ -n "$p" ] || return 0
    kill -9 "$p" 2>/dev/null || true
    wait "$p" 2>/dev/null || true
    PIDS[$i]=""
}

node_height() {
    local i="$1"
    NODE_NAME="n$i" "$MTJS_BIN" recovery_query.js 2>/dev/null
}

# n9 stays alive throughout the outage window and is used as the RPC height
# anchor.  Log lines are not used for height because stdout is buffered and the
# leader may be one of the stopped nodes.
ANCHOR=9
chain_height() {
    node_height "$ANCHOR"
}
log_chain_height() {
    grep -h '\[block\] epoch=' node_*.log 2>/dev/null \
        | sed -E 's/.*\[block\] epoch=([0-9]+).*/\1/' \
        | sort -n | tail -1
}

count_aborts() {
    grep -h 'abort: commit target' node_*.log 2>/dev/null | wc -l
}
count_requests() {
    grep -h 'GetRoundREQ: request' node_*.log 2>/dev/null | wc -l
}
round_state_persist_count() {
    grep -h -c 'RoundState persisted' node_*.log 2>/dev/null | awk '{s+=$1} END {print s+0}'
}
wait_round_state_persist() {
    local before="$1" total
    for _ in $(seq 1 3000); do
        total="$(round_state_persist_count)"
        [ "$total" -gt "$before" ] && return 0
        sleep 0.02
    done
    return 1
}
round_state_load_count() {
    grep -h -c 'RoundState loaded' node_*.log 2>/dev/null | awk '{s+=$1} END {print s+0}'
}

fail() {
    echo "recovery: FAIL: $*" >&2
    echo "----- node log tail -----" >&2
    for i in $(seq 0 $((NODES - 1))); do
        [ -f "node_${i}.log" ] || continue
        echo "--- n$i" >&2
        tail -6 "node_${i}.log" >&2
    done
    exit 1
}

# Wait for two new blocks.  This distinguishes a still-live quorum from the
# case where only an already in-flight block drains after a kill.
wait_two_blocks() {
    local start="$1" timeout="${2:-30}" h
    local n=$((timeout * 2))
    for _ in $(seq 1 "$n"); do
        h="$(chain_height)"
        if [ -n "$h" ] && [ "$h" -ge $((start + 2)) ]; then
            return 0
        fi
        sleep 0.5
    done
    return 1
}

wait_stable() {
    local quiet="${1:-8}" last="" stable=0 h use_log=0
    local n=$(( (quiet + 2) * 2 ))
    for _ in $(seq 1 "$n"); do
        if [ "$use_log" -eq 0 ]; then
            h="$(chain_height)"
            if [ -z "$h" ]; then
                use_log=1
                h="$(log_chain_height)"
            fi
        else
            h="$(log_chain_height)"
        fi
        if [ -n "$h" ] && [ "$h" = "$last" ]; then
            stable=$((stable + 1))
        else
            last="$h"
            stable=0
        fi
        if [ "$stable" -ge $((quiet * 2)) ]; then
            return 0
        fi
        sleep 0.5
    done
    return 1
}

wait_chain_resume() {
    local stalled="$1" h
    for _ in $(seq 1 360); do
        h="$(chain_height)"
        if [ -z "$h" ]; then
            h="$(log_chain_height)"
        fi
        if [ -n "$h" ] && [ "$h" -gt "$stalled" ]; then
            return 0
        fi
        sleep 0.5
    done
    return 1
}

wait_node_catchup() {
    local i="$1" timeout="${2:-90}" h nh
    local n=$((timeout * 2))
    for _ in $(seq 1 "$n"); do
        h="$(chain_height)"
        nh="$(node_height "$i")"
        # get_state.block_height and the committed block log can be one apart
        # while a block is being finalized.
        if [ -n "$h" ] && [ -n "$nh" ] && [ "$nh" -ge $((h - 1)) ]; then
            return 0
        fi
        sleep 0.5
    done
    return 1
}

wait_all_caught_up() {
    local timeout="${1:-60}" h nh i all_ok n
    n=$((timeout * 2))
    for _ in $(seq 1 "$n"); do
        h="$(chain_height)"
        if [ -z "$h" ]; then
            sleep 0.5
            continue
        fi
        all_ok=1
        for i in $(seq 0 $((NODES - 1))); do
            nh="$(node_height "$i")"
            if [ -z "$nh" ] || [ "$nh" -lt $((h - 2)) ]; then
                all_ok=0
                break
            fi
        done
        if [ "$all_ok" -eq 1 ]; then
            return 0
        fi
        sleep 0.5
    done
    return 1
}

rm -f node_*.log

echo "recovery: starting $NODES separate nodes in $ROOT"
for i in $(seq 0 $((NODES - 1))); do
    start_node "$i"
done

H=""
for _ in $(seq 1 120); do
    H="$(chain_height)"
    if [ -n "$H" ] && [ "$H" -ge 5 ]; then
        break
    fi
    sleep 0.5
done
[ -n "$H" ] && [ "$H" -ge 5 ] || fail "cluster did not produce blocks (height=$H)"
wait_all_caught_up 60 || fail "initial cluster did not converge to a common height"
H="$(chain_height)"
echo "recovery: healthy at height $H"

LEADER_LINE="$(grep -h '\[Node\].*leader n' node_*.log 2>/dev/null | sort -n | tail -1)"
LEADER_IDX="$(echo "$LEADER_LINE" | sed -E 's/.*leader n([0-9]+).*/\1/')"
case "$LEADER_IDX" in
    ''|*[!0-9]*) LEADER_IDX="" ;;
esac

KILL_ORDER=()
for i in $(seq 0 $((NODES - 1))); do
    if [ -n "$LEADER_IDX" ] && [ "$i" = "$LEADER_IDX" ]; then
        continue
    fi
    KILL_ORDER+=("$i")
done
[ "${#KILL_ORDER[@]}" -gt 0 ] || fail "no kill candidates"

ABORTS_BEFORE="$(count_aborts)"
REQUESTS_BEFORE="$(count_requests)"
KILLED=()
PREV="$(chain_height)"

echo "recovery: leader=n${LEADER_IDX:-?} stays up; stopping nodes one by one"
for i in "${KILL_ORDER[@]}"; do
    stop_node "$i"
    KILLED+=("$i")
    # Baseline must be taken after the kill: otherwise blocks that committed
    # between the previous baseline and the kill are counted as progress.
    PREV="$(chain_height)"
    echo "recovery: stopped n$i (alive=$((NODES - ${#KILLED[@]})), baseline=$PREV)"
    if wait_two_blocks "$PREV" 30; then
        PREV="$(chain_height)"
        echo "recovery: blocks continue at height $PREV"
        continue
    fi
    # No two blocks appeared.  Make sure the height is actually quiet rather
    # than merely waiting for a burst of loaded block production.
    if wait_stable 8; then
        STALL_H="$(chain_height)"
        echo "recovery: blocks stopped at height $STALL_H after ${#KILLED[@]} stops"
        break
    fi
    PREV="$(chain_height)"
    echo "recovery: height is still moving slowly at $PREV"
done

[ -n "${STALL_H:-}" ] || fail "chain did not stop after sequential node stops (killed ${KILLED[*]:-none})"
[ "${#KILLED[@]}" -eq 4 ] || fail "chain stopped after ${#KILLED[@]} kills, expected 4 for 10 nodes with >2/3 quorum"

echo "recovery: stalled at height $STALL_H; killed ${KILLED[*]} (aborts=$ABORTS_BEFORE, requests=$REQUESTS_BEFORE)"

# While six nodes are alive there is no quorum.  Submit a contract-deploy tx
# from a live node; it carries attachment_data (the contract source), so the
# node returned below must fetch both the tx collection and the attachment
# before it can vote for the block.
TX_LOG="$ROOT/recovery-tx.log"
rm -f "$TX_LOG"
MTJS_KEYS_PATH=keys_test.json MTJS_RECOVERY_TX_NODE="n$ANCHOR" \
    "$MTJS_BIN" recovery_tx.js > "$TX_LOG" 2>&1 &
TX_PID=$!
for _ in $(seq 1 300); do
    if grep -q '^TX_SUBMITTED ' "$TX_LOG" 2>/dev/null; then
        break
    fi
    if ! kill -0 "$TX_PID" 2>/dev/null; then
        cat "$TX_LOG" 2>/dev/null || true
        fail "recovery tx helper exited before submitting"
    fi
    sleep 0.1
done
grep -q '^TX_SUBMITTED ' "$TX_LOG" 2>/dev/null \
    || fail "recovery tx was not submitted while quorum was absent"
sleep 1
[ "$(chain_height)" = "$STALL_H" ] \
    || fail "chain advanced while the essential node was still down"
echo "recovery: tx submitted while stalled, waiting for the essential node"

for i in "${KILLED[@]}"; do
    echo "recovery: returning n$i"
    start_node "$i"
    wait_chain_resume "$STALL_H" || fail "chain did not resume after returning n$i"
    echo "recovery: chain resumed at height $(chain_height)"
    wait_node_catchup "$i" 180 \
        || fail "n$i did not catch up after restart (height=$(node_height "$i"), chain=$(chain_height))"
    echo "recovery: n$i caught up (height=$(node_height "$i"))"
    if [ -n "$TX_PID" ]; then
        wait "$TX_PID" || fail "recovery tx was not finalized after returning n$i"
        TX_PID=""
        grep -q '^TX_RESULT ok' "$TX_LOG" 2>/dev/null \
            || fail "recovery tx helper did not report success"
        echo "recovery: essential node finalized pending tx/attachment"
    fi
done

wait_all_caught_up 60 || fail "not all nodes caught up at the end"

H="$(chain_height)"
ABORTS_AFTER="$(count_aborts)"
REQUESTS_AFTER="$(count_requests)"

[ "$ABORTS_AFTER" = "$ABORTS_BEFORE" ] \
    || fail "recovery created an abort (before=$ABORTS_BEFORE after=$ABORTS_AFTER)"
if [ "$REQUESTS_AFTER" -le "$REQUESTS_BEFORE" ]; then
    echo "recovery: note: no GetRoundREQ was needed (height advanced normally)"
fi

echo "recovery: OK stalls=${#KILLED[@]} height $STALL_H -> $H, requests $REQUESTS_BEFORE -> $REQUESTS_AFTER, aborts unchanged"

# Second phase: freeze the live chain at a freshly persisted active round,
# then kill all ten nodes and restart them.  The round-state marker is polled at
# 20ms; SIGSTOP all nodes immediately, then SIGKILL, so no block can commit
# between the marker and the stop.
echo "recovery: full-restart phase"
ABORTS_STAGE_BEFORE="$(count_aborts)"
REQUESTS_STAGE_BEFORE="$(count_requests)"
LOADED_BEFORE="$(round_state_load_count)"
JSTART="$(round_state_persist_count)"
wait_round_state_persist "$JSTART" || fail "no RoundState persisted before full restart"
STALL2_H="$(chain_height)"
if [ -z "$STALL2_H" ]; then
    STALL2_H="$(log_chain_height)"
fi
echo "recovery: freezing all nodes at height $STALL2_H after round-state persist"
for i in $(seq 0 $((NODES - 1))); do
    p="${PIDS[$i]:-}"
    [ -n "$p" ] && kill -STOP "$p" 2>/dev/null || true
done
for i in $(seq 0 $((NODES - 1))); do
    stop_node "$i"
done
for i in $(seq 0 $((NODES - 1))); do
    start_node "$i"
done
wait_chain_resume "$STALL2_H" || fail "chain did not resume after full restart"
wait_all_caught_up 180 || fail "not all nodes caught up after full restart"
H="$(chain_height)"
ABORTS_STAGE_AFTER="$(count_aborts)"
REQUESTS_STAGE_AFTER="$(count_requests)"
[ "$ABORTS_STAGE_AFTER" = "$ABORTS_STAGE_BEFORE" ] \
    || fail "full restart created an abort (before=$ABORTS_STAGE_BEFORE after=$ABORTS_STAGE_AFTER)"
LOADED="$(round_state_load_count)"
[ "$LOADED" -gt "$LOADED_BEFORE" ] || fail "no node reloaded a saved round state on full restart"
echo "recovery: full restart OK height $STALL2_H -> $H, loaded round states $LOADED_BEFORE -> $LOADED, requests $REQUESTS_STAGE_BEFORE -> $REQUESTS_STAGE_AFTER, aborts $ABORTS_STAGE_BEFORE -> $ABORTS_STAGE_AFTER"
