#!/usr/local/bin/mtjs
import * as std from "std";

// JSON.stringify с поддержкой BigInt (значения гранул — 128-битные)
function jstr(v: any): string {
    return JSON.stringify(v, (_k: string, x: any) => (typeof x === "bigint" ? Number(x) : x));
}

// гранулы/эмиты хранят целые как BigInt, а тесты сравнивают с обычными числами
function unBig(v: any): any {
    if (typeof v === "bigint") return Number(v);
    if (Array.isArray(v)) return v.map(unBig);
    if (v && typeof v === "object") {
        const o: any = {};
        for (const k of Object.keys(v)) o[k] = unBig(v[k]);
        return o;
    }
    return v;
}


const node = "127.0.0.1:2301";
const GYM_SRC_PATH = "/home/bsr/mtjs/src/js/tsi/dist/contracts/gym.js";
const GAS_LIMIT = 100000;
const PRICE_PER_VISIT = 10;
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";

let rootSk = ""; let rootPk = "";
async function loadKeys() {
    const raw = await mtjs.fs.readFile(KEYS_PATH);
    const keys = JSON.parse(raw);
    const r = keys.users?.root?.keys?.[0];
    if (!r?.sk || !r?.pk) throw new Error("keys_test.json: no users.root.keys[0].sk/pk");
    rootSk = r.sk; rootPk = r.pk;
}

const GREEN = "\x1b[32m"; const RED = "\x1b[31m"; const RESET = "\x1b[0m";
let pass = 0; let fail = 0;
function check(cond: boolean, msg: string) {
    if (cond) { pass++; console.log("  " + GREEN + "✅" + RESET + " " + msg); }
    else      { fail++; console.log("  " + RED   + "❌" + RESET + " " + msg); }
}
function errStr(e: any): string {
    if (e && typeof e === "object" && ("errcode" in e || "errstr" in e))
        return "errcode=" + e.errcode + " errstr=" + e.errstr;
    return String(e);
}

const pending: { [h: string]: { resolve: (b: Block) => void; reject: (e: any) => void; timer: any } } = {};
const txSeenBlocks: { [h: string]: Block } = {};
mtjs.tx_subscribe(node, (b: Block) => {
    for (const h of b.tx_hashes) { if (!txSeenBlocks[h]) txSeenBlocks[h] = b; }
    for (const h of b.tx_hashes) {
        const p = pending[h];
        if (p) { delete pending[h]; clearTimeout(p.timer); p.resolve(b); }
    }
});
function waitTx(h: string, to: number): Promise<Block> {
    if (txSeenBlocks[h]) { const b = txSeenBlocks[h]; delete txSeenBlocks[h]; return Promise.resolve(b); }
    return new Promise<Block>((res, rej) => {
        const timer = setTimeout(() => {
            delete pending[h];
            rej({ errcode: 1, errstr: "timed out (no block with tx " + h.slice(0,8) + ")" });
        }, to * 1000);
        pending[h] = { resolve: res, reject: rej, timer };
    });
}
async function getNonce(addr: string): Promise<bigint> {
    const ui = await mtjs.get_user_nonce(node, addr, 3);
    console.log("getNonce: " + ui.nonce);
    return BigInt(ui.nonce);
}
async function getBalance(addr: string): Promise<bigint> {
    const ui = await mtjs.get_user_nonce(node, addr, 3);
    return BigInt(ui.balance);
}
async function getNonceBal(addr: string): Promise<{ nonce: bigint; bal: bigint }> {
    const ui = await mtjs.get_user_nonce(node, addr, 3);
    return { nonce: BigInt(ui.nonce), bal: BigInt(ui.balance) };
}

async function submitAndWait(sk: string, addr: string, tx: any[], value = 0, gasLimit = GAS_LIMIT, retries = 5) {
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

async function submitAndWaitErr(sk: string, addr: string, tx: any[], value = 0, gasLimit = GAS_LIMIT, retries = 5) {
    for (let attempt = 0; attempt < retries; attempt++) {
        const nonce = await getNonce(addr);
        const req = { tx, nonce: nonce.toString(), value, gasLimit, priority: 0, sender: addr, key_id: 0 };
        const rsp = await mtjs.tx_submit(node, 1, jstr(req), sk, nonce.toString(), () => {});
        if (rsp.err) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("submit: " + rsp.err_str);
        }
        let b: Block;
        try {
            b = await waitTx(rsp.tx_hash, 30);
        } catch (e) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw e;
        }
        const st = b.status(rsp.tx_hash);
        const es = b.errstr(rsp.tx_hash) || "";
        if (st === "err" && es.indexOf("invalid nonce") >= 0) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("invalid nonce: " + es);
        }
        return { rsp, block: b, nonce };
    }
    throw new Error("submitAndWaitErr: retries exhausted");
}

const rootAddr = mtjs.addr_from_name("root");

