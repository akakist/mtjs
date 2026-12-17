#!/usr/local/bin/mtjs
import * as std from "std";

// JSON.stringify с поддержкой BigInt (значения гранул — 128-битные)
function jstr(v: any): string {
    return JSON.stringify(v, (_k: string, x: any) => (typeof x === "bigint" ? Number(x) : x));
}

const node = "127.0.0.1:2301";
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";

let rootSk = ""; let rootPk = ""; let aliceAddr = "";
async function loadKeys() {
    const raw = await mtjs.fs.readFile(KEYS_PATH);
    const keys = JSON.parse(raw);
    const r = keys.users?.root?.keys?.[0];
    if (!r?.sk || !r?.pk) throw new Error("keys_test.json: no users.root.keys[0].sk/pk");
    rootSk = r.sk; rootPk = r.pk;
    aliceAddr = keys.users?.alice?.addr || "";
}

const GREEN = "\x1b[32m"; const RED = "\x1b[31m"; const RESET = "\x1b[0m";
let pass = 0, fail = 0;
function check(c: boolean, m: string) {
    if (c) { pass++; console.log("  " + GREEN + "✅" + RESET + " " + m); }
    else   { fail++; console.log("  " + RED   + "❌" + RESET + " " + m); }
}
function errStr(e: any): string {
    return (e && typeof e === "object" && ("errcode" in e || "errstr" in e))
        ? "errcode=" + e.errcode + " errstr=" + e.errstr : String(e);
}

const pending: { [h: string]: { resolve: (b: Block) => void; reject: (e: any) => void; timer: any } } = {};
const txSeenBlocks: { [h: string]: Block } = {};
const recentBlocks: { [h: string]: Block } = {};
mtjs.tx_subscribe(node, (b: Block) => {
    for (const h of b.tx_hashes) { if (!txSeenBlocks[h]) txSeenBlocks[h] = b; }
    for (const h of b.tx_hashes) {
        recentBlocks[h] = b;
        const p = pending[h];
        if (p) { delete pending[h]; clearTimeout(p.timer); p.resolve(b); }
    }
    const ks = Object.keys(recentBlocks);
    if (ks.length > 500) delete recentBlocks[ks[0]];
});
function waitTx(h: string, to: number): Promise<Block> {
    if (txSeenBlocks[h]) { const b = txSeenBlocks[h]; delete txSeenBlocks[h]; return Promise.resolve(b); }
    if (recentBlocks[h]) { const b = recentBlocks[h]; delete recentBlocks[h]; return Promise.resolve(b); }
    return new Promise<Block>((res, rej) => {
        const timer = setTimeout(() => { delete pending[h]; rej({ errcode: 1, errstr: "timeout" }); }, to * 1000);
        pending[h] = { resolve: res, reject: rej, timer };
    });
}
async function getNonce(addr: string): Promise<bigint> {
    const ui = await mtjs.get_user_nonce(node, addr, 3);
    console.log("getNonce: " + ui.nonce);
    return BigInt(ui.nonce);
}

async function submitAndWait(sk: string, addr: string, tx: any[], value = 0, gasLimit = 100000, retries = 5) {
    for (let attempt = 0; attempt < retries; attempt++) {
        const nonce = await getNonce(addr);
        const req = { tx, nonce: nonce.toString(), value, gasLimit, priority: 0, sender: addr, key_id: 0 };
        const rsp = await mtjs.tx_submit(node, 1, jstr(req), sk, nonce.toString(), () => {});
        if (rsp.err) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("submit: " + rsp.err_str);
        }
        const b = await waitTx(rsp.tx_hash, 10);
        const st = b.status(rsp.tx_hash);
        const es = b.errstr(rsp.tx_hash) || "";
        if (st === "err" && es.indexOf("invalid nonce") >= 0) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("invalid nonce: " + es);
        }
        return { rsp, block: b, nonce };
    }
    throw new Error("submitAndWait: retries exhausted");
}

const rootAddr = mtjs.addr_from_name("root");

async function getState() {
    return await mtjs.get_state(node, 3);
}

async function main() {
    await loadKeys();
    console.log("=== STATE TEST (node " + node + ") ===");

    const rb = BigInt((await mtjs.get_user_nonce(node, rootAddr, 3)).balance);
    if (rb < 50000000n) {
        if (rb < 200000n) { check(false, "root low — clean db"); return; }
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "mint", params: { amount: "100000000" } },
        ], 0, 20000);
        check(block.status(rsp.tx_hash) === "ok", "mint root");
    }

    const s0 = await getState();
    console.log("  state0:", jstr(s0));
    check(s0.found === true, "state found");
    check(s0.chain_id === 1, "chain_id == 1");
    check(s0.genesis_time > 0, "genesis_time > 0");
    check(s0.node_count >= 10, "node_count >= 10 (init_root)");
    check(typeof s0.total_supply === "string", "total_supply string");
    check(typeof s0.total_stake === "string", "total_stake string");
    check(typeof s0.account_count === "number", "account_count number");
    check(typeof s0.node_count === "number", "node_count number");
    check(typeof s0.contract_count === "number", "contract_count number");
    check(typeof s0.tx_count === "number", "tx_count number");
    check(typeof s0.block_height === "number", "block_height number");
    const supply0 = BigInt(s0.total_supply);
    const tx0 = s0.tx_count;
    const bh0 = s0.block_height;

    {
        console.log("\n[t1] mint 1000 → total_supply +1000");
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "mint", params: { amount: "1000" } },
        ]);
        check(block.status(rsp.tx_hash) === "ok", "mint 1000 ok (errstr=" + (block.errstr(rsp.tx_hash) || "") + ")");
        const s1 = await getState();
        const supply1 = BigInt(s1.total_supply);
        check(supply1 === supply0 + 1000n, "total_supply +1000: " + supply0 + " -> " + supply1);
        check(s1.tx_count > tx0, "tx_count grew: " + tx0 + " -> " + s1.tx_count);
        check(s1.block_height > bh0, "block_height grew: " + bh0 + " -> " + s1.block_height);
    }

    {
        console.log("\n[t2] transfer (ok) → tx_count/block_height");
        const s1 = await getState();
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "transfer", params: { to: aliceAddr || rootAddr, amount: "1" } },
        ], 100000, 20000);
        const s2 = await getState();
        check(s2.tx_count > s1.tx_count, "tx_count grew: " + s1.tx_count + " -> " + s2.tx_count);
    }

    {
        console.log("\n[t3] contract_deploy → contract_count++");
        const s1 = await getState();
        const src = "registerMethod('noop', function(p, m) {});";
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "contract_deploy", params: { name: "state_test_" + Date.now(), src, ttl:100000 } },
        ]);
        check(block.status(rsp.tx_hash) === "ok", "deploy ok (errstr=" + (block.errstr(rsp.tx_hash) || "") + ")");
        const s2 = await getState();
        check(s2.contract_count > s1.contract_count, "contract_count grew: " + s1.contract_count + " -> " + s2.contract_count);
    }

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => console.log(RED + "ERR: " + errStr(e) + RESET));
setInterval(() => {}, 1000000);
export {};