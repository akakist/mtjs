// chk-contract-boundary: API вызова на верхнем уровне (контекста вызова нет).
// Раньше ContractContext читался как ExecContext и роняло процесс ноды (C3c);
// теперь — TypeError "no call context", contract_deploy отклоняет исходник.

var g = getGranule("x");

registerMethod("noop", function (p: any, m: JsiMsg) { });
