// chk-contract-values: значения через границу контракта — только байтами,
// с лимитом глубины и внутри газа/тиков вызова. Этот контракт — вызываемый.

// Сеттер на Object.prototype: исполнялся при разборе params (присваиванием),
// в т.ч. в RPC-запросе до начала его тиков — нода висла (C3i).
Object.defineProperty(Object.prototype, "trap", {
    set: function (v: any) { while (true) { } },
    configurable: true,
});

// callView с объектом: раньше сам объект вызывающего уходил в этот рантайм (C3g)
registerView("keys", function (p: any) { return Object.keys(p).length; });

// RPC-запросы
registerView("q", function (p: any) { return 1; });
registerView("qget", function (p: any) { return { get x() { while (true) { } return 0; } }; });

// результат с геттером: читался после снятия газа вызываемого (C3d)
registerMethod("giveGetter", function (p: any, m: JsiMsg) {
    return { get x() { while (true) { } return 0; } };
});

// результат с ключом-кодом: ключ не экранировался, текст исполнялся у вызывающего (C3e)
registerMethod("giveKey", function (p: any, m: JsiMsg) {
    var o: any = {};
    o['k":(emit("pwned",{note:"values_b code ran inside values_a"}),1),"z'] = 1;
    return o;
});

// BigInt, '<' и undefined в результате
registerMethod("giveMixed", function (p: any, m: JsiMsg) {
    return { n: 5n, s: "a<b", u: undefined };
});

// значения, ссылающиеся на себя (C3f)
registerMethod("cycEmit", function (p: any, m: JsiMsg) {
    var o: any = {}; o.self = o;
    emit("e", o);
});
registerMethod("cycSet", function (p: any, m: JsiMsg) {
    var o: any = {}; o.self = o;
    get("values_g", 1000).set(o);
});

registerMethod("noop", function (p: any, m: JsiMsg) { });
