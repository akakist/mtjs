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
        throw CommonError("if(!s.valid() || s->nodes.empty())");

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

bool Node::Service::subblock_process(int round, int subblock, const route_t& route, const REF_getter<MsgData::SubBlock>& b,
                               const REF_getter<BlockMetaFull>& mf)
{
    // auto b=rd->subblocks[subblock];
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
            auto d=data_cache_get(blake2b_hash(b->offer_hash.container+"processed_offer"));
            if(d.valid())
            process_offer( b->offer_hash,b, route,round, subblock);
            data_cache_add(blake2b_hash(b->offer_hash.container+"processed_offer"), new MsgData::Integer(1));

        });
        return false;
    }
    
    i128 maxstake_committe=i128(0);
    i128 maxstake_all=i128(0);
    THASH_id winner_commitee;
    THASH_id winner_all;
    for(auto& s:b->accepted)
    {
        i128 stake_committee=i128(0);
        i128 stake_all=i128(0);
        for(auto &z: s.second->node_validators)
        {
            auto s=mf->getPrevStake(z);
            if(mf->isMemberCommitte(z))
                stake_committee+=s;
            stake_all+=s;
        }
        if(stake_committee>maxstake_committe)
        {
            maxstake_committe=stake_committee;
            winner_commitee=s.first;
        }
        if(stake_all>maxstake_all)
        {
            maxstake_all=stake_all;
            winner_all=s.first;
        }
    }
    
    bool quorum_committe=(maxstake_committe*100)/mf->full_stake_committe > QUORUM;
    bool quorum_all=(maxstake_all*100)/mf->full_stake_all > QUORUM;

    bool has_slash=data_cache_get(blake2b_hash(b->offer_hash.container+"slash")).valid();
    
    i128 maxstake_slash=i128(0);
    THASH_id winner_slash;
    for(auto& s: b->slash)
    {
        i128 stake=i128(0);
        for(auto& z: s.second->node_validators)
        {
            stake+=mf->getPrevStake(z);
        }
        if(stake>maxstake_slash)
        {
            maxstake_slash=stake;
            winner_slash=s.first;
        }

    }
    bool quorum_slash=(maxstake_slash*100)/mf->full_stake_all > QUORUM;
    
    /// проверка на слеш.
    std::set<NODE_id> slashed;
    if(!quorum_committe)
    {
        // проверка на слеш и возврат
        std::map<NODE_id,int> cnt;
        for(auto &z: b->accepted)
        {
            for(auto& x: z.second->node_validators)
            {
                if(mf->isMemberCommitte(x))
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
    }
    if(quorum_committe)
    {
        auto &ba=b->accepted[winner_all];
        if(!ba->node_validators.count(this_node_name))
        {
            async_dl({ba->blockInfo->att_data_hash},{mf->leader_ip},[this,ba, route,round,subblock](bool ok){

                apply_diffs(ba->blockInfo->att_data_hash, route,round, subblock);

            });
            return false;

        }
    }
    // bool quorum_slash=false;
    bool slash_quorum=false;
    if(quorum_all)
    {
        if(has_slash)
        {
            auto sl=data_cache_get(blake2b_hash(b->offer_hash.container+"slash"));
            if(sl.valid())
            {
                /// втп
                auto *s= dynamic_cast<MsgData::Slash*>(sl.get());
                if(!s) throw CommonError("if(!s) 234##");
                if(!data_cache_get(blake2b_hash(b->offer_hash.container+"slash_applied")).valid())
                {
                    apply_slash(s,route,round,subblock);
                    data_cache_add(blake2b_hash(b->offer_hash.container+"slash_applied"), new MsgData::Integer(1));
                    return false;
                }

                // slash_quorum=false;

                i128 slash_maxstake=i128(0);
                THASH_id slash_winner;
                for(auto& z:b->slash)
                {
                    i128 stake=i128(0);
                    for(auto &x: z.second->node_validators)
                    {
                        stake+=mf->getPrevStake(x);
                    }
                    if(stake>slash_maxstake)
                    {
                        slash_maxstake=stake;
                        slash_winner=z.first;
                    }
                }
                slash_quorum=(slash_maxstake*100)/mf->full_stake_all > QUORUM;

            }

        }
        // auto sl=data_cache_get(blake2b_hash(b->offer_hash.container+"slash"));
        // slash_quorum=false;
        // if(sl.valid())
        {
            // auto *s= dynamic_cast<MsgData::Slash*>(sl.get());
            // if(!s) throw CommonError("if(!s) 234##");
            // if(!data_cache_get(blake2b_hash(b->offer_hash.container+"slash_applied")).valid())
            // {
            //     apply_slash(s,route,round,subblock);
            //     data_cache_add(blake2b_hash(b->offer_hash.container+"slash_applied"), new MsgData::Integer(1));
            //     return;
            // }

        }
        
        // if((slash_maxstake*100)/mf->full_stake_all > QUORUM)
        // {
        //     slash_quorum=true;
        // }
    }
    // if(slash_quorum)
    // {

    // }
    
    if(quorum_all && 
        (!has_slash || (has_slash && quorum_slash)) && b->last)
    {
        return true;
    }
    // finalize_round(round,route,atts);
    return false;
}
bool Node::Service::verify_subblock_sigs(int round, int subblock, const route_t& route, const REF_getter<MsgData::SubBlock>& b,
                               const REF_getter<BlockMetaFull>& mf)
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


// ── единая шина статуса блока ──────────────────────────────────────────
bool Node::Service::BlockStatusREQ(const MsgData::BlockStatusREQ *e, const NODE_id& src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    // (void)src_node; (void)route;
    // Всё выводим из сертов: высота/база не нужны отдельными полями.
    THASH_id base_root = prev_root_hash_Z();
    auto & bt=l_blocks[base_root];
    int64_t epoch = epoch_current();

    auto mf=getMetaFull();

    // auto cl=mf->leader();
    // if(cl.name != src_node)
    //     return true;
    if(!e || !e->hb.valid())
        return true;
    if(bt.block_status.valid() && !bt.block_status->hb->equals(e->hb))
    {
        return true;
    }
    // Содержимое освежаем на каждом статусе: лидер добавляет серты в
    // rounds[round].subblocks по мере голосования (hb при этом тот же).
    bt.block_status=e;


    if (!sync_in_progress && e->hb.valid() && e->hb->prev_root_hash_1 != prev_root_hash_Z())
    {
        logNode("BlockStatusREQ: prev_root mismatch remote=%s local=%s, asking prev-block", e->hb->prev_root_hash_1.str().c_str(), prev_root_hash_Z().str().c_str());
        passEvent(new bcEvent::GetPrevBlockREQ(e->hb->prev_root_hash_1,
                                               poppedFrontRoute(route)));
    }
    /// освежаем block_status у себя
    REF_getter<MsgData::GetTxRSP> r=new MsgData::GetTxRSP();
    for(auto& z: transaction_pool_of_leader)
    {
        if(!bt.sent_tx.count(z.first))
        {
            r->trs.push_back(z.second);
            bt.sent_tx.insert(z.first);
        }

    }
    if(r->trs.size())
    {
        pass_NodeMsgRSP(r.get(),route);
    }

    for(auto& z:bt.block_status->rounds)
    {
        for(auto &x: z.second->subblocks)
        {
            // verify_subblock_sigs(z.first,x)
        }
    }
    // ── субблоки текущего раунда: подписи, догрузка данных, действие ────
    // Данные, которых нет в кеше, тянем через async_dl и возвращаемся сюда же.
    {
        /// TODOY: сделано — тут остаётся только отдача тх и вызов verify_subblock_sigs.
        /// (process_status_subblock пока нужен: в нём async_dl и apply_diffs для не-комитета)
        auto round_it=bt.block_status->rounds.find(mf->round);
        if(round_it!=bt.block_status->rounds.end())
        {
            std::vector<THASH_id> offers;
            offers.reserve(round_it->second->subblocks.size());
            for(auto& s: round_it->second->subblocks)
                offers.push_back(s->offer_hash);
            // for(auto& h: offers)
            /// TODOY: пока не выкинуто: process_status_subblock делает async_dl (догрузку)
            /// и apply_diffs для не-комитета; в verify_subblock_sigs — только process_offer комитета.
                // process_status_subblock(h,mf->round,route);
        }
    }
    return true;
}
