#!/bin/bash
# pipeline.sh — единственная точка запуска тестов MTJS.
#
#   ./pipeline.sh [--suite full|storage|byz|recovery|all] [--root DIR] [--list]
#   ./pipeline.sh stop
#   ./pipeline.sh status
#
# Скрипт сам готовит $HOME/mtjs-regress (копия dist), поднимает свежий
# кластер, гоняет выбранный набор и останавливает кластер на выходе.
# Дочерние процессы запускаются в отдельных process-group'ах; Ctrl-C/kill
# пайплайна убивает и тест, и весь кластер. В отличие от старых .sh,
# никакого nohup/pgrep здесь нет.

set -u

REPO="${MTJS_REPO:-$HOME/mtjs}"
DIST="${MTJS_DIST:-$REPO/src/js/ts/dist}"
MTJS="${MTJS_BIN:-$REPO/src/build/bin/mtjs}"
ROOT="${MTJS_TEST_ROOT:-$HOME/mtjs-regress}"

FULL_TESTS=(
    chk-address.js
    chk-get-user-nonce.js
    chk-mint.js
    chk-tx-input.js
    chk-rollback.js
    chk-submit-cb.js
    chk-subscribe-unsubscribe.js
    chk-state1.js
    chk-t15-contract-data.js
    chk-t9-node-info.js
    chk-block-failed.js
    chk-block-get.js
    chk-block-happy.js
    chk-block-timeout.js
    chk-caller.js
    chk-callview.js
    chk-callview-loop.js
    chk-create-address.js
    chk-gas-reentry.js
    chk-contract-boundary.js
    chk-contract-values.js
    chk-contract-ttl.js
    chk-gc.js
    chk-granule-lite.js
    chk-keypair.js
    chk-resurrect.js
    chk-ttl.js
    gym/chk-gym-live.js
    gym/chk-gym-buy.js
    gym/chk-gym-emits.js
    gym/chk-gym-rollback.js
    gym/chk-gym-interrupt.js
    gym/chk-gym-2nodes.js
    gym/chk-gym-balance.js
    chk-vote-all.js
)

STORAGE_TESTS=(
    storage/chk-storage-simple.js
    storage/chk-watchdog.js
    storage/chk-gc-address.js
    storage/chk-gc-contract.js
    storage/chk-gc-node.js
    storage/chk-tickets.js
    storage/chk-storage.js
    storage/chk-sync.js
    storage/chk-tickets-100k.js
)

BYZ_TESTS=(
    byz/chk-byz-equivocation.js
)

SUITE="full"
ACTION="run"

usage() {
    cat <<EOF
Usage: $0 [--suite full|storage|byz|recovery|all] [--root DIR] [--list]
       $0 stop
       $0 status

  --suite    набор тестов (по умолчанию full)
  --root     каталог запуска (по умолчанию \$HOME/mtjs-regress)
  --list     показать списки тестов
  stop       остановить запущенный пайплайн/кластер
  status     показать PID'ы активного запуска

Переменные окружения: MTJS_REPO, MTJS_DIST, MTJS_BIN, MTJS_TEST_ROOT.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --suite|-s) SUITE="${2:-}"; shift 2 ;;
        --root|-r) ROOT="${2:-}"; shift 2 ;;
        --list) ACTION="list"; shift ;;
        --help|-h) usage; exit 0 ;;
        stop) ACTION="stop"; shift ;;
        status) ACTION="status"; shift ;;
        *) echo "pipeline: неизвестный аргумент: $1" >&2; usage >&2; exit 2 ;;
    esac
done

case "$SUITE" in
    full|storage|byz|recovery|all) ;;
    *) echo "pipeline: неизвестный suite: $SUITE" >&2; exit 2 ;;
esac

# Тестовые хуки не должны случайно протекать в обычные прогоны.
unset byzantine_double_offer double_sign MTJS_GENESIS_PATH u_root_ed_sk k_root_ed_sk k_root_ed_pk

CLUSTER_PID=""
CLUSTER_PGID=""
TEST_PID=""
TEST_PGID=""
CURRENT_CLUSTER_LOG=""
FAILED=0
RUN_ID="$(date +%Y%m%d-%H%M%S)"
RUN_DIR=""

fail() {
    echo "pipeline: $*" >&2
    exit 1
}

pid_alive() {
    [ -n "${1:-}" ] && kill -0 "$1" 2>/dev/null
}

group_alive() {
    [ -n "${1:-}" ] && kill -0 -- "-$1" 2>/dev/null
}

