// chk-gas-reentry: код верхнего уровня, который не завершается.
// contract_deploy обязан отклонить такой исходник ("does not load").

function forever(): void {
    var i = 0;
    while (true) { i++; }
}
forever();

registerMethod("x", function (p: any, m: JsiMsg) { });
