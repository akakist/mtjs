#!/usr/local/bin/mtjs
import * as std from "std";

// Граница загрузка/вызов (C3c): опак контекста JSI — только контекст вызова.
//  - registerMethod/registerView внутри метода — TypeError "only at top level";
//  - API вызова (getGranule) на верхнем уровне — TypeError "no call context",
//    contract_deploy отклоняет такой исходник.
// Каждый такой tx — status err, нода жива, цепочка идёт (в конце валидный tx).

function jstr(v: any): string {
    return JSON.stringify(v, (_k: string, x: any) => (typeof x === "bigint" ? Number(x) : x));
}

const node = "127.0.0.1:2301";
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";
const CONTRACTS = std.getenv("MTJS_TSI_CONTRACTS") || "/home/bsr/mtjs/src/js/tsi/dist/contracts";
const GAS_LIMIT = 100000;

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
            rej({ errcode: 1, errstr: "timed out (no block with tx " + h.slice(0, 8) + ")" });
        }, to * 1000);
        pending[h] = { resolve: res, reject: rej, timer };
    });
}

let rootSk = "";
const rootAddr = mtjs.addr_from_name("root");
async function loadKeys() {
    const keys = JSON.parse(await mtjs.fs.readFile(KEYS_PATH));
    const r = keys.users?.root?.keys?.[0];
    if (!r?.sk) throw new Error("keys_test.json: no users.root.keys[0].sk");
    rootSk = r.sk;
}
async function getNonce(addr: string): Promise<bigint> {
    return BigInt((await mtjs.get_user_nonce(node, addr, 3)).nonce);
}

// Отправить tx от root и дождаться блока с ним. Уведомление о блоке до клиента
// иногда теряется (то же в chk-vote-all/chk-ttl) — тогда, как в chk-ttl,
// отправляем заново со свежим nonce.
async function submit(tx: any[], retries = 5): Promise<{ st: string; es: string }> {
    for (let attempt = 0; attempt < retries; attempt++) {
        const nonce = await getNonce(rootAddr);
        const req = { tx, nonce: nonce.toString(), value: 0, gasLimit: GAS_LIMIT, priority: 0,
                      sender: rootAddr, key_id: 0 };
        const rsp = await mtjs.tx_submit(node, 1, jstr(req), rootSk, nonce.toString(), () => {});
        if (rsp.err) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("submit: " + rsp.err_str);
        }
        let b: Block;
        try {
            b = await waitTx(rsp.tx_hash, 30);
        } catch (e) {
            console.log("  (" + errStr(e) + " — resubmitting)");
            if (attempt + 1 < retries) continue;
            throw e;
        }
        const st = b.status(rsp.tx_hash);
        const es = b.errstr(rsp.tx_hash) || "";
        if (st === "err" && es.indexOf("invalid nonce") >= 0 && attempt + 1 < retries) {
            await new Promise(r => setTimeout(r, 300)); continue;
        }
        return { st, es };
    }
    throw new Error("submit: retries exhausted");
}

async function deployOrUpdate(name: string): Promise<{ st: string; es: string }> {
    const src = await mtjs.fs.readFile(CONTRACTS + "/" + name + ".js");
    const c = await mtjs.get_contract(node, name, 3);
    const method = c.found ? "contract_update" : "contract_deploy";
    const params: any = c.found ? { name, src } : { name, src, ttl: 100000 };
    const r = await submit([{ contract: "root", method, params }]);
    // deploy прошёл, но уведомление потерялось и повторная отправка упёрлась
    // в уже созданный контракт — тогда обновляем исходник
    if (!c.found && r.st === "err" && r.es.indexOf("already registered") >= 0)
        return submit([{ contract: "root", method: "contract_update", params: { name, src } }]);
    return r;
}

async function expectErr(title: string, tx: any[], mention: string) {
    console.log("\n[" + title + "]");
    const { st, es } = await submit(tx);
    console.log("  status:", st, "errstr:", es);
    check(st === "err", title + ": status err");
    check(es.indexOf(mention) >= 0, title + ": errstr mentions '" + mention + "' (got: " + es + ")");
}

async function main() {
    await loadKeys();
    console.log("=== CONTRACT BOUNDARY TEST (node " + node + ") ===");

    const r = await deployOrUpdate("boundary_reg");
    check(r.st === "ok", "deploy/update boundary_reg ok (errstr=" + r.es + ")");

    // register* внутри метода
    await expectErr("registerMethod inside a method", [{ contract: "boundary_reg", method: "reg", params: {} }], "only at top level");
    await expectErr("registerView inside a method", [{ contract: "boundary_reg", method: "regView", params: {} }], "only at top level");

    // методы контракта не испорчены
    console.log("\n[boundary_reg.noop]");
    const n1 = await submit([{ contract: "boundary_reg", method: "noop", params: {} }]);
    console.log("  status:", n1.st, "errstr:", n1.es);
    check(n1.st === "ok", "boundary_reg.noop ok");

    // getGranule на верхнем уровне: deploy отклонён, контракта нет
    const bt = await mtjs.get_contract(node, "boundary_top", 3);
    if (bt.found) {
        check(false, "boundary_top already exists (deployed before the fix?) — use a fresh cluster");
    } else {
        console.log("\n[deploy boundary_top]");
        const d = await deployOrUpdate("boundary_top");
        console.log("  status:", d.st, "errstr:", d.es);
        check(d.st === "err", "deploy boundary_top: status err");
        check(d.es.indexOf("no call context") >= 0, "deploy boundary_top: errstr mentions 'no call context' (got: " + d.es + ")");
        const after = await mtjs.get_contract(node, "boundary_top", 3);
        check(!after.found, "boundary_top not created");
    }

    // цепочка жива
    console.log("\n[valid call after]");
    const ok = await submit([{ contract: "boundary_reg", method: "noop", params: {} }]);
    console.log("  status:", ok.st, "errstr:", ok.es);
    check(ok.st === "ok", "boundary_reg.noop ok");

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => { console.log(RED + "ERR: " + errStr(e) + RESET); std.exit(2); });
setInterval(() => {}, 1000000);
export {};
