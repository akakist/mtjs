"use strict";
// chk-contract-values: вызывающий контракт (см. values_b).
registerMethod("getter", function (p, m) {
    callMethod("values_b", "giveGetter", {});
});
registerMethod("inject", function (p, m) {
    var r = callMethod("values_b", "giveKey", {});
    emit("keys", Object.keys(r).length);
});
registerMethod("mixed", function (p, m) {
    var r = callMethod("values_b", "giveMixed", {});
    emit("got", { n: r.n, nType: typeof r.n, s: r.s, uNull: r.u === null });
});
// объект со своими ключами (атомы этого рантайма) -> view другого контракта
registerMethod("viewObj", function (p, m) {
    var o = {};
    for (var i = 0; i < 3000; i++)
        o["key_" + i] = i;
    emit("keys", callView("values_b", "keys", o, 5));
});
// params, ссылающиеся на себя
registerMethod("cycParams", function (p, m) {
    var o = {};
    o.self = o;
    callMethod("values_b", "noop", o);
});
