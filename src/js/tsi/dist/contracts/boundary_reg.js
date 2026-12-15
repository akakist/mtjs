"use strict";
// chk-contract-boundary: register* разрешены только на верхнем уровне.
// Вызов внутри метода раньше писал в TxContext как в ContractContext (C3c);
// теперь — TypeError "only at top level", tx падает, нода живёт.
registerMethod("reg", function (p, m) {
    registerMethod("late", function (p2, m2) { });
});
registerMethod("regView", function (p, m) {
    registerView("lateView", function (p2) { return 1; });
});
registerMethod("noop", function (p, m) { });
