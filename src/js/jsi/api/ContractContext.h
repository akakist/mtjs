#pragma once
#include "REF.h"
#include "quickjs_i.h"
#include <map>
#include <string>
#include "contract_constants.h"
#include "jsiValueGuard.h"
#include "jsiMsg.h"
#include "CONTRACT_id.h"
#include "IMsgSource.h"
#include "Rollback.h"
#include "FeesSnapshot.h"
#include "db_to_save.h"
#include "cellable.h"
struct CallStack;
struct ContractHost;

struct ContractContext : public Refcountable {
    JSIRuntime* rt = nullptr;
    JSIContext* ctx = nullptr;
    CONTRACT_id name;
    std::map<std::string, JSIValueGuard> methods;
    std::map<std::string, JSIValueGuard> views;
    std::map<std::string, JSIValueGuard> queries;   // reader-only: видят now, не видят msg

    ContractContext() : Refcountable("ContractContext") {}
    ContractContext(const ContractContext&) = delete;
    ContractContext& operator=(const ContractContext&) = delete;
    // REF_getter<Cellable> root;

    void clear()
    {
        // root=nullptr;
    }
    ~ContractContext() {
        methods.clear(); views.clear(); queries.clear();
        if (ctx) { JSI_FreeContext(ctx); ctx = nullptr; }
        if (rt) { JSI_FreeRuntime(rt); rt = nullptr; }
    }

    bool create__() {
        rt = JSI_NewRuntime();
        if (!rt) return false;
        JSI_SetMemoryLimit(rt, 64 * 1024 * 1024);
        JSI_SetMaxStackSize(rt, MAX_CONTRACT_STACK);
        ctx = JSI_NewContext(rt);
        if (!ctx) { JSI_FreeRuntime(rt); rt = nullptr; return false; }
        // ContractContext — в опаке РАНТАЙМА (у контракта свой рантайм, 1:1).
        // Опак КОНТЕКСТА — только ExecContext* текущего вызова, иначе nullptr
        // (загрузка, простой). Раньше там лежал и ContractContext*, и ExecContext*,
        // а API приводило void* вслепую: register* внутри метода писал в TxContext,
        // getGranule на верхнем уровне читал ContractContext как ExecContext.
        // (Опак рантайма занимают и std-обработчики qjsi, jsi_std_init_handlers —
        // для рантаймов контрактов их не включать.)
        JSI_SetRuntimeOpaque(rt, this);
        JSI_SetContextOpaque(ctx, nullptr);
        return true;
    }

    // Значения через границу контракта — только байтами (pack_jsi): params
    // разбираются, а результат упаковывается внутри вызова, под его газом/тиками.
    // result_packed == nullptr -> результат не нужен.
    // false -> исключение выставлено в ctx этого контракта.

    // method: msg есть, газ есть, roll есть
    bool call_method(Cellable* root, const std::string& method_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             IMsgSource* msg_source,
                             CallStack* call_stack,
                              ContractHost* host, Rollback* roll,
                             const CONTRACT_id& caller, FeesSnapshot* fees,
                             std::set<REF_getter<data_base>> * deleted_granule, TIME_mks block_timestamp);

    // view: msg родителя, газ из values, roll НЕТ (read-only)
    bool call_view(Cellable* root,const std::string& view_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             IMsgSource* msg_source,
                             CallStack* call_stack,
                              ContractHost* host,
                             int64_t timeout_sec = 5,
                             TIME_mks block_timestamp = TIME_mks{});
    // query: reader-only, без газа, now сэмплируется на входе
    bool call_query(Cellable* root, const std::string& query_name,
                             const std::string& params_packed,
                             std::string* result_packed,
                             CallStack* call_stack,
                              ContractHost* host,
                             TIME_mks now,
                             TIME_mks block_timestamp);
};


