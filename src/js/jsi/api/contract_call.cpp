#include "quickjs_i.h"
#include "jsi_pack.h"
#include "ContractContext.h"
#include "CallContext.h"
#include "CallFrame.h"
#include "CallStack.h"
#include "ContractHost.h"
#include "contract_constants.h"
#include "commonError.h"
#include "convert.h"
#include "jsiValueGuard.h"
#include "contract_api.h"
#include "t_params.h"
#include "FeesSnapshot.h"

JSIValue build_msg_object(JSIContext* ctx, const jsiMsg& /*m*/) ;

#include "contract_constants.h"

namespace {
    // Ставит обработчик прерываний на время вызова и на ЛЮБОМ выходе (return,
    // исключение) возвращает ПРЕДЫДУЩИЙ. Обнулять нельзя: при повторном входе в
    // контракт (A→B→A, или B→callView(A)) внешний кадр A остался бы без газа.
    // Объявлять после call_ctx/vi: разрушается раньше них, висячий opaque не остаётся.
    struct InterruptScope {
        JSIRuntime* rt;
        JSIInterruptHandler* prev_cb = nullptr;
        void* prev_opaque = nullptr;
        InterruptScope(JSIRuntime* r, JSIInterruptHandler* cb, void* opaque) : rt(r) {
            JSI_GetInterruptHandler(rt, &prev_cb, &prev_opaque);
            JSI_SetInterruptHandler(rt, cb, opaque);
        }
        ~InterruptScope() { JSI_SetInterruptHandler(rt, prev_cb, prev_opaque); }
        InterruptScope(const InterruptScope&) = delete;
        InterruptScope& operator=(const InterruptScope&) = delete;
    };

    struct ViewInterrupt {
        IMsgSource* gas = nullptr;                  // txView: газ из values
        int64_t ticks_left = MTJS_VIEW_MAX_TICKS;   // без газа (query/reader): локальный лимит
        int64_t per_tick = 1;                       // газ за один tick
    };

    int view_interrupt_handler(JSIRuntime* rt, void* opaque) {
        (void)rt;
        ViewInterrupt* vi = (ViewInterrupt*)opaque;
        if (!vi) return 0;
        if (vi->gas) {
            vi->gas->consume_gas(vi->per_tick);
            if (vi->gas->get_gasUsed() > vi->gas->get_gasLimit()) return 1;   // газ кончился
            return 0;
        }
        if (--vi->ticks_left <= 0) return 1;        // локальный лимит исчерпан
        return 0;
    }

    // Кадр вызова: ставит opaque контекста на время вызова, на ЛЮБОМ выходе
    // возвращает прежний и снимает кадр со стека вызовов. Разбор params и
    // упаковка результата идут внутри кадра (с его газом/тиками и opaque).
    // Объявлять после call_ctx: разрушается раньше него, висячий opaque не остаётся.
    struct CallScope {
        JSIContext* ctx;
        CallStack* cs;
        void* saved;
        CallScope(JSIContext* c, void* opaque, CallStack* s)
            : ctx(c), cs(s), saved(JSI_GetContextOpaque(c)) {
            JSI_SetContextOpaque(ctx, opaque);
        }
        ~CallScope() {
            JSI_SetContextOpaque(ctx, saved);
            cs->call_stack.pop_back();
        }
        CallScope(const CallScope&) = delete;
        CallScope& operator=(const CallScope&) = delete;
    };

    // params: байты -> значение в своём контексте. false -> исключение в ctx.
    bool unpack_params(JSIContext* ctx, const std::string& name,
                       const std::string& packed, JSIValue* out) {
        try { *out = unpack_jsi(ctx, packed); }
        catch (const std::bad_alloc&) { JSI_ThrowOutOfMemory(ctx); return false; }
        catch (const std::exception& e) {
            JSI_ThrowTypeError(ctx, "%s: params: %s", name.c_str(), e.what());
            return false;
        }
        return !JSI_IsException(*out);
    }

