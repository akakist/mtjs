#!/usr/local/bin/mtjs
import * as std from "std";
// JSON.stringify с поддержкой BigInt (значения гранул — 128-битные)
function jstr(v) {
    return JSON.stringify(v, (_k, x) => (typeof x === "bigint" ? Number(x) : x));
}
const node = "127.0.0.1:2301";
// Ключ root берём из того же keys_test.json, с которым поднимали genesis.
// Env-переменные (u_root_ed_sk/k_root_ed_pk) — только как fallback.
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";
let sk = "";
let pk = "";
async function loadKeys() {
    // keys_test.json is the source of truth for this cluster.  Legacy
    // u_root_ed_sk/k_root_ed_* env vars may point to an older genesis and are
    // only a fallback when the file is unavailable.
    try {
        const keys = JSON.parse(await mtjs.fs.readFile(KEYS_PATH));
        const r = keys.users?.root?.keys?.[0];
        if (r?.sk) {
            sk = r.sk;
            pk = r.pk || "";
            return;
        }
    }
    catch (_) { }
    sk = std.getenv("u_root_ed_sk") || std.getenv("k_root_ed_sk") || "";
    pk = std.getenv("k_root_ed_pk") || "";
    if (sk && pk)
        return;
    throw new Error(KEYS_PATH + ": no users.root.keys[0].sk/pk and no root env keys");
}
let fail = 0;
function check(cond, msg) {
    if (cond) {
        console.log("  ✅", msg);
    }
    else {
        fail++;
        console.log("  ❌", msg);
    }
}
function errStr(e) {
    if (e && typeof e === "object" && ("errcode" in e || "errstr" in e))
        return "errcode=" + e.errcode + " errstr=" + e.errstr;
    return String(e);
}
async function main() {
    await loadKeys();
    console.log("[t5] get_block (next block)");
    const addr = mtjs.addr_from_name("root");
    const ui = await mtjs.get_user_nonce(node, addr, 3);
    const nonce = BigInt(ui.nonce);
    const p = mtjs.get_block(node, 10);
    const tx = [{ contract: "root", method: "mint", params: { amount: "1" } }];
    const req = { tx, nonce: nonce.toString(), value: 1000000, gasLimit: 100000, priority: 0, sender: addr, key_id: 0 };
    const rsp = await mtjs.tx_submit(node, 1, jstr(req), sk, nonce.toString(), () => { });
    console.log("  submit:", rsp.err, rsp.err_str);
    if (rsp.err) {
        check(false, "submit failed");
        return;
    }
    const t0 = Date.now();
    const b = await p;
    const dt = Date.now() - t0;
    console.log("  block_hash:", b.block_hash, "tx_hashes:", b.tx_hashes.length, "in", dt, "ms");
    console.log("  includes my tx:", b.tx_hashes.indexOf(rsp.tx_hash) >= 0);
    check(b.block_hash.length > 0, "block_hash non-empty");
    check(Array.isArray(b.tx_hashes), "tx_hashes is array");
    check(dt < 10500, "resolved < 10.5s");
}
main()
    .then(() => { console.log("OK"); std.exit(fail ? 1 : 0); })
    .catch((e) => { console.log("ERR:", errStr(e)); std.exit(1); });
setInterval(() => { }, 1000000);
