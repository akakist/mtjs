#include "quickjs_i.h"
#include <iostream>
#include "ContractHost.h"
#include "ContractContext.h"
#include "convert.h"
#include "contract_api.h"
#include "contract_constants.h"

namespace {
    // Бюджет тиков для кода верхнего уровня (см. MTJS_LOAD_MAX_TICKS).
    struct LoadInterrupt { int64_t ticks_left = MTJS_LOAD_MAX_TICKS; };
    int load_interrupt_handler(JSIRuntime*, void* opaque) {
        LoadInterrupt* li = (LoadInterrupt*)opaque;
        return --li->ticks_left <= 0 ? 1 : 0;
    }
}

namespace {
    // Текст текущего исключения контекста (исключение снимается).
    std::string take_exception(JSIContext* ctx) {
        JSIValue exc = JSI_GetException(ctx);
        const char* s = JSI_ToCString(ctx, exc);
        std::string r = s ? s : "(no message)";
        if (s) JSI_FreeCString(ctx, s);
        JSI_FreeValue(ctx, exc);
        return r;
    }
}

REF_getter<ContractContext> ContractHost::build_context(const CONTRACT_id& name, const std::string& src,
                                                        std::string& err) {
    REF_getter<ContractContext> cc = new ContractContext();
    cc->name = name;
    // cc->root = root;

    if (!cc->create__()) {
        err = "cannot create context";
        return nullptr;
    }

    register_api(cc->ctx);

    JSIValue global = JSI_GetGlobalObject(cc->ctx);
    const char* banned[] = {
        "Math","Date","RegExp","JSON","Proxy","Promise","Map","Set",
        "WeakRef","FinalizationRegistry","Atomics","SharedArrayBuffer"
    };
    for (auto b : banned) delete_prop_str(cc->ctx, global, b);
    JSI_FreeValue(cc->ctx, global);

    JSIValue compiled = JSI_Eval(cc->ctx, src.data(), src.size(), name.container.c_str(),
        JSI_EVAL_FLAG_STRICT | JSI_EVAL_TYPE_GLOBAL | JSI_EVAL_FLAG_COMPILE_ONLY);
    if (JSI_IsException(compiled)) { err = take_exception(cc->ctx); return nullptr; }

    // Код верхнего уровня — под бюджетом тиков: иначе while(true){} в теле
    // контракта подвешивает каждую ноду, которая его загружает. Рантайм свежий,
    // прежнего обработчика нет — после eval просто снимаем свой.
    LoadInterrupt li;
    JSI_SetInterruptHandler(cc->rt, load_interrupt_handler, &li);
    JSIValue result = JSI_EvalFunction(cc->ctx, compiled);
    JSI_SetInterruptHandler(cc->rt, nullptr, nullptr);
    if (JSI_IsException(result)) {
        JSI_FreeValue(cc->ctx, result);
        err = take_exception(cc->ctx);
        return nullptr;
    }
    JSI_FreeValue(cc->ctx, result);
    return cc;
}

REF_getter<ContractContext> ContractHost::load_contract(Cellable* root, const CONTRACT_id& name) {
    auto it = contract_cache.find(name);
    if (it != contract_cache.end()) return it->second;

    std::string src;
    if (!source->load(root, name, src)) {
        return nullptr;
    }

    std::string err;
    REF_getter<ContractContext> cc = build_context(name, src, err);
    if (!cc.valid()) {
        std::cerr << "cannot load contract " << name.container << ": " << err << std::endl;
        return nullptr;
    }

    contract_cache[name] = cc;
    return cc;
}

std::optional<std::string> ContractHost::check_source(const CONTRACT_id& name, const std::string& src) {
    std::string err;
    REF_getter<ContractContext> cc = build_context(name, src, err);
    if (!cc.valid()) return "contract source does not load: " + err;
    return std::nullopt;
}

REF_getter<ContractContext> ContractHost::get_contract(Cellable* root, const CONTRACT_id& name) {
    auto it = contract_cache.find(name);
    if (it != contract_cache.end()) return it->second;
    return load_contract(root, name);
}