    // Результат вызова -> байты, пока стоят газ/тики и opaque вызова: геттеры
    // результата исполняются как код вызываемого контракта и под его лимитом.
    // Забирает r. out == nullptr -> результат не нужен (tx верхнего уровня).
    // false -> исключение в ctx (если упал геттер — его исключение, напр. по газу).
    bool pack_result(JSIContext* ctx, const std::string& name, JSIValue r, std::string* out) {
        JSIValueGuard g(ctx, r);
        if (JSI_IsException(r)) return false;
        if (!out) return true;
        try { *out = pack_jsi(ctx, r); }
        catch (const std::bad_alloc&) { JSI_ThrowOutOfMemory(ctx); return false; }
        catch (const std::exception& e) {
            if (!JSI_HasException(ctx))
                JSI_ThrowTypeError(ctx, "%s: result: %s", name.c_str(), e.what());
            return false;
        }
        return true;
    }
}

// ============================================================
// method: msg есть, газ есть, roll есть
// false -> исключение выставлено в ctx этого контракта
// ============================================================
bool ContractContext::call_method(Cellable* root,const std::string& method_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             IMsgSource* msg_source,
                             CallStack* call_stack,
                              ContractHost* host, Rollback* roll,
                             const CONTRACT_id& caller, FeesSnapshot* fees,
                             std::set<REF_getter<data_base>> * deleted_granules, TIME_mks block_timestamp)
{
    MUTEX_INSPECTOR;
    if (call_stack->call_stack.size() >= (size_t)MAX_CALL_DEPTH) {
        JSI_ThrowTypeError(ctx, "call stack too deep (%zu >= %d)", call_stack->call_stack.size(), MAX_CALL_DEPTH);
        return false;
    }

    auto it = methods.find(method_name);
    if (it == methods.end()) {
        JSI_ThrowTypeError(ctx, "method not found: %s", method_name.c_str());
        return false;
    }
    JSIValueConst fn = it->second.get();

    REF_getter<TxContext> call_ctx = new TxContext(block_timestamp);
    call_ctx->contract = this;
    call_ctx->msg_source = msg_source;
    call_ctx->call_stack = call_stack;
    call_ctx->host = host;
    call_ctx->roll = roll;
    call_ctx->caller = caller;
    call_ctx->fees = fees;
    call_ctx->deleted_granules = deleted_granules;
    call_ctx->root = root;

    REF_getter<CallFrame> frame = new CallFrame;
    frame->contract = this;
    frame->method = method_name;
    frame->mode = CallFrame::Mode::Method;
    call_stack->call_stack.push_back(frame);
    CallScope scope(ctx, call_ctx.get(), call_stack);
    void* saved = scope.saved;
    // interrupt handler: прерывание JS по газу (каждые GAS_STEP инструкций)
    InterruptScope irq(rt, interrupt_handler, call_ctx.get());
    JSI_UpdateStackTop(rt);

    JSIValue params_js;
    if (!unpack_params(ctx, method_name, params_packed, &params_js)) return false;
    JSIValueGuard params_g(ctx, params_js);

    jsiMsg m;
    JSIValueGuard msg_g(ctx, build_msg_object(ctx, m));
    JSIValue argv[2] = { params_js, msg_g.get() };

    JSIValue r;
    {
        MUTEX_INSPECTOR;
        r = JSI_Call(ctx, fn, JSI_UNDEFINED, 2, argv);
    }
    if (!pack_result(ctx, method_name, r, result_packed)) return false;

    if (saved) {
        MUTEX_INSPECTOR;
        // родитель метода — всегда tx (callMethod разрешён только из tx,
        // внешний вызов ставит свой TxContext); иначе emits ушли бы не туда
        auto* pe = (ExecContext*)saved;
        if (pe->mode != ExecContext::Mode::Tx)
            throw CommonError("@#888 call_method: parent call context is not a tx");
        auto* parent = static_cast<TxContext*>(pe);
        parent->emits.insert(parent->emits.end(), call_ctx->emits.begin(), call_ctx->emits.end());
    }

    return true;
}

