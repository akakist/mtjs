// chk-gas-reentry: B возвращает управление в A (метод или вью).

registerMethod("back", function (p: any, m: JsiMsg) {
    callMethod("reentry_a", "noop", {});
});

registerMethod("peekBack", function (p: any, m: JsiMsg) {
    callView("reentry_a", "peek", {}, 5);
});