kill_group() {
    local pgid="${1:-}" sig="${2:-TERM}"
    [ -n "$pgid" ] || return 0
    kill -"$sig" -- "-$pgid" 2>/dev/null || true
}

terminate_group() {
    local pgid="${1:-}"
    local i
    [ -n "$pgid" ] || return 0
    group_alive "$pgid" || return 0
    kill_group "$pgid" TERM
    for i in $(seq 1 50); do
        group_alive "$pgid" || return 0
        sleep 0.1
    done
    kill_group "$pgid" KILL
    return 0
}

stop_stale_groups() {
    local f pg cwd cmd
    for f in .test.pgid .cluster.pgid; do
        [ -f "$ROOT/$f" ] || continue
        pg="$(cat "$ROOT/$f" 2>/dev/null || true)"
        if [ -n "$pg" ] && group_alive "$pg"; then
            cwd="$(readlink "/proc/$pg/cwd" 2>/dev/null || true)"
            cmd="$(tr '\0' ' ' < "/proc/$pg/cmdline" 2>/dev/null || true)"
            case "$cwd|$cmd" in
                *"$ROOT"*|*mtjs*) terminate_group "$pg" ;;
            esac
        fi
        rm -f "$ROOT/$f"
    done
}

cleanup() {
    trap - EXIT INT TERM HUP
    if [ -n "${TEST_PGID:-}" ]; then
        terminate_group "$TEST_PGID"
        TEST_PGID=""
    elif [ -n "${TEST_PID:-}" ]; then
        terminate_group "$TEST_PID"
        TEST_PID=""
    fi
    if [ -n "${CLUSTER_PGID:-}" ]; then
        terminate_group "$CLUSTER_PGID"
        CLUSTER_PGID=""
    elif [ -n "${CLUSTER_PID:-}" ]; then
        terminate_group "$CLUSTER_PID"
        CLUSTER_PID=""
    fi
    if [ -n "${ROOT:-}" ]; then
        rm -f "$ROOT/.test.pgid" "$ROOT/.cluster.pgid" "$ROOT/.pipeline.pid"
    fi
}

stop_command() {
    local pid
    if [ -f "$ROOT/.pipeline.pid" ]; then
        pid="$(cat "$ROOT/.pipeline.pid" 2>/dev/null || true)"
        if pid_alive "$pid"; then
            cmd="$(tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null || true)"
            case "$cmd" in
                *pipeline.sh*)
                    echo "pipeline: stopping $pid"
                    kill -TERM "$pid" 2>/dev/null || true
                    for _ in $(seq 1 100); do
                        pid_alive "$pid" || break
                        sleep 0.1
                    done
                    ;;
            esac
        fi
    fi
    stop_stale_groups
    rm -f "$ROOT/.pipeline.pid"
    echo "pipeline: stopped"
}

status_command() {
    local pid
    if [ -f "$ROOT/.pipeline.pid" ]; then
        pid="$(cat "$ROOT/.pipeline.pid" 2>/dev/null || true)"
        if pid_alive "$pid"; then
            echo "pipeline: running pid=$pid root=$ROOT"
        else
            echo "pipeline: stale pidfile ($pid)"
        fi
    else
        echo "pipeline: not running (root=$ROOT)"
    fi
    for f in .cluster.pgid .test.pgid; do
        if [ -f "$ROOT/$f" ]; then
            echo "$f: $(cat "$ROOT/$f" 2>/dev/null)"
        fi
    done
}

list_command() {
    echo "full: ${#FULL_TESTS[@]} tests"
    printf '  %s\n' "${FULL_TESTS[@]}"
    echo "storage: ${#STORAGE_TESTS[@]} tests"
    printf '  %s\n' "${STORAGE_TESTS[@]}"
    echo "byz: ${#BYZ_TESTS[@]} tests"
    printf '  %s\n' "${BYZ_TESTS[@]}"
    echo "recovery: 10 separate nodes, 4 crash/return"
}

case "$ACTION" in
    stop) stop_command; exit 0 ;;
    status) status_command; exit 0 ;;
    list) list_command; exit 0 ;;
esac

command -v setsid >/dev/null 2>&1 || fail "нужен setsid"
command -v rsync >/dev/null 2>&1 || fail "нужен rsync"
[ -x "$MTJS" ] || fail "нет бинаря $MTJS (собери: make -C $REPO/src/build -j8)"
[ -d "$DIST" ] || fail "нет каталога тестов $DIST"
[ -f "$DIST/keys_test.json" ] || fail "нет $DIST/keys_test.json (см. AGENTS.md: keygen_genesis)"
[ -f "$DIST/genesis.json" ] || fail "нет $DIST/genesis.json (см. AGENTS.md: keygen_genesis)"

