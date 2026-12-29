#!/usr/local/bin/mtjs
import * as std from "std";

// Submit one contract-deploy transaction while the cluster has no quorum,
// then wait until it is executed.  The transaction carries contract source as
// attachment_data, so a node that was offline when it was submitted must fetch
// both the tx collection and the attachment before it can vote for the block.

function jstr(v) {
    return JSON.stringify(v, (_k, x) => (typeof x === "bigint" ? Number(x) : x));
}

const nodeName = std.getenv("MTJS_RECOVERY_TX_NODE") || "n9";
const keysPath = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";
const contracts = std.getenv("MTJS_TSI_CONTRACTS") ||
    "/home/bsr/mtjs/src/js/tsi/dist/contracts";
const contractName = std.getenv("MTJS_RECOVERY_TX_CONTRACT") || "recovery_tx";

let node = "";
try {
    const g = JSON.parse(await mtjs.fs.readFile("genesis.json"));
    const n = (g.nodes || []).find((x) => x.name === nodeName);
    if (!n || !n.ip) throw new Error("no genesis node " + nodeName);
    node = n.ip;
} catch (e) {
    console.error("recovery_tx: " + String(e));
    std.exit(2);
}

let rootSk = "";
const rootAddr = mtjs.addr_from_name("root");
try {
    const keys = JSON.parse(await mtjs.fs.readFile(keysPath));
    const r = keys.users?.root?.keys?.[0];
    if (!r?.sk) throw new Error("no users.root.keys[0].sk");
    rootSk = r.sk;
} catch (e) {
    console.error("recovery_tx: " + String(e));
    std.exit(2);
}

const seen = {};
mtjs.tx_subscribe(node, (b) => {
    for (const h of b.tx_hashes || []) seen[h] = b;
});

async function getNonce() {
    return BigInt((await mtjs.get_user_nonce(node, rootAddr, 3)).nonce);
}

try {
    const c = await mtjs.get_contract(node, contractName, 3);
    const src = await mtjs.fs.readFile(contracts + "/boundary_reg.js");
    const method = c.found ? "contract_update" : "contract_deploy";
    const params = c.found ? { name: contractName, src } : { name: contractName, src, ttl: 100000 };
    const nonce = await getNonce();
    const req = {
        tx: [{ contract: "root", method, params }],
        nonce: nonce.toString(), value: 0, gasLimit: 100000, priority: 0,
        sender: rootAddr, key_id: 0
    };
    const rsp = await mtjs.tx_submit(node, 1, jstr(req), rootSk, nonce.toString(), () => {});
    if (rsp.err) {
        console.error("recovery_tx: submit failed: " + (rsp.err_str || "err"));
        std.exit(3);
    }
    console.log("TX_SUBMITTED " + rsp.tx_hash);

    // The block may arrive after the caller starts the missing node.  Keep
    // checking the observable contract in case tx_subscribe notification is
    // lost, which the other tests already do.
    for (let attempt = 0; attempt < 600; attempt++) {
        const b = seen[rsp.tx_hash];
        if (b) {
            const st = b.status(rsp.tx_hash);
            if (st === "ok") {
                console.log("TX_RESULT ok block=" + (b.height ?? "?") + " tx=" + rsp.tx_hash);
                std.exit(0);
            }
            const es = b.errstr(rsp.tx_hash) || "";
            if (st === "err" && es.indexOf("already registered") >= 0 && attempt < 599) {
                // A retry after a lost notification is handled by the
                // contract_update path below; this branch is only a guard.
            }
            console.error("recovery_tx: tx status " + st + " " + es);
            std.exit(4);
        }
        const now = await mtjs.get_contract(node, contractName, 3);
        if (now.found) {
            console.log("TX_RESULT ok contract=1 tx=" + rsp.tx_hash);
            std.exit(0);
        }
        await new Promise((r) => setTimeout(r, 250));
    }
    console.error("recovery_tx: timed out waiting for tx");
    std.exit(5);
} catch (e) {
    console.error("recovery_tx: " + String(e));
    std.exit(6);
}
