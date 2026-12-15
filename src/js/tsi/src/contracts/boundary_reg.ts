// chk-contract-boundary: register* разрешены только на верхнем уровне.
// Вызов внутри метода раньше писал в TxContext как в ContractContext (C3c);
// теперь — TypeError "only at top level", tx падает, нода живёт.

registerMethod("reg", function (p: any, m: JsiMsg) {
    registerMethod("late", function (p2: any, m2: JsiMsg) { });
});

registerMethod("regView", function (p: any, m: JsiMsg) {
    registerView("lateView", function (p2: any) { return 1; });
});

registerMethod("noop", function (p: any, m: JsiMsg) { });