if [ -f "$ROOT/.pipeline.pid" ]; then
    old="$(cat "$ROOT/.pipeline.pid" 2>/dev/null || true)"
    if pid_alive "$old"; then
        fail "уже запущен пайплайн pid=$old (сначала: $0 stop)"
    fi
fi

prepare_root() {
    mkdir -p "$ROOT" "$ROOT/storage" "$ROOT/gym" "$ROOT/runs"
    rsync -a --delete \
        --exclude='runs/' \
        --exclude='*.log' \
        --exclude='db' \
        --exclude='db[0-9]*' \
        --exclude='db*_cache' \
        --exclude='db_*' \
        --exclude='storage/db*' \
        --exclude='gym/db*' \
        --exclude='.pipeline.*' \
        "$DIST"/ "$ROOT"/

    for sub in storage gym; do
        [ -d "$ROOT/$sub" ] || continue
        for f in keys_test.json genesis.json; do
            if [ -f "$DIST/$f" ]; then
                rm -f "$ROOT/$sub/$f"
                cp -f "$DIST/$f" "$ROOT/$sub/$f"
            fi
        done
    done

    [ -f "$ROOT/keys_test.json" ] || fail "после синхронизации нет keys_test.json в $ROOT"
    [ -f "$ROOT/genesis.json" ] || fail "после синхронизации нет genesis.json в $ROOT"

    # Свежий кластер: состояние и кеши голосов всегда должны начинаться с нуля.
    rm -rf "$ROOT"/db "$ROOT"/db[0-9]* "$ROOT"/db*_cache "$ROOT"/storage/db* "$ROOT"/gym/db*

    # Детерминированный 100%-й комитет для византийских сценариев.
    sed -E 's/("validator_count_percent"[[:space:]]*:[[:space:]]*)50/\1100/' \
        "$ROOT/genesis.json" > "$ROOT/genesis100.json"
    grep -q '"validator_count_percent"[[:space:]]*:[[:space:]]*100' "$ROOT/genesis100.json" \
        || fail "не удалось получить genesis100.json"
}

start_cluster() {
    local label="$1"
    shift
    CURRENT_CLUSTER_LOG="$RUN_DIR/${label}-cluster.log"
    ln -sfn "$CURRENT_CLUSTER_LOG" "$ROOT/cluster.log"
    (
        cd "$ROOT" || exit 1
        exec env "$@" setsid "$MTJS" b_run-nodes.js
    ) >"$CURRENT_CLUSTER_LOG" 2>&1 &
    CLUSTER_PID=$!
    CLUSTER_PGID="$(ps -o pgid= -p "$CLUSTER_PID" 2>/dev/null | tr -d ' ')"
    [ -n "$CLUSTER_PGID" ] || fail "не удалось получить PGID кластера"
    echo "$CLUSTER_PGID" > "$ROOT/.cluster.pgid"

    local i
    for i in $(seq 1 90); do
        if grep -q '\[block\] epoch=' "$CURRENT_CLUSTER_LOG" 2>/dev/null; then
            return 0
        fi
        if ! pid_alive "$CLUSTER_PID"; then
            echo "----- cluster log tail -----" >&2
            tail -40 "$CURRENT_CLUSTER_LOG" >&2 || true
            fail "кластер $label завершился до первого блока"
        fi
        sleep 0.5
    done
    echo "----- cluster log tail -----" >&2
    tail -40 "$CURRENT_CLUSTER_LOG" >&2 || true
    fail "кластер $label не дал ни одного блока за 45с"
}

stop_cluster() {
    if [ -n "${CLUSTER_PGID:-}" ]; then
        terminate_group "$CLUSTER_PGID"
    fi
    CLUSTER_PGID=""
    CLUSTER_PID=""
    rm -f "$ROOT/.cluster.pgid"
}

run_test() {
    local label="$1" t="$2" to="$3"
    local log="$RUN_DIR/${label}-$(echo "$t" | tr '/' '_').log"
    echo "[$label] $t (timeout ${to}s)"

    (
        cd "$ROOT" || exit 1
        exec env MTJS_CLUSTER_LOG="$CURRENT_CLUSTER_LOG" \
            setsid timeout --kill-after=5 "$to" "$MTJS" "$t"
    ) >"$log" 2>&1 &
    TEST_PID=$!
    TEST_PGID="$(ps -o pgid= -p "$TEST_PID" 2>/dev/null | tr -d ' ')"
    [ -n "$TEST_PGID" ] && echo "$TEST_PGID" > "$ROOT/.test.pgid"

    wait "$TEST_PID"
    local rc=$?
    terminate_group "$TEST_PGID"
    TEST_PID=""
    TEST_PGID=""
    rm -f "$ROOT/.test.pgid"

    if [ "$rc" -eq 0 ]; then
        echo "[$label] OK $t"
    else
        echo "[$label] FAIL $t rc=$rc (log: $log)"
        tail -5 "$log" 2>/dev/null || true
        FAILED=$((FAILED + 1))
    fi
}