async function ensureRootFunded(minBalance: bigint) {
    const bal = await getBalance(rootAddr);
    console.log("  root balance:", bal.toString(), "min:", minBalance.toString());
    if (bal >= minBalance) { check(true, "root funded >= " + minBalance.toString()); return; }
    if (bal < 200000n) { check(false, "root balance too low for mint — clean db"); return; }
    const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
        { contract: "root", method: "mint", params: { amount: "100000000" } },
    ], 0, 20000);
    check(block.status(rsp.tx_hash) === "ok", "mint root 100M ok");
}
async function ensureGym(src: string) {
    const c = await mtjs.get_contract(node, "gym", 3);
    if (c.found) {
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "contract_update", params: { name: "gym", src } },
        ]);
        check(block.status(rsp.tx_hash) === "ok", "contract_update gym ok");
    } else {
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "root", method: "contract_deploy", params: { name: "gym", src, ttl:10000 } },
        ]);
        check(block.status(rsp.tx_hash) === "ok", "contract_deploy gym ok");
    }
}
async function ensureInit() {
    const r = await mtjs.get_contract_data(node, "gym", "admin", 3);
    if (r.found) { check(true, "gym already init"); return; }
    const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
        { contract: "gym", method: "init", params: { admin: rootAddr } },
    ]);
    check(block.status(rsp.tx_hash) === "ok", "gym.init ok");
}
async function getVisits(): Promise<number> {
    const r = await mtjs.get_contract_data(node, "gym", "abonement" + rootAddr, 3);
    if (!r.found) return -1;
    return Number(unBig(r.value).visits);
}
function childEmits(block: Block, txHash: string, seqId: number): { name: string; value: any }[] {
    const ch = block.children(txHash);
    if (!ch) return [];
    const node = (ch as any)[String(seqId)];
    if (!node || !node.emits) return [];
    const out: { name: string; value: any }[] = [];
    for (const e of node.emits) {
        let val: any = e[1];
        val = unBig(val);
        out.push({ name: e[0], value: val });
    }
    return out;
}
function findEmit(list: { name: string; value: any }[], name: string): any | null {
    for (const e of list) if (e.name === name) return e.value;
    return null;
}

async function main() {
    await loadKeys();
    console.log("=== GYM BUY (node " + node + ") ===");

    await ensureRootFunded(50_000_000n);

    let src = "";
    try { src = await mtjs.fs.readFile(GYM_SRC_PATH); }
    catch (e: any) { check(false, "read gym src: " + errStr(e)); return; }
    check(src.length > 0, "gym src read (" + src.length + " bytes)");

    await ensureGym(src);
    await ensureInit();

    {
        console.log("\n[1] buyVisits(5) value=50 → visits+=5, emit PassIssued");
        const visits0 = await getVisits();
        const { nonce: n0, bal: b0 } = await getNonceBal(rootAddr);
        const total = 5 * PRICE_PER_VISIT;
        const { rsp, block } = await submitAndWait(rootSk, rootAddr, [
            { contract: "gym", method: "buyVisits", params: { visits: 5 } },
        ], total);
        check(block.status(rsp.tx_hash) === "ok", "buyVisits ok (errstr=" + block.errstr(rsp.tx_hash) + ")");
        const visits1 = await getVisits();
        const v0 = visits0 < 0 ? 0 : visits0;
        check(visits1 === v0 + 5, "visits +5: " + v0 + " -> " + visits1);
        const em = childEmits(block, rsp.tx_hash, 0);
        console.log("  emits[0]:", jstr(em));
        const pi = findEmit(em, "PassIssued");
        check(pi !== null, "PassIssued present");
        if (pi) {
            check(String(pi.user) === rootAddr, "PassIssued.user == root");
            check(Number(pi.paid) === total, "PassIssued.paid == " + total + " (got " + pi.paid + ")");
        }
        const { nonce: n1, bal: b1 } = await getNonceBal(rootAddr);
        check(n1 === n0 + 1n, "nonce +1");
        check(b1 <= b0 - BigInt(total), "balance <= b0 - " + total + " (value + gas): " + b0.toString() + " -> " + b1.toString());
    }

    {
        console.log("\n[2] buyVisits(5) value=0 → consumeValue insufficient value (err)");
        const visits0 = await getVisits();
        const { nonce: n0, bal: b0 } = await getNonceBal(rootAddr);
        const { rsp, block } = await submitAndWaitErr(rootSk, rootAddr, [
            { contract: "gym", method: "buyVisits", params: { visits: 5 } },
        ], 0);
        check(block.status(rsp.tx_hash) === "err", "status err");
        const es = block.errstr(rsp.tx_hash) || "";
        console.log("  errstr:", es);
        check(es.indexOf("insufficient value") >= 0, "errstr mentions insufficient value");
        const visits1 = await getVisits();
        check(visits1 === visits0, "visits unchanged: " + visits0 + " -> " + visits1);
        const { nonce: n1, bal: b1 } = await getNonceBal(rootAddr);
        check(n1 === n0 + 1n, "nonce +1 (err TX)");
        check(b1 <= b0, "balance not increased (gas charged): " + b0.toString() + " -> " + b1.toString());
    }

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED   + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => console.log(RED + "ERR: " + errStr(e) + RESET));
setInterval(() => {}, 1000000);
export {};