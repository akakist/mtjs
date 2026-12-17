#!/usr/local/bin/mtjs
import * as std from "std";

// Плохой вход tx (триаж P0 #2): каждый такой tx должен стать обычной
// ошибкой tx (status err), не трогать чужие балансы и не останавливать
// цепочку. В конце валидный tx проходит — блоки идут дальше.

function jstr(v: any): string {
    return JSON.stringify(v, (_k: string, x: any) => (typeof x === "bigint" ? Number(x) : x));
}

const node = "127.0.0.1:2301";
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";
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
            rej({ errcode: 1, errstr: "timed out (no block with tx " + h.slice(0, 8) + ") — chain stalled?" });
        }, to * 1000);
        pending[h] = { resolve: res, reject: rej, timer };
    });
}

type User = { addr: string; sk: string };
async function userOf(name: string): Promise<User> {
    const keys = JSON.parse(await mtjs.fs.readFile(KEYS_PATH));
    const u = keys.users?.[name];
    if (!u?.addr || !u?.keys?.[0]?.sk) throw new Error("keys_test.json: no users." + name);
    return { addr: u.addr, sk: u.keys[0].sk };
}
async function getNonce(addr: string): Promise<bigint> {
    return BigInt((await mtjs.get_user_nonce(node, addr, 3)).nonce);
}
async function getBalance(addr: string): Promise<bigint> {
    return BigInt((await mtjs.get_user_nonce(node, addr, 3)).balance);
}

// Отправить tx, собранный из полей `fields` (любой формы, в т.ч. кривой),
// и дождаться блока с ним. Возвращает статус и текст ошибки.
async function submit(u: User, fields: any, retries = 5): Promise<{ st: string; es: string }> {
    for (let attempt = 0; attempt < retries; attempt++) {
        const nonce = await getNonce(u.addr);
        const req: any = { nonce: nonce.toString(), value: 0, gasLimit: GAS_LIMIT, priority: 0,
                           sender: u.addr, key_id: 0, ...fields };
        for (const k of Object.keys(req)) if (req[k] === undefined) delete req[k];
        const rsp = await mtjs.tx_submit(node, 1, jstr(req), u.sk, nonce.toString(), () => {});
        if (rsp.err) {
            if (attempt + 1 < retries) { await new Promise(r => setTimeout(r, 300)); continue; }
            throw new Error("submit: " + rsp.err_str);
        }
        let b: Block;
        try {
            b = await waitTx(rsp.tx_hash, 30);
        } catch (e) {
            // уведомление о блоке до клиента иногда теряется (то же в chk-vote-all/chk-ttl);
            // как в chk-ttl — отправляем заново со свежим nonce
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

async function expectErr(title: string, u: User, fields: any, mention: string) {
    console.log("\n[" + title + "]");
    const { st, es } = await submit(u, fields);
    console.log("  status:", st, "errstr:", es);
    check(st === "err", title + ": status err");
    check(es.indexOf(mention) >= 0, title + ": errstr mentions '" + mention + "' (got: " + es + ")");
}

async function main() {
    console.log("=== TX INPUT TEST (node " + node + ") ===");
    const root = await userOf("root");
    const bob = await userOf("bob");      // шлёт кривые tx
    const alice = await userOf("alice");  // «жертва»: её баланс не должен уменьшиться
    const a0 = await getBalance(alice.addr);
    const b0 = await getBalance(bob.addr);
    console.log("  before: bob=" + b0 + " alice=" + a0);

    // отрицательные суммы (раньше: перевод «от жертвы» и стейк из ничего)
    await expectErr("transfer amount -1000", bob,
        { tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "-1000" } }] }, "amount");
    await expectErr("node_stake amount -1000", bob,
        { tx: [{ contract: "root", method: "node_stake", params: { node: "n1", amount: "-1000" } }] }, "amount");
    await expectErr("mint amount -5", root,
        { tx: [{ contract: "root", method: "mint", params: { amount: -5 } }] }, "amount");

    // value: переполнение суммы gasLimit+value, мусор, отрицательное, дробное
    await expectErr("value near INT64_MAX", bob,
        { value: "9223372036854700000", tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "1" } }] },
        "not enough funds");
    await expectErr("value \"abc\"", bob,
        { value: "abc", tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "1" } }] }, "value");
    await expectErr("value -5", bob,
        { value: -5, tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "1" } }] }, "value");
    await expectErr("value 1.5", bob,
        { value: 1.5, tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "1" } }] }, "value");

    // нет списка команд
    await expectErr("no tx field", bob, { tx: undefined }, "tx");

    // кривой hex и ключи
    await expectErr("transfer to \"zz\"", bob,
        { tx: [{ contract: "root", method: "transfer", params: { to: "zz", amount: "1" } }] }, "hex");
    await expectErr("node_create pk_bls \"zz\"", bob,
        { tx: [{ contract: "root", method: "node_create", params: {
            name: "txinput_bad", ip: "127.0.0.1:9999", pk_ed: "00".repeat(32), pk_bls: "zz", ttl: 100000 } }] }, "pk_bls");
    await expectErr("node_create pk_bls not a point", bob,
        { tx: [{ contract: "root", method: "node_create", params: {
            name: "txinput_bad", ip: "127.0.0.1:9999", pk_ed: "00".repeat(32), pk_bls: "11".repeat(48), ttl: 100000 } }] },
        "pk_bls: invalid");

    const a1 = await getBalance(alice.addr);
    const b1 = await getBalance(bob.addr);
    console.log("\n  after bad txs: bob=" + b1 + " alice=" + a1);
    check(a1 === a0, "alice balance unchanged (delta=" + (a1 - a0) + ")");
    check(b1 <= b0, "bob did not gain tokens (delta=" + (b1 - b0) + ")");

    // цепочка жива: валидный tx проходит
    console.log("\n[valid transfer after bad txs]");
    const ok = await submit(bob,
        { value: 1, tx: [{ contract: "root", method: "transfer", params: { to: alice.addr, amount: "1" } }] });
    console.log("  status:", ok.st, "errstr:", ok.es);
    check(ok.st === "ok", "valid transfer ok");
    const a2 = await getBalance(alice.addr);
    check(a2 === a1 + 1n, "alice +1 (got delta " + (a2 - a1) + ")");

    console.log("\n=== RESULT: " + pass + " passed, " + fail + " failed ===");
    if (fail === 0) console.log(GREEN + "DONE" + RESET);
    else            console.log(RED + "FAIL" + RESET);
    std.exit(fail);
}

main().catch((e: any) => { console.log(RED + "ERR: " + errStr(e) + RESET); std.exit(2); });
setInterval(() => {}, 1000000);
export {};