// ============================================================
// query: reader-only, без газа, now сэмплируется на входе и наследуется вложенными
// ============================================================
bool ContractContext::call_query(Cellable* root, const std::string& query_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             CallStack* call_stack,
                             ContractHost* host,
                             TIME_mks now,
                             TIME_mks block_timestamp)
{
    MUTEX_INSPECTOR;
    if (call_stack->call_stack.size() >= (size_t)MAX_CALL_DEPTH) {
        JSI_ThrowTypeError(ctx, "call stack too deep (%zu >= %d)", call_stack->call_stack.size(), MAX_CALL_DEPTH);
        return false;
    }

    auto it = queries.find(query_name);
    if (it == queries.end()) {
        JSI_ThrowTypeError(ctx, "query not found: %s", query_name.c_str());
        return false;
    }
    JSIValueConst fn = it->second.get();

    REF_getter<QueryContext> call_ctx = new QueryContext(now, block_timestamp);
    call_ctx->contract = this;
    call_ctx->msg_source = nullptr;              // в query нет msg
    call_ctx->call_stack = call_stack;
    call_ctx->host = host;
    call_ctx->root = root;

    ViewInterrupt vi;                           // газа нет -> работает tik-бюджет
    vi.gas = nullptr;

    REF_getter<CallFrame> frame = new CallFrame;
    frame->contract = this;
    frame->method = query_name;
    frame->mode = CallFrame::Mode::Query;
    call_stack->call_stack.push_back(frame);
    CallScope scope(ctx, call_ctx.get(), call_stack);
    InterruptScope irq(rt, view_interrupt_handler, &vi);
    JSI_UpdateStackTop(rt);

    JSIValue params_js;
    if (!unpack_params(ctx, query_name, params_packed, &params_js)) return false;
    JSIValueGuard params_g(ctx, params_js);

    JSIValue r = JSI_Call(ctx, fn, JSI_UNDEFINED, 1, &params_js);
    return pack_result(ctx, query_name, r, result_packed);
}

// ============================================================
// view: msg родителя, газ из values, roll НЕТ (read-only)
// ============================================================
bool ContractContext::call_view(Cellable* root,const std::string& view_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             IMsgSource* msg_source,
                             CallStack* call_stack,
                             ContractHost* host,
                             int64_t timeout_sec,
                             TIME_mks block_timestamp)
{
    MUTEX_INSPECTOR;
    if (call_stack->call_stack.size() >= (size_t)MAX_CALL_DEPTH) {
        JSI_ThrowTypeError(ctx, "call stack too deep (%zu >= %d)",
                           call_stack->call_stack.size(), MAX_CALL_DEPTH);
        return false;
    }

    auto it = views.find(view_name);
    if (it == views.end()) {
        JSI_ThrowTypeError(ctx, "view not found: %s", view_name.c_str());
        return false;
    }
    JSIValueConst fn = it->second.get();

    // клэмп timeout_sec (0..MAX_VIEW_TIMEOUT_SEC)
    if (timeout_sec <= 0) timeout_sec = 5;
    if (timeout_sec > MAX_VIEW_TIMEOUT_SEC) timeout_sec = MAX_VIEW_TIMEOUT_SEC;

    REF_getter<TxViewContext> call_ctx = new TxViewContext(block_timestamp);
    call_ctx->contract = this;
    call_ctx->msg_source = msg_source;       // msg родителя: те же поля, что в методе
    call_ctx->call_stack = call_stack;
    call_ctx->host = host;
    call_ctx->caller = CONTRACT_id{};        // view не читает caller
    call_ctx->root = root;

    ViewInterrupt vi;
    vi.gas = call_ctx->msg_source;                // тот же источник, что у метода: газ из values
    (void)timeout_sec;                           // legacy: лимит теперь по газу

    REF_getter<CallFrame> frame = new CallFrame;
    frame->contract = this;
    frame->method = view_name;
    frame->mode = CallFrame::Mode::View;
    call_stack->call_stack.push_back(frame);
    CallScope scope(ctx, call_ctx.get(), call_stack);
    InterruptScope irq(rt, view_interrupt_handler, &vi);   // ← лимит по газу
    JSI_UpdateStackTop(rt);

    JSIValue params_js;
    if (!unpack_params(ctx, view_name, params_packed, &params_js)) return false;
    JSIValueGuard params_g(ctx, params_js);

    // один аргумент: params (msg НЕ передаётся); view не эмитит
    JSIValue r = JSI_Call(ctx, fn, JSI_UNDEFINED, 1, &params_js);
    return pack_result(ctx, view_name, r, result_packed);
}
