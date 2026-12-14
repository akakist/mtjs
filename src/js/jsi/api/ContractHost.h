#pragma once
#include "REF.h"
#include <optional>
#include <string>
#include "GranuleIO.h"
#include "ContractSourceIO.h"
#include "ContractContext.h"

struct ContractHost : public Refcountable {
    REF_getter<GranuleIO> granules;
    REF_getter<ContractSourceIO> source;

    std::map<CONTRACT_id, REF_getter<ContractContext>> contract_cache;

    ContractHost() : Refcountable("ContractHost") {}
    virtual ~ContractHost() = default;

    // ---- загрузка/получение контрактов (методы) ----
    REF_getter<ContractContext> load_contract(Cellable* root, const CONTRACT_id& name);
    REF_getter<ContractContext> get_contract(Cellable* root,const CONTRACT_id& name);
    // Собрать контекст из исходника (API, запрет глобалов, верхний уровень под
    // бюджетом MTJS_LOAD_MAX_TICKS), без кеша. Ошибка — nullptr и текст в err.
    REF_getter<ContractContext> build_context(const CONTRACT_id& name, const std::string& src, std::string& err);
    // Проверка исходника при deploy/update: загрузится ли он (тот же путь, что load_contract).
    std::optional<std::string> check_source(const CONTRACT_id& name, const std::string& src);

    void clear()
    {
        for(auto& z: contract_cache)
        z.second->clear();
    }

    // ---- фабрики ----
};