run_script() {
    local label="$1" script="$2" to="$3"
    local log="$RUN_DIR/${label}-${script}.log"
    echo "[$label] $script (timeout ${to}s)"

    (
        cd "$ROOT" || exit 1
        exec env MTJS_BIN="$MTJS" MTJS_CLUSTER_LOG="$CURRENT_CLUSTER_LOG" \
            setsid timeout --kill-after=5 "$to" bash "$script"
    ) >"$log" 2>&1 &
    TEST_PID=$!
    TEST_PGID="$(ps -o pgid= -p "$TEST_PID" 2>/dev/null | tr -d ' ')"
    [ -n "$TEST_PGID" ] && echo "$TEST_PGID" > "$ROOT/.test.pgid"

    wait "$TEST_PID"
    local rc=$?
    terminate_group "$TEST_PGID"
    TEST_PID=""
    TEST_PGID=""
    rm -f "$ROOT/.test.pgid"

    if [ "$rc" -eq 0 ]; then
        echo "[$label] OK $script"
    else
        echo "[$label] FAIL $script rc=$rc (log: $log)"
        tail -10 "$log" 2>/dev/null || true
        FAILED=$((FAILED + 1))
    fi
}

run_recovery() {
    # Recovery must start from a clean chain: an earlier suite may have left
    # DBs with another genesis (e.g. the 100%-committee byzantine run).
    rm -rf "$ROOT"/db "$ROOT"/db[0-9]* "$ROOT"/db*_cache
    CURRENT_CLUSTER_LOG="$RUN_DIR/recovery-cluster.log"
    ln -sfn "$CURRENT_CLUSTER_LOG" "$ROOT/cluster.log"
    : > "$CURRENT_CLUSTER_LOG"
    [ -f "$ROOT/b_run-node.js" ] || fail "нет $ROOT/b_run-node.js"
    [ -f "$ROOT/recovery.sh" ] || fail "нет $ROOT/recovery.sh"
    [ -f "$ROOT/recovery_query.js" ] || fail "нет $ROOT/recovery_query.js"
    [ -f "$ROOT/recovery_tx.js" ] || fail "нет $ROOT/recovery_tx.js"
    run_script recovery recovery.sh 600
    rm -f "$CURRENT_CLUSTER_LOG"
}

run_full() {
    local t
    start_cluster full
    for t in "${FULL_TESTS[@]}"; do
        run_test full "$t" 120
    done
    stop_cluster
}

run_storage() {
    local t to
    start_cluster storage
    for t in "${STORAGE_TESTS[@]}"; do
        case "$t" in
            storage/chk-tickets-100k.js) to=1800 ;;
            storage/chk-sync.js) to=1200 ;;
            *) to=600 ;;
        esac
        run_test storage "$t" "$to"
    done
    stop_cluster
}

run_byz() {
    local t
    start_cluster byz \
        "MTJS_GENESIS_PATH=genesis100.json" \
        "byzantine_double_offer=n0" \
        "double_sign=n0"
    for t in "${BYZ_TESTS[@]}"; do
        run_test byz "$t" 180
    done
    stop_cluster
}

stop_stale_groups
prepare_root
RUN_DIR="$ROOT/runs/${RUN_ID}-${SUITE}"
mkdir -p "$RUN_DIR"
echo "pipeline: root=$ROOT run=$RUN_DIR"

echo $$ > "$ROOT/.pipeline.pid"
trap cleanup EXIT
trap 'echo; echo "pipeline: interrupted"; exit 130' INT
trap 'echo; echo "pipeline: terminated"; exit 143' TERM HUP

case "$SUITE" in
    full) run_full ;;
    storage) run_storage ;;
    byz) run_byz ;;
    recovery) run_recovery ;;
    all)
        run_full
        run_storage
        run_byz
        run_recovery
        ;;
esac

if [ "$FAILED" -eq 0 ]; then
    echo "=== RESULT: all passed ==="
    exit 0
else
    echo "=== RESULT: failed=$FAILED ==="
    exit 1
fi
