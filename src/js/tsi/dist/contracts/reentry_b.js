"use strict";
// chk-gas-reentry: B возвращает управление в A (метод или вью).
registerMethod("back", function (p, m) {
    callMethod("reentry_a", "noop", {});
});
registerMethod("peekBack", function (p, m) {
    callView("reentry_a", "peek", {}, 5);
});
