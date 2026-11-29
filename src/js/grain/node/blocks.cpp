#include "NODE_id.h"
#include "REF.h"
#include "blst_cp.h"
#include "blake2bHasher.h"
#include "IUtils.h"
#include "commonError.h"
#include "corelib/mutexInspector.h"
#include "Event/bcEvent.h"
#include <string>
#include <time.h>
#include "md_BlockDBStore.h"
#include "md_ValidateBlockRSP.h"
#include "ioBuffer.h"
#include "nodeService.h"
#include "blocks.h"
#include "route_t.h"
#include "s_ed.h"
#include "t_params.h"
#include "tools_mt.h"
#include "QUORUM.h"
#include "cells.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"
#include <vector>
#include <set>

namespace
{
/// стейк ноды из меты; false — ноды нет в enabled-составе
bool subblock_take_stake(const REF_getter<BlockMetaFull>& mf, const NODE_id& n, i128& stake)
{
    auto it=mf->prev_stakes.find(n);
    if(it==mf->prev_stakes.end())
        return false;
    stake=it->second;
    return true;
}
}


void Node::Service::apply_slash(const REF_getter< MsgData::Slash>&s , const route_t& route, int round, int subblock)
{
    MUTEX_INSPECTOR;
    if(!s.valid() || s->nodes.empty())
        return;

    auto mf=getMetaFull();
    if(!mf.valid())
        throw CommonError("apply_slash: no meta");

    auto& bt=l_blocks[prev_root_hash_Z()];
    if(!bt.block_status.valid() || !bt.block_status->hb.valid())
        throw CommonError("apply_slash: no block_status/hb");
    const TIME_mks ts=bt.block_status->hb->block_timestamp;

    // ноды не удаляем: только полное сжигание стейка
    auto st=cells::getStateNoCreate(root.get(), db_state.get(), nullptr, ts);
    if(!st.valid())
        throw CommonError("apply_slash: no bc_state");

    // ── субблок раунда (нужен offer_hash для BlockInfo) ──────────────────
    auto rit=bt.block_status->rounds.find(round);
    if(rit==bt.block_status->rounds.end() || subblock<0 || subblock>=(int)rit->second->subblocks.size())
        throw CommonError("apply_slash: round=%d subblock=%d not found", round, subblock);
    auto& sb=rit->second->subblocks[subblock];

    // Базовый аттач не нужен: слэш — самостоятельный переход состояния,
    // его att_data_hash сам по себе участвует в сравнении BlockInfo при консенсусе.
    // Не копируем: слэш — отдельный переход состояния, значит отдельный att_data
    // (каждая новая стадия субблока приносит свой аттач в отчёт).
    // В нём только эмиты слэша и его диффы — дельта от accept-состояния.
    REF_getter<MsgData::attachment_data> att=new MsgData::attachment_data();

    // ячейки, которые меняет слэш: их новые буферы пойдут в диффы аттача
    std::set<std::string> touched;

    for(auto& n: s->nodes)
    {
        auto node=cells::getNodeNoCreate(root.get(), db_state.get(), n, nullptr, ts);
        if(!node.valid())
        {
            logNode("apply_slash: node %s not found", n.container.c_str());
            continue;
        }

        // стейкеры: снять привязку к слэшнутой ноде и обновить активность адреса
        for(auto& z: node->getStakes())
        {
            auto u=cells::getAddressStateNoCreate(root.get(), db_state.get(), z.first, nullptr, ts);
            if(u.valid())
            {
                u->staked_in.erase(n);
                touched.insert(u->getDbId());
                auto act=cells::getActivityNoCreate(root.get(), db_state.get(), u->getDbId(), nullptr, ts);
                if(act.valid())
                {
                    act->update_time(ts, nullptr);
                    touched.insert(act->getDbId());
                }
            }
        }

        const i128 burned=node->burn_all_stake();
        st->total_stake-=burned;
        st->total_supply-=burned;
        touched.insert(node->getDbId());
        touched.insert(st->getDbId());

        // эмит слэша — тот же формат, что и остальные блочные эмиты
        att->blockRoot.emits.push_back({"slash",
            EmitObj().s("node", n.container).s("burned", burned.str()).pack()});

        logNode("apply_slash: %s сжёг %s (нода остаётся)", n.container.c_str(), burned.str().c_str());
    }

    // ── свертка состояния после слэша ───────────────────────────────────
    // Пишем сразу в блоковый батч (как и в apply_diffs): внутренние узлы меркла
    // и корень обязаны попасть туда же, иначе после рестарта дерево разъедется.
    const THASH_id new_root=proceed_merkle_on_transaction_pool_hashers(root,db_to_save_Z);

    // диффы слэша — только затронутые им ячейки (ключ = dbid = ключ листа)
    for(auto& k: touched)
    {
        auto it=db_to_save_Z.cells.find(k);
        if(it!=db_to_save_Z.cells.end())
            att->diffs[k]=it->second;
    }

    const THASH_id new_att_hash=att->getHash();
    data_cache_add(new_att_hash,att.get());

    REF_getter<MsgData::BlockInfo> blockInfo=
        new MsgData::BlockInfo(new_root,new_att_hash,sb->offer_hash,bt.block_status->hb);

    REF_getter<MsgData::ValidateBlockRSP> rsp=new MsgData::ValidateBlockRSP();
    rsp->blockInfo=blockInfo;
    rsp->node_validator=this_node_name;
    rsp->round=round;
    rsp->subblock=subblock;
    rsp->slash=true;          // голос за состояние ПОСЛЕ слэша
    rsp->sign(my_sk_bls);

    // результат — в кеш, чтобы повторный разбор статуса не слэшил дважды
    data_cache_add(blake2b_hash(sb->offer_hash.container+"slash_result"),rsp.get());

    logNode("apply_slash: root=%s att=%s nodes=%zu — подписан slash-голос",
            new_root.str().c_str(), new_att_hash.str().c_str(), s->nodes.size());
    pass_NodeMsgRSP(rsp.get(),route);
}

