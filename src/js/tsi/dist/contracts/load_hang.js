"use strict";
// chk-gas-reentry: код верхнего уровня, который не завершается.
// contract_deploy обязан отклонить такой исходник ("does not load").
function forever() {
    var i = 0;
    while (true) {
        i++;
    }
}
forever();
registerMethod("x", function (p, m) { });
