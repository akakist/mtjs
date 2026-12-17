#!/usr/local/bin/mtjs
import * as std from "std";

// Значения через границу контракта (C3d–C3j): только байтами (pack_jsi),
// с лимитом вложенности и внутри газа/тиков вызова.
//  - геттер в результате вложенного вызова — под газом вызываемого;
//  - ключ результата — просто ключ (раньше текст исполнялся у вызывающего);
//  - callView/callQuery: params уходят байтами, не объектом чужого рантайма;
//  - значения, ссылающиеся на себя, и глубокие params tx/запроса — ошибка,
//    а не переполнение стека;
//  - RPC-запрос: сеттер на Object.prototype и геттер в результате не вешают ноду.
// Каждый плохой случай — ошибка этого tx/запроса; нода жива, цепочка идёт.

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
async function submit(tx: any[], retries = 5, gasLimit = GAS_LIMIT,
                      patch?: (body: string) => string): Promise<{ st: string; es: string; b: Block; h: string }> {
    for (let attempt = 0; attempt < retries; attempt++) {
        const nonce = await getNonce(rootAddr);
        const req = { tx, nonce: nonce.toString(), value: 0, gasLimit, priority: 0,
                      sender: rootAddr, key_id: 0 };
        const body = patch ? patch(jstr(req)) : jstr(req);
        const rsp = await mtjs.tx_submit(node, 1, body, rootSk, nonce.toString(), () => {});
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
        return { st, es, b, h: rsp.tx_hash };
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


// Эмиты команды seqId из блока (целые приходят BigInt -> Number)
function unBig(v: any): any {
    if (typeof v === "bigint") return Number(v);
    if (Array.isArray(v)) return v.map(unBig);
    if (v && typeof v === "object") { const o: any = {}; for (const k of Object.keys(v)) o[k] = unBig(v[k]); return o; }
    return v;
}
function childEmits(block: Block, txHash: string, seqId: number): { name: string; value: any }[] {
    const ch = block.children(txHash);
    if (!ch) return [];
    const nd = (ch as any)[String(seqId)];
    if (!nd || !nd.emits) return [];
    const out: { name: string; value: any }[] = [];
    for (const e of nd.emits) out.push({ name: e[0], value: unBig(e[1]) });
    return out;
}
function findEmit(list: { name: string; value: any }[], name: string): any {
    for (const e of list) if (e.name === name) return e.value;
    return undefined;
}

async function expectErr(title: string, tx: any[], mention: string, gasLimit = GAS_LIMIT) {
    console.log("\n[" + title + "]");
    const { st, es } = await submit(tx, 5, gasLimit);
    console.log("  status:", st, "errstr:", es);
    check(st === "err", title + ": status err");
    check(es.indexOf(mention) >= 0, title + ": errstr mentions '" + mention + "' (got: " + es + ")");
}

// RPC-запрос к конкретной ноде; ошибка/таймаут -> null
async function view(addr: string, name: string, params: object, to: number): Promise<any> {
    const t0 = Date.now();
    try {
        const r: any = await mtjs.call_view(addr, "values_b", name, params, 5, to);
        console.log("  " + addr + " " + name + " (" + ((Date.now() - t0) / 1000).toFixed(1) + "s): " + jstr(r).slice(0, 200));
        return r;
    } catch (e) {
        console.log("  " + addr + " " + name + " (" + ((Date.now() - t0) / 1000).toFixed(1) + "s): " + errStr(e));
        return null;
    }
}
async function expectViewOk(addr: string, title: string) {
    const r = await view(addr, "q", {}, 10);
    check(r !== null && r.error === false && Number(r.result) === 1, title + ": node " + addr + " still answers");
}

function deepObj(d: number): any { let o: any = {}; for (let i = 0; i < d; i++) o = { a: o }; return o; }

async function main() {
    await loadKeys();
    console.log("=== CONTRACT VALUES TEST (node " + node + ") ===");

    for (const name of ["values_b", "values_a"]) {
        const r = await deployOrUpdate(name);
        check(r.st === "ok", "deploy/update " + name + " ok (errstr=" + r.es + ")");
    }

    // C3d: геттер в результате вложенного вызова — исполняется под газом values_b.
    // Текст ошибки вызываемого до вызывающего пока не доходит (отдельная задача),
    // поэтому проверяем только статус; дальше — что нода жива.
    {
        console.log("\n[getter in a nested call's result]");
        const { st, es } = await submit([{ contract: "values_a", method: "getter", params: {} }]);
        console.log("  status:", st, "errstr:", es);
        check(st === "err", "getter: status err");
    }

    // C3e: ключ результата — данные, а не код
    {
        console.log("\n[key with code in a nested call's result]");
        const { st, es, b, h } = await submit([{ contract: "values_a", method: "inject", params: {} }]);
        const em = childEmits(b, h, 0);
        console.log("  status:", st, "errstr:", es, "emits:", jstr(em));
        check(st === "ok", "inject: status ok");
        check(findEmit(em, "pwned") === undefined, "inject: values_b's code did not run in values_a");
        check(findEmit(em, "keys") === 1, "inject: the result has its one key");
    }

    // результат с BigInt, '<' и undefined
    {
        console.log("\n[BigInt, '<' and undefined in a nested call's result]");
        const { st, es, b, h } = await submit([{ contract: "values_a", method: "mixed", params: {} }]);
        const got = findEmit(childEmits(b, h, 0), "got");
        console.log("  status:", st, "errstr:", es, "got:", jstr(got));
        check(st === "ok", "mixed: status ok");
        check(got !== undefined && got.nType === "bigint" && got.n === 5, "mixed: n arrives as BigInt 5");
        check(got !== undefined && got.s === "a<b", "mixed: string with '<' arrives");
        check(got !== undefined && got.uNull === true, "mixed: undefined arrives as null");
    }

    // C3g: callView с объектом — values_b видит копию со всеми ключами
    {
        console.log("\n[callView with an object as params]");
        const { st, es, b, h } = await submit([{ contract: "values_a", method: "viewObj", params: {} }], 5, 2000000);
        const keys = findEmit(childEmits(b, h, 0), "keys");
        console.log("  status:", st, "errstr:", es, "keys:", keys);
        check(st === "ok", "viewObj: status ok");
        check(keys === 3000, "viewObj: the view sees all 3000 keys");
    }

    // C3f: значения, ссылающиеся на себя
    await expectErr("self-referencing value: emit", [{ contract: "values_b", method: "cycEmit", params: {} }], "nested deeper");
    await expectErr("self-referencing value: granule.set", [{ contract: "values_b", method: "cycSet", params: {} }], "nested deeper");
    await expectErr("self-referencing value: callMethod params", [{ contract: "values_a", method: "cycParams", params: {} }], "nested deeper");

    // C3h: глубокие params tx (JSON строим сами: JSON.stringify на такой глубине упадёт)
    {
        const D = 100000;
        console.log("\n[tx params nested " + D + " levels deep]");
        const { st, es } = await submit([{ contract: "values_b", method: "noop", params: "@DEEP@" }], 5, GAS_LIMIT,
            (s: string) => s.replace('"@DEEP@"', '{"a":'.repeat(D) + "1" + "}".repeat(D)));
        console.log("  status:", st, "errstr:", es);
        check(st === "err", "deep tx params: status err");
        check(es.indexOf("nested deeper") >= 0, "deep tx params: errstr mentions 'nested deeper' (got: " + es + ")");
    }

    // C3h: глубокие params RPC-запроса. 100 > MAX_PACK_DEPTH (64), но 30000
    // валит рекурсивный клиентский packer ещё до запроса; серверный лимит
    // проверяется и на 100.
    {
        const D = 100;
        console.log("\n[query params nested " + D + " levels deep]");
        const r = await view("127.0.0.1:2306", "q", deepObj(D), 15);
        check(r !== null && r.error === true, "deep query params: the query fails");
        check(r !== null && jstr(r).indexOf("nested deeper") >= 0, "deep query params: error mentions 'nested deeper'");
        await expectViewOk("127.0.0.1:2306", "deep query params");
    }

    // C3i: сеттер на Object.prototype не исполняется при разборе params
    {
        console.log("\n[query params with a key that has a setter on Object.prototype]");
        const r = await view("127.0.0.1:2302", "q", { trap: 1 }, 15);
        check(r !== null && r.error === false && Number(r.result) === 1, "trap: the query answers 1");
        await expectViewOk("127.0.0.1:2302", "trap");
    }

    // C3i: геттер в результате запроса — под тиками запроса
    {
        console.log("\n[getter in a query's result]");
        const r = await view("127.0.0.1:2304", "qget", {}, 15);
        check(r !== null && r.error === true, "qget: the query fails");
        check(r !== null && jstr(r).indexOf("interrupted") >= 0, "qget: error mentions 'interrupted'");
        await expectViewOk("127.0.0.1:2304", "qget");
    }

    // цепочка жива
    console.log("\n[valid call after]");
    const ok = await submit([{ contract: "values_b", method: "noop", params: {} }]);
    console.log("  status:", ok.st, "errstr:", ok.es);
    check(ok.st === "ok", "values_b.noop ok");

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => { console.log(RED + "ERR: " + errStr(e) + RESET); std.exit(2); });
setInterval(() => {}, 1000000);
export {};
