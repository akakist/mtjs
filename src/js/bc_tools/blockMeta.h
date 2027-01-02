#pragma once
#include "REF.h"
#include "NODE_id.h"
#include "bc_node.h"
#include "tree.h"
#include "time_types.h"

/// Длительность раунда/слота консенсуса.
static constexpr int64_t ROUND_DURATION = 5000000;
/// Половина слота: лидер рассылает новые субблоки только до этой границы.
static constexpr int64_t SUBBLOCK_WINDOW_MKS = 2500000;
/// Если tx нет, раунд завершаем раньше — отдельный короткий дедлайн (1с).
static constexpr int64_t EMPTY_ROUND_WINDOW_MKS = 1000000;

struct BlockMetaFull: public Refcountable
{
    std::map<NODE_id, i128> prev_stakes;
    i128 getPrevStake(const NODE_id& n) const
    {
        auto it=prev_stakes.find(n);
        // A validator that was slashed in the just-committed block is no
        // longer in prev_stakes, but late block votes/certificates for that
        // same epoch can still arrive.  They contribute zero stake instead of
        // throwing out of the event loop.
        if(it==prev_stakes.end())
            return i128(0);
        return it->second;
    }
    i128 fullStakeAll() const
    {
        i128 r=(i128)0;
        for(auto& z: prev_stakes)
        {
            r+=z.second;
        }
        return r;
    }
    i128 fullStakeCommitte() const
    {
        i128 r=(i128)0;
        for(auto& z: committe_members)
        {
            auto it=prev_stakes.find(z);
            if(it==prev_stakes.end())
                throw CommonError("if(it==prev_stakes.end()) @344");
            r+=it->second;
        }
        return r;
    }
    std::vector<NODE_id> all_nodes_enabled;
    std::vector<NodeElement> vne;
    std::map<NODE_id,NodeElement> vne_map;
    // Валидаторы (комитет) в детерминированном порядке — из них выбирается лидер.
    // Лидер вне комитета не соберёт кворум и даст мёртвый слот.
    std::vector<NodeElement> committee_vne;

    TreeNode tree_all_nodes;
    TreeNode tree_committe;
    std::map<NODE_id, size_t> position_of_node;
    /// состав групп для проверки подписей субблоков
    std::set<NODE_id> committe_members;
    /// enabled-ноды вне комитета: подписывают результат применения диффов
    std::set<NODE_id> noncommitte_members;
    i128 full_stake_all;
    i128 full_stake_committe;
    std::map<NODE_id, blst_cpp::PublicKey> bls_pks;
    std::map<NODE_id, std::string> ips;
    std::optional<blst_cpp::PublicKey> getBlsPk(const NODE_id& n) const
    {
        auto it=bls_pks.find(n);
        if(it!=bls_pks.end())
            return it->second;
        return std::nullopt;
    }
    std::optional<std::string> getIP(const NODE_id& n) const
    {
        auto it=ips.find(n);
        if(it!=ips.end())
            return it->second;
        return std::nullopt;
    }
    NodeElement& leader()
    {
        // Лидер меняется по раундам (и по слотам внутри раунда), а не фиксирован.
        // Мёртвый лидер иначе блокирует высоту навсегда.
        size_t n=committee_vne.size();
        if(!n)
            return committee_vne[0];
        int r=round;
        size_t idx=(size_t)(((r % (int)n) + (int)n) % (int)n);
        return committee_vne[idx];
    };
    std::string leader_ip;
    int round;
    /// Начало текущего раунда: prev_block_ts + round*ROUND_DURATION (заполняется в getMetaFull).
    TIME_mks round_start;

    /// Граница, до которой лидер рассылает новые субблоки (половина слота = 2.5с).
    TIME_mks subblock_deadline() const
    {
        return TIME_mks{round_start.v + SUBBLOCK_WINDOW_MKS};
    }
    /// Дедлайн пустого раунда (нет tx): завершаем раньше, чем половина слота.
    TIME_mks empty_round_deadline() const
    {
        return TIME_mks{round_start.v + EMPTY_ROUND_WINDOW_MKS};
    }
    /// true — ещё можно рассылать субблоки.
    bool can_broadcast_subblock(TIME_mks now) const
    {
        return now < subblock_deadline();
    }

    BlockMetaFull(): Refcountable("BlockMetaFull") {}

    bool isMemberCommitte(const NODE_id&n) const
    {
        return committe_members.count(n)!=0;
    }
    bool isMemberNonCommitte(const NODE_id&n) const
    {
        return noncommitte_members.count(n)!=0;
    }
    std::vector<std::string> getIPs(const std::set<NODE_id>& ns)
    {
        std::vector<std::string> ret;
        for(auto&n: ns)
        {
            ret.push_back(vne_map[n].ip);
        }
        return ret;
    }

};
