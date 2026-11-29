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

    // ── аттач берём из accepted[winner] и копируем ───────────────────────
    // Исходный attachment_data лежит в кеше под своим хешем и на него ссылается
    // accepted[winner]; мутировать его нельзя, иначе поедет хеш accept-варианта.
    auto rit=bt.block_status->rounds.find(round);
    if(rit==bt.block_status->rounds.end() || subblock<0 || subblock>=(int)rit->second->subblocks.size())
        throw CommonError("apply_slash: round=%d subblock=%d not found", round, subblock);
    auto& sb=rit->second->subblocks[subblock];

    // winner — вариант с максимальным стейком комитета
    i128 maxstake=i128(0);
    THASH_id winner;
    for(auto& z: sb->accepted)
    {
        i128 stake=i128(0);
        for(auto& v: z.second->node_validators)
            if(mf->isMemberCommitte(v)) stake+=mf->getPrevStake(v);
        if(stake>maxstake) { maxstake=stake; winner=z.first; }
    }
    auto acc_it=sb->accepted.find(winner);
    if(acc_it==sb->accepted.end() || !acc_it->second.valid() || !acc_it->second->blockInfo.valid())
        throw CommonError("apply_slash: no accepted winner (round=%d subblock=%d)", round, subblock);
    const THASH_id src_att_hash=acc_it->second->blockInfo->att_data_hash;
    auto d=data_cache_get(src_att_hash);
    auto* src=dynamic_cast<MsgData::attachment_data*>(d.get());
    if(!src)
        // аттач исполнения обязан быть в кеше: слэш делается уже после разбора
        // субблока, значит оффер исполнен и его att_data закеширован
        throw CommonError("apply_slash: att_data %s not in cache", src_att_hash.str().c_str());

    REF_getter<MsgData::attachment_data> att=new MsgData::attachment_data();
    att->blockRoot = src->blockRoot;
    att->fees      = src->fees;
    att->rewards   = src->rewards;
    att->tx_hashes = src->tx_hashes;
    att->diffs     = src->diffs;    // диффы исполнения оффера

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
                auto act=cells::getActivityNoCreate(root.get(), db_state.get(), u->getDbId(), nullptr, ts);
                if(act.valid())
                    act->update_time(ts, nullptr);
            }
        }

        const i128 burned=node->burn_all_stake();
        st->total_stake-=burned;
        st->total_supply-=burned;

        // эмит слэша — тот же формат, что и остальные блочные эмиты
        att->blockRoot.emits.push_back({"slash",
            EmitObj().s("node", n.container).s("burned", burned.str()).pack()});

        logNode("apply_slash: %s сжёг %s (нода остаётся)", n.container.c_str(), burned.str().c_str());
    }

    // ── свертка состояния после слэша ───────────────────────────────────
    auto& dump=bt.dumps[round][subblock];
    const THASH_id new_root=proceed_merkle_on_transaction_pool_hashers(root,dump.second);
    dump.first=new_root;

    // изменения от слэша дописываем в диффы копии аттача.
    // Ключ в _db_to_save — это dbid ячейки, он же ключ листа в меркл-дереве.
    for(auto& z: dump.second.cells)
        if(z.first.size()==32)
            att->diffs[z.first]=z.second;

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
    
    i128 maxstake;
    THASH_id winner;
    for(auto& s:b->accepted)
    {
        i128 stake;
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
