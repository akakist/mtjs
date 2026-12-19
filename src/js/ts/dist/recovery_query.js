#!/usr/local/bin/mtjs
import * as std from "std";

// NODE_NAME=n3          -> print only that node's block_height
// NODE_NAMES=n0,n1,...  -> print "<name> <height>" for every reachable node
const single = std.getenv("NODE_NAME") || "";
const list = std.getenv("NODE_NAMES") || "";

try {
    const raw = await mtjs.fs.readFile("genesis.json");
    const g = JSON.parse(raw);
    const nodes = g.nodes || [];
    const names = single ? [single] : list.split(",").filter((x) => x.trim());
    if (names.length === 0) {
        console.error("neither NODE_NAME nor NODE_NAMES is set");
        std.exit(2);
    }
    let printed = 0;
    for (const name of names) {
        const node = nodes.find((x) => x.name === name);
        if (!node || !node.ip) {
            if (single) console.error("no genesis node " + name);
            continue;
        }
        try {
            const s = await mtjs.get_state(node.ip, 3);
            if (single) console.log(s.block_height);
            else console.log(name + " " + s.block_height);
            printed++;
        } catch (e) {
            if (single) console.error(String(e));
        }
    }
    if (single && printed === 0) std.exit(1);
    if (!single && printed === 0) std.exit(1);
    std.exit(0);
} catch (e) {
    console.error(String(e));
    std.exit(1);
}
