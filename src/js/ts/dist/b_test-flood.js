#!/usr/local/bin/mtjs
// b_test-flood.ts — непрерывный поток tx от нескольких независимых пользователей.
// Основа — b_test-node.ts: те же 10 нод, но вместо одного цикла от root
// запускается N параллельных циклов, каждый со своим ключом и своим nonce.
import * as std from "std";
function asyncSleep(ms) {
    return new Promise(resolve => setTimeout(() => resolve(), ms));
}
function jstr(v) {
    return JSON.stringify(v, (_k, x) => (typeof x === "bigint" ? Number(x) : x));
}
const node = "127.0.0.1:2301";
const KEYS_PATH = std.getenv("MTJS_KEYS_PATH") || "keys_test.json";
const N_USERS = 4; // сколько независимых отправителей
const SLEEP_MS = 5; // пауза между tx одного отправителя
const TX_TIMEOUT = 1; // не ждём финализации: поток важнее подтверждений
(async () => {
    let keysRaw = "";
    try {
        keysRaw = await mtjs.fs.readFile(KEYS_PATH);
    }
    catch (e) {
        console.log("readFile " + KEYS_PATH + " err:", String(e));
        process.exit(1);
    }
    const keys = JSON.parse(keysRaw);
    const root = keys.users && keys.users.root && keys.users.root.keys && keys.users.root.keys[0];
    if (!root || !root.sk || !root.pk) {
        console.log("keys_test.json: no users.root.keys[0] sk/pk");
        process.exit(1);
    }
    // отправители: сначала именованные, потом u*
    const senders = [];
    for (const name of ["alice", "bob", "carol", "dave"]) {
        const u = keys.users[name];
        if (u && u.addr && u.keys && u.keys[0] && u.keys[0].sk)
            senders.push({ name: name, addr: u.addr, sk: u.keys[0].sk });
    }
    for (let i = 0; senders.length < N_USERS && i < 100; i++) {
        const u = keys.users["u" + i];
        if (u && u.addr && u.keys && u.keys[0] && u.keys[0].sk)
            senders.push({ name: "u" + i, addr: u.addr, sk: u.keys[0].sk });
    }
    if (senders.length === 0) {
        console.log("no usable sender keys");
        process.exit(1);
    }
    console.log("senders: " + senders.map(s => s.name).join(","));
    // 10 нод — как в b_test-node.ts
    for (let i = 0; i < 10; i++) {
        const name = `n${i}`;
        const k = keys.nodes && keys.nodes[name];
        if (!k) {
            console.log("keys_test.json: no node " + name);
            process.exit(1);
        }
        mtjs.addInstance(`MTJS${i}`, `
            Start=Node
                Node_rpc_addr=127.0.0.1:${2300 + i}
                Node_web_addr=0.0.0.0:${7700 + i}
                Node_http_granule_addr=0.0.0.0:${4500 + i}
                Node_rockdb_path=db/r${i}
                MTJS_PENDING_TIMEOUT=0.2
                MTJS_STACK_SIZE=8388608
                MTJS_THREAD_POOL_SIZE=10
                mtjs_deviceName=Device
                SocketIO_listen_backlog=128
                SocketIO_size=1024
                SocketIO_epoll_timeout_millisec=2000
                SocketIO_n_workers=2
                Oscar_maxPacketSize=33554432
                HTTP_max_post=1000000
                HTTP_doc_urls=/pics,/html,/css
                HTTP_document_root=./www
                GrainWriter_snapshot_modulus=1000
                Node_my_sk_bls=${k.bls_sk}
                Node_my_sk_ed=${k.ed_sk}
                Node_this_node_name=${name}
                Node_sqlite_pn=db/s${i}
                db_name=db${i}
                mysql_max_connections=20
                mysql_host=NULL
                mysql_user=root
                mysql_passwd=gaga123
                mysql_database=md
                mysql_port=0
                mysql_sock=/run/mysqld/mysqld.sock
        `);
    }
    await asyncSleep(200);
    console.log("Start");
    const rootAddr = mtjs.addr_from_name("root");
    try {
        await asyncSleep(2000);
        // пополнение: mint + transfer каждому отправителю
        async function fundAll() {
            try {
                const rui = await mtjs.get_user_nonce(node, rootAddr, 1.5);
                const fundTx = [{ contract: "root", method: "mint", params: { amount: "1000000000000" } }];
                for (const s of senders)
                    fundTx.push({ contract: "root", method: "transfer", params: { to: s.addr, amount: "100000000000" } });
                const rreq = {
                    tx: fundTx, nonce: String(rui.nonce), value: "1000000000000", gasLimit: 200000,
                    priority: 0, sender: rootAddr, key_id: 0
                };
                mtjs.tx_submit(node, 5, jstr(rreq), root.sk, String(rui.nonce), (o) => console.log("FUND " + jstr(o)));
                console.log("FUND sent nonce=" + rui.nonce);
            }
            catch (e) {
                console.log("fund err: " + String(e));
            }
        }
        await fundAll();
        await asyncSleep(3000);
        // периодическое пополнение, чтобы поток не иссякал
        (async () => { while (true) {
            await asyncSleep(30000);
            await fundAll();
        } })();
        let sent = 0, failed = 0;
        // независимые циклы: каждый со своим nonce, без ожидания финализации
        for (let i = 0; i < senders.length; i++) {
            const me = senders[i];
            const peer = senders[(i + 1) % senders.length];
            (async () => {
                let nonceNum = 0;
                try {
                    const ui = await mtjs.get_user_nonce(node, me.addr, 1.5);
                    nonceNum = Number(ui.nonce);
                }
                catch (e) {
                    console.log("nonce err " + me.name + ": " + String(e));
                }
                while (true) {
                    try {
                        const t = [{
                                contract: "root", method: "transfer",
                                params: { to: peer.addr, amount: "1" }
                            }];
                        const req = {
                            tx: t, nonce: String(nonceNum), value: 1, gasLimit: 20000,
                            priority: 0, sender: me.addr, key_id: 0
                        };
                        mtjs.tx_submit(node, TX_TIMEOUT, jstr(req), me.sk, String(nonceNum), (o) => {
                            if (jstr(o).indexOf("failed") >= 0)
                                failed++;
                        });
                        sent++;
                        nonceNum++;
                        if (sent % 50 === 0)
                            console.log("SENT " + sent + " failed~" + failed);
                    }
                    catch (e) {
                        // nonce мог разъехаться — перечитываем
                        try {
                            const ui = await mtjs.get_user_nonce(node, me.addr, 1.0);
                            nonceNum = Number(ui.nonce);
                        }
                        catch (e2) { }
                    }
                    await asyncSleep(SLEEP_MS);
                }
            })();
        }
        await new Promise(() => { });
    }
    catch (e) {
        console.log("catched: ", e);
    }
})();