void Node::Service::subblock_process(int round, int subblock, const route_t& route, const REF_getter<MsgData::SubBlock>& b,
                               const REF_getter<MsgData::HeartBeatREQ>& hb,
                               const REF_getter<BlockMetaFull>& mf)
{
    bool signed_by_me=false;
    bool is_in_committe_me=mf->isMemberCommitte(this_node_name);
    for(auto& ih: b->accepted)
    {
        const THASH_id& h=ih.first;
        auto acc=ih.second;
        if(ih.second->node_validators.count(this_node_name))
            signed_by_me=true;
    }
    if(is_in_committe_me && !signed_by_me)
    {
        // auto oh=b->offer_hash
        async_dl({b->offer_hash},{mf->leader_ip},[this,b, route,round,subblock](bool ok){

            process_offer( b->offer_hash,b, route,round, subblock);

        });
        return;
    }
    
    i128 maxstake=i128(0);
    THASH_id winner;
    for(auto& s:b->accepted)
    {
        i128 stake=i128(0);
        for(auto &z: s.second->node_validators)
        {
            if(mf->isMemberCommitte(z))
                stake+=mf->getPrevStake(z);
        }
        if(stake>maxstake)
        {
            maxstake=stake;
            winner=s.first;
        }
    }

    /// проверка на слеш.
    std::set<NODE_id> slashed;
    if((maxstake*100)/mf->full_stake_committe < QUORUM)
    {
        // проверка на слеш и возврат
        std::map<NODE_id,int> cnt;
        for(auto &z: b->accepted)
        {
            for(auto& x: z.second->node_validators)
            {
                cnt[x]++;
            }
        }
        for(auto& z:cnt)
        {
            if(z.second>1)
            {
                slashed.insert(z.first);
            }
        }
        /// после каждого прохода увеличаем кол-во слешнутых нод, если такие появляются
        if(slashed.size())
        {
            REF_getter<MsgData::Slash> s=new MsgData::Slash;
            s->nodes=slashed;
            data_cache_add(blake2b_hash(b->offer_hash.container+"slash"),s.get());
        }
        // return;
    }
    /// consensus committe stage - stake>
    
    auto &ba=b->accepted[winner];
    if(!ba->node_validators.count(this_node_name))
    {
        async_dl({ba->blockInfo->att_data_hash},{mf->leader_ip},[this,ba, route,round,subblock](bool ok){

            apply_diffs(ba->blockInfo->att_data_hash, route,round, subblock);

        });
        return;

    }
    if((maxstake*100)/mf->full_stake_all > QUORUM)
    {
        auto sl=data_cache_get(blake2b_hash(b->offer_hash.container+"slash"));
        if(sl.valid())
        {

        }
    }

    // i128 stake;
    // for(auto& z:b->accepted[winner]->node_validators)
    // {
    //     stake+=mf->getPrevStake(n);
    // }

    
    if(b->att_data_hash.container.size())
    {

    }

    //// дальше идет стадия проверки всех хешей.

    // ── финализация раунда ──────────────────────────────────────────────
    // Условия: цепочка закрыта лидером (last на последнем субблоке) и ВСЕ
    // субблоки раунда собрали кворумы. Только тогда есть что флушить.
    auto& bt=l_blocks[prev_root_hash_Z()];
    auto rit=bt.block_status->rounds.find(round);
    if(rit==bt.block_status->rounds.end())
        throw CommonError("subblock_process: round=%d not found", round);
    auto& rd=rit->second;
    if(rd->subblocks.empty() || !rd->subblocks.back()->last)
        return;     // цепочка ещё открыта — ждём

    std::vector<REF_getter<MsgData::attachment_data>> atts;
    auto collect=[&](const THASH_id& h)
    {
        auto d=data_cache_get(h);
        auto* a=dynamic_cast<MsgData::attachment_data*>(d.get());
        if(!a)
            throw CommonError("subblock_process: att_data %s not in cache", h.str().c_str());
        atts.push_back(a);
    };
    auto slash_winner=[&](const REF_getter<MsgData::SubBlock>& sb)->THASH_id
    {
        i128 mx=i128(0);
        THASH_id w;
        for(auto& z: sb->slash)
        {
            i128 st=i128(0);
            for(auto& v: z.second->node_validators) st+=mf->getPrevStake(v);
            if(st>mx) { mx=st; w=z.first; }
        }
        return w;
    };

    // максимальный стейк по варианту: комитет и вся сеть
    auto winner_and_stake=[&](const REF_getter<MsgData::SubBlock>& sb,
                              i128& max_c, i128& max_a)->THASH_id
    {
        max_c=i128(0);
        max_a=i128(0);
        THASH_id w;
        for(auto& z: sb->accepted)
        {
            i128 c=i128(0), a=i128(0);
            for(auto& v: z.second->node_validators)
            {
                i128 st=mf->getPrevStake(v);
                a+=st;
                if(mf->isMemberCommitte(v)) c+=st;
            }
            if(c>max_c) { max_c=c; max_a=a; w=z.first; }
        }
        return w;
    };

    for(size_t i=0;i<rd->subblocks.size();i++)
    {
        // подписи уже проверены до входа в subblock_process;
        // здесь только консенсус: подсчёт кворума и сбор аттачей
        auto& sb=rd->subblocks[i];
        i128 sk_c=i128(0), sk_a=i128(0);
        THASH_id w=winner_and_stake(sb,sk_c,sk_a);
        if((sk_c*100)/mf->full_stake_committe < QUORUM
           || (sk_a*100)/mf->full_stake_all < QUORUM)
        {
            logNode("subblock_process: subblock %zu offer=%s: не собран (комитет=%s сеть=%s) — ждём",
                    i,sb->offer_hash.str().c_str(),
                    ((sk_c*100)/mf->full_stake_committe).str().c_str(),
                    ((sk_a*100)/mf->full_stake_all).str().c_str());
            return;
        }
        // стадия accept
        collect(sb->accepted[w]->blockInfo->att_data_hash);
        // стадия slash (если была)
        if(!sb->slash.empty())
            collect(sb->slash[slash_winner(sb)]->blockInfo->att_data_hash);
    }

    finalize_round(round,route,atts);
}
bool Node::Service::verify_subblock_sigs(int round, int subblock, const route_t& route, const REF_getter<MsgData::SubBlock>& b,
                               const REF_getter<MsgData::HeartBeatREQ>& hb,
                               const REF_getter<BlockMetaFull>& mf, bool check_only)
{


    for(auto& ih: b->accepted)
    {
        auto acc=ih.second;
        std::vector<blst_cpp::PublicKey> pks;

        for(auto& n: acc->node_validators)
        {
            auto pk=mf->getBlsPk(n);
            if(!pk)
                return false;
            pks.push_back(*pk);
            i128 s=(i128)0;
        }
        if(pks.size())
        {
            if(!acc->agg_sig.verify(pks,ih.first.container))
                return false;

        }
    }
    for(auto& ih: b->slash)
    {
        auto acc=ih.second;
        std::vector<blst_cpp::PublicKey> pks;

        for(auto& n: acc->node_validators)
        {
            auto pk=mf->getBlsPk(n);
            if(!pk)
                return false;
            pks.push_back(*pk);
            i128 s=(i128)0;
        }
        if(pks.size())
        {
            if(!acc->agg_sig.verify(pks,ih.first.container))
                return false;

        }
    }


    return true;
}
