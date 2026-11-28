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
        /// проверка в дата_кеш - внутри функции.
        /*
                            async_dl({need},sources,[this,offer_hash,round,route,attempt](bool ok)
                    {
                        if(!ok)
                        {
                            logNode("BlockStatusREQ: subblock offer=%s: данные не получены",
                                    offer_hash.str().c_str());
                            return;
                        }
                        process_status_subblock(offer_hash,round,route,attempt+1);
                    });

        */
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
        return;
    }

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
