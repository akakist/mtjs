#!/usr/local/bin/mtjs
import * as std from "std";

// JSON.stringify с поддержкой BigInt (значения гранул — 128-битные)
function jstr(v: any): string {
    return JSON.stringify(v, (_k: string, x: any) => (typeof x === "bigint" ? Number(x) : x));
}

const node = "127.0.0.1:2301";

const pending: { [h: string]: { resolve: (b: Block) => void; reject: (e: any) => void; timer: any } } = {};
const txSeenBlocks: { [h: string]: Block } = {};
mtjs.tx_subscribe(node, (b: Block) => {
    for (const h of b.tx_hashes) {
        if (!txSeenBlocks[h]) txSeenBlocks[h] = b;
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
        if (r?.sk) { sk = r.sk; pk = r.pk || ""; return; }
    } catch (_) {}
    sk = std.getenv("u_root_ed_sk") || std.getenv("k_root_ed_sk") || "";
    pk = std.getenv("k_root_ed_pk") || "";
    if (sk && pk) return;
    throw new Error(KEYS_PATH + ": no users.root.keys[0].sk/pk and no root env keys");
}

async function main() {
    await loadKeys();
    const addr = mtjs.addr_from_name("root");
    const ui = await mtjs.get_user_nonce(node, addr, 2);
    const nonce = ui.nonce.toString();
    console.log("nonce:", nonce);

    // Future-nonce transactions are retained for a later round (they are not
    // an error block).  Exercise a failing transaction with the current nonce:
    // an unknown root method is admitted, included and fails at execution.
    const tx = [{ contract: "root", method: "no_such_method", params: {} }];
    const req = { tx, nonce, value: 1000000, gasLimit: 100000, priority: 0, sender: addr, key_id: 0 };
    const rsp = await mtjs.tx_submit(node, 1, jstr(req), sk, nonce, () => {});
    console.log("submit:", rsp.err, rsp.err_str, rsp.tx_hash);
    if (rsp.err) { console.log("RESULT: FAIL rejected before block"); std.exit(1); }

    const block = await waitTx(rsp.tx_hash, 10);
    const status = block.status(rsp.tx_hash);
    console.log("status:", status);
    console.log("errstr:", block.errstr(rsp.tx_hash));
    if (status !== "err") {
        console.log("RESULT: FAIL expected err, got " + status);
        std.exit(1);
    }
    console.log("emits:", jstr(block.emits(rsp.tx_hash)));
}
main().then(() => {console.log("OK"); std.exit(0);}).catch((e: any) =>{ console.log("ERR:", jstr(e)); std.exit(1);});

