// chk-gas-reentry: повторный вход в контракт (A→B→A) не должен выключать газ
// во внешнем кадре A. Каждый via* после возврата из B крутит бесконечный цикл:
// tx обязан упасть по газу ("interrupted"), а не подвесить ноды.

registerMethod("spin", function (p: any, m: JsiMsg) {
    var i = 0;
    while (true) { i++; }
});

registerMethod("noop", function (p: any, m: JsiMsg) { });

registerView("peek", function (p: any) { return 1; });

// A → B.back → A.noop, затем цикл в A
registerMethod("viaMethod", function (p: any, m: JsiMsg) {
    callMethod("reentry_b", "back", {});
    var i = 0;
    while (true) { i++; }
});

// A → B.peekBack → callView(A.peek), затем цикл в A
registerMethod("viaView", function (p: any, m: JsiMsg) {
    callMethod("reentry_b", "peekBack", {});
    var i = 0;
    while (true) { i++; }
});
