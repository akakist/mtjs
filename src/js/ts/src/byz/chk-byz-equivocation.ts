#!/usr/local/bin/mtjs
import * as std from "std";

// Базовый византийский сценарий v2:
//   n0 — лидер, подписывает два конфликтующих оффера (byzantine_double_offer);
//   n0 — валидатор, подписывает второй ValidateBlockRSP на конфликтующий
//        blockInfo в обход durable-fence (double_sign).
// Ожидаем: split, abort по полному no-quorum proof, slash n0 и продолжение
// цепочки. Запускается только пайплайном с MTJS_GENESIS_PATH=genesis100.json
// и обоими хуками; это проверяется ниже по логу.

const NODE = "127.0.0.1:2300";
const LOG_PATH = std.getenv("MTJS_CLUSTER_LOG") || "cluster.log";

const GREEN = "\x1b[32m";
const RED = "\x1b[31m";
const RESET = "\x1b[0m";

let pass = 0;
let fail = 0;

function check(cond: boolean, msg: string) {
    if (cond) {
        pass++;
        console.log("  " + GREEN + "✅" + RESET + " " + msg);
    } else {
        fail++;
        console.log("  " + RED + "❌" + RESET + " " + msg);
    }
}

function errStr(e: any): string {
    if (e && typeof e === "object" && ("errcode" in e || "errstr" in e))
        return "errcode=" + e.errcode + " errstr=" + e.errstr;
    return String(e);
}

function sleep(ms: number): Promise<void> {
    return new Promise<void>((resolve) => setTimeout(() => resolve(), ms));
}

async function readClusterLog(): Promise<string> {
    try {
        return await mtjs.fs.readFile(LOG_PATH);
    } catch (_) {
        return "";
    }
}

async function waitLog(re: RegExp, timeoutSec: number): Promise<RegExpExecArray | null> {
    const deadline = Date.now() + timeoutSec * 1000;
    while (Date.now() < deadline) {
        const m = re.exec(await readClusterLog());
        if (m) return m;
        await sleep(500);
    }
    return null;
}

async function waitStateHeight(minHeight: number, timeoutSec: number): Promise<number | null> {
    const deadline = Date.now() + timeoutSec * 1000;
    while (Date.now() < deadline) {
        const st = await mtjs.get_state(NODE, 3);
        if (st.found && Number(st.block_height) >= minHeight)
            return Number(st.block_height);
        await sleep(500);
    }
    return null;
}

async function waitNodeDisabled(name: string, timeoutSec: number): Promise<any | null> {
    const deadline = Date.now() + timeoutSec * 1000;
    while (Date.now() < deadline) {
        const ni = await mtjs.get_node_info(NODE, name, 3);
        if (ni.found && ni.enabled === false && BigInt(ni.full_stake) === 0n)
            return ni;
        await sleep(500);
    }
    return null;
}

async function main() {
    console.log("=== BYZANTINE EQUIVOCATION (split + abort + slash) ===");
    console.log("  cluster log: " + LOG_PATH);

    const offer = await waitLog(
        /byzantine_double_offer: A=(\d+) B=(\d+) commA=(\d+) commB=(\d+)/,
        90);
    check(offer !== null, "leader double-offer split observed");
    if (offer) {
        check(Number(offer[1]) > 0 && Number(offer[2]) > 0,
              "both split groups non-empty: A=" + offer[1] + " B=" + offer[2]);
        check(Number(offer[3]) > 0 && Number(offer[4]) > 0,
              "both split groups contain committee members: commA=" + offer[3] + " commB=" + offer[4]);
    }

    const dsign = await waitLog(
        /byzantine_double_sign: node=n0 epoch=(\d+)/,
        90);
    check(dsign !== null, "n0 double-sign observed");

    const abort = await waitLog(/abort: commit target epoch=(\d+)/, 120);
    check(abort !== null, "abort target committed");
    const abortEpoch = abort ? Number(abort[1]) : -1;

    const slash = await waitLog(/apply_slash: node=n0\b[^\n]*/, 120);
    check(slash !== null, "slash evidence for n0 applied");
    if (slash) console.log("  " + slash[0]);

    const ni = await waitNodeDisabled("n0", 90);
    check(ni !== null, "n0 is disabled with zero full_stake");
    if (ni) {
        check(ni.enabled === false, "n0.enabled == false");
        check(BigInt(ni.full_stake) === 0n, "n0.full_stake == 0");
    }

    if (abortEpoch >= 0) {
        const h = await waitStateHeight(abortEpoch + 1, 90);
        check(h !== null, "chain advanced past abort epoch " + abortEpoch
              + (h !== null ? " (height=" + h + ")" : ""));
    }

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => {
    console.log(RED + "ERR: " + errStr(e) + RESET);
    std.exit(1);
});
setInterval(() => {}, 1000000);
export {};
