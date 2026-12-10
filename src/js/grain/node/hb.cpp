#include "nodeService.h"
#include "tools_mt.h"


bool Node::Service::BlockStartCERT(const MsgData::BlockStartCERT *r, const NODE_id &src_node, const route_t &route)
{
    if(!verify_blockStartCERT(r))    
    {
        logNode("if(!verify_blockStartCERT(r))");
        return true;
    }
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    
    if(!bt.blockStartCERT.valid())
    {
        bt.blockStartCERT=r;
    }
    /// Если серт обновился, нод прибавилось, с тем же самым hb, то заменяем
    if(bt.blockStartCERT->hb_hash==r->hb_hash)
    {
        bt.blockStartCERT=r;
        DBG(logNode("set blockStartCERT %s",r->hb_hash.str().c_str()));
    }
    return true;
}

bool Node::Service::GetTxRSP(const MsgData::GetTxRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;


    for (auto &z : r->trs)
    {
        THASH_id h = z->getHash();
        // logNode("transaction_pool_of_leader.insert({h, z});");
        transaction_pool.insert({h, z});
    }
    
    XPASS;
    return true;
}

void Node::Service::ALARM_BLOCK_START_END()
{
        auto mf=getMetaFull();
        auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
        if(bt.quorum_block_start)
            return;
        i128 stake=i128(0);
        THASH_id winner;
        if(!bt.blockStartCERT.valid())
        {
            logNode("if(!bt.blockStartCERT.valid())@@@@@@@@@@@@@@@@@@@@@@@@@@@@@");
            return;
        }
        // for(auto& h: bt.blockStartCERT)
        {
            std::vector<blst_cpp::PublicKey> pks;
            for(auto& n: bt.blockStartCERT->nodes)
            {
                auto p=mf->getBlsPk(n);
                if(!p)
                    throw CommonError("if(!p)");
                pks.push_back(*p);
                stake+=mf->getPrevStake(n);
            }
            if(!bt.blockStartCERT->sig.verify(pks,bt.blockStartCERT->hb_hash.container))
                throw CommonError("if(!h.second->sig.verify(pks,h.first.container))");
        }
        bool quorum_all=stake*100/mf->full_stake_all > QUORUM;
        if(quorum_all)
        {
            broadcast_MsgEvent_via_broadcaster(bt.blockStartCERT.get(),mf->tree_all_nodes);
        }
        if(quorum_all)
        {
            DBG(logNode("if(quorum_all)"));
            bt.quorum_block_start=true;
            REF_getter<MsgData::PushOfferREQ> offer=new MsgData::PushOfferREQ;
            offer->blockStartCERT=bt.blockStartCERT;   // хеш оффера уникален за счёт hb раунда (важно для пустого)
            auto txs=collectTx();
            for(auto& t: txs)
            {
                if(!tx_sent.count(t->getHash()))
                {
                    offer->transaction_bodies.push_back(t);
                    tx_sent.insert(t->getHash());
                }
            }
            auto oh=offer->getHash();
            data_cache_add(oh, offer.get());
            broadcast_MsgEvent_via_broadcaster(offer.get(), mf->tree_committe);
            if(bt.pushOfferCERT.valid())
                throw CommonError("if(bt.pushOfferCERT.valid())");
            bt.pushOfferCERT = new MsgData::PushOfferCERT;
            bt.pushOfferCERT->offer_hash=oh;

        }



}
void Node::Service::TIMER_BLOCK_START()
{
    MUTEX_INSPECTOR;

        auto mf=getMetaFull();
        if(getenv("MTJS_TRACE_EVENTS"))
            logNode("[TRACE] TIMER_BLOCK_START round=%d leader=%s me=%s is_leader=%d epoch=%lld",
                    mf->round, mf->leader().name.container.c_str(), this_node_name.container.c_str(),
                    (int)(mf->leader().name==this_node_name), (long long)epoch_current());
        if(mf->leader().name==this_node_name)
        {
    MUTEX_INSPECTOR;
            auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
            if(!bt.quorum_block_start)
            {
                if(!bt.hb_0.valid())
                {
                    bt.hb_0=new MsgData::HeartBeatREQ(prev_root_hash_Z(),epoch_current(),iUtils->getNow(),mf->round,this_node_name);
                }

                REF_getter<MsgData::BlockStartREQ> rq=new MsgData::BlockStartREQ();
                rq->hb=bt.hb_0;
                broadcast_MsgEvent_via_broadcaster(rq.get(), mf->tree_all_nodes);
                if(!bt.blockStartCERT.valid())
                {
                    bt.blockStartCERT=new MsgData::BlockStartCERT;
                    bt.blockStartCERT->hb_hash=bt.hb_0->getHash();
                }
            }
        }
        return;

}
bool Node::Service::BlockStartRSP(const MsgData::BlockStartRSP* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(getenv("MTJS_TRACE_EVENTS"))
        logNode("[TRACE] BlockStartRSP from=%s hb=%s", src_node.container.c_str(), r->hb_hash.str().c_str());
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    auto p=mf->getBlsPk(src_node);
    if(!p)
    {
        logNode("!p #4asdsfdsfd %s",src_node.container.c_str());
        return true;
    }
    if(!r->sig.verify(*p,r->hb_hash.container))
    {
        logNode("sig verify failed from %s",src_node.container.c_str());
        return true;
    }
    // if(r->hb_hash.container!=bt.hb->getHash().container)
    // {
    //     logNode("if(!r->hb->equals(bt.hb))");
    //     return true;
    // }
    if(!bt.blockStartCERT.valid())
        throw CommonError("if(!bt.blockStartCERT.valid())");
    auto &z =bt.blockStartCERT;
    if(r->hb_hash!=z->hb_hash)
        throw CommonError("if(r->hb_hash!=z->hb_hash)");
    if(!z->nodes.count(src_node))
    {
        z->nodes.insert(src_node);
        z->sig.add(r->sig);
    }
    sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_BLOCK_START_END,NULL,NULL,0.05,this));
    return true;
}

bool Node::Service::BlockStartREQ(const MsgData::BlockStartREQ* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    {   // отладка догона: только если скип реально задан (иначе 0 <= 0 съест генезис)
        auto sk=catchup_skip_until();
        if(sk>0 && r->hb.valid() && r->hb->new_epoch <= sk) return true;
    }
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    bool trace=!!getenv("MTJS_TRACE_EVENTS");
    if(trace)
        logNode("[TRACE] BlockStartREQ from=%s hb_epoch=%lld hb_round=%d hb_prev=%s hb_leader=%s my_leader=%s my_epoch=%lld is_leader_sender=%d",
                src_node.container.c_str(), (long long)r->hb->new_epoch, r->hb->round,
                r->hb->prev_root_hash_1.str().c_str(), r->hb->leader.container.c_str(),
                mf->leader().name.container.c_str(), (long long)epoch_current(),
                (int)(src_node==mf->leader().name));
    // Увидели более высокую эпоху — значит мы отстали. Просим у отправителя
    // его последний ValidateBlockCERT: проверка и запуск sync произойдут в
    // обработчике GetPrevBlockRSP.
    if(r->hb->new_epoch > epoch_current())
    {
    MUTEX_INSPECTOR;
        logNode("BlockStartREQ: behind (hb_epoch=%lld my=%lld) -> ask %s for cert",
                (long long)r->hb->new_epoch, (long long)epoch_current(), src_node.container.c_str());
        auto itip=mf->vne_map.find(src_node);
        if(itip!=mf->vne_map.end())
        {
            
            REF_getter<bcEvent::GetPrevBlockREQ> rq=new bcEvent::GetPrevBlockREQ(r->hb->prev_root_hash_1, ListenerBase::serviceId);
            sendEvent(itip->second.ip, ServiceEnum::Node, rq.get());
        }
        return true;
    }
    if(src_node!=mf->leader().name)
    {
        if(trace) logNode("[TRACE] BlockStartREQ rejected: sender is not my leader");
        return true;
    }

    if(r->hb->prev_root_hash_1!=prev_root_hash_Z() || r->hb->new_epoch!=epoch_current())
    {
    MUTEX_INSPECTOR;
        if(trace) logNode("[TRACE] BlockStartREQ rejected: base/epoch mismatch (hb_prev=%s my=%s hb_epoch=%lld my=%lld)",
                          r->hb->prev_root_hash_1.str().c_str(), prev_root_hash_Z().str().c_str(),
                          (long long)r->hb->new_epoch, (long long)epoch_current());
        return true;
    }
    if(r->hb->leader!=mf->leader().name)
    {
        if(trace) logNode("[TRACE] BlockStartREQ rejected: hb leader mismatch");
        return true;
    }

    data_cache_add(r->hb->getHash(),r->hb.get());
    
    if(!bt.blockStart_replied)
    {
    MUTEX_INSPECTOR;
        REF_getter<MsgData::BlockStartRSP> rs=new MsgData::BlockStartRSP;
        rs->hb_hash=r->hb->getHash();
        rs->sig.sign(my_sk_bls,rs->hb_hash.container);

        pass_NodeMsgRSP(rs.get(),poppedFrontRoute(route));
        bt.blockStart_replied=true;
    }



    REF_getter<MsgData::GetTxRSP> tt=new MsgData::GetTxRSP();
    for(auto& z: transaction_pool)
    {
    MUTEX_INSPECTOR;
        if(!bt.sent_tx.count(z.first))
        {
            tt->trs.push_back(z.second);
            bt.sent_tx.insert(z.first);
        }

    }
    if(tt->trs.size())
    {
        pass_NodeMsgRSP(tt.get(),route);
    }
     
    return true;    
}


std::vector<REF_getter<MsgData::TX>> Node::Service::collectTx()
{
    MUTEX_INSPECTOR;
    std::map<std::string, std::map<int64_t, std::vector<REF_getter<MsgData::TX>>>> ordered;
    for (auto &z : transaction_pool) {
        auto sk = z.second->getSenderKey();
        if (!sk) {
            logNode("collectTx: skip tx %s (no sender)",
                    base16::encode(z.first.container).c_str());
            continue;
        }
        int64_t nonce = 0;
        auto err = z.second->getNonce(nonce);
        if (err) {
            logNode("collectTransactions: skip tx %s (getNonce: %s)",
                    base16::encode(z.first.container).c_str(), err->c_str());
            continue;
        }
        ordered[sk->first][nonce].push_back(z.second);
    }
    transaction_pool.clear();
    std::vector<REF_getter<MsgData::TX>> out;
    // Ограничиваем блок: тяжёлый блок не успевает в block-expiry -> fail leader -> стол.
    for (auto &x : ordered) {
        for (auto &y : x.second) {
            for (auto &z : y.second) {
                // всё возвращаем в пул (принятые удалит обработчик блока),
                // но в блок берём не больше лимита
                transaction_pool.insert_or_assign(z->getHash(), z);
                if (out.size() < (size_t)MAX_TXS_PER_BLOCK) out.push_back(z);
            }
        }
    }
    DBG(logNode("collectTransactions: collected %zu (from %zu)",
            out.size(), transaction_pool.size());)
    return out;
}


bool Node::Service::verify_blockStartCERT(const REF_getter<MsgData::BlockStartCERT>& blockStartCERT)
{
    MUTEX_INSPECTOR;
    i128 stake=i128(0);
    auto mf=getMetaFull();
    std::vector<blst_cpp::PublicKey> pks;
    for(auto& z: blockStartCERT->nodes)
    {
        auto p=mf->getBlsPk(z);
        if(!p)
            throw CommonError("if(!p)");\
        pks.push_back(*p);
        stake+=mf->getPrevStake(z);
    }
    if(!blockStartCERT->sig.verify(pks,blockStartCERT->hb_hash.container))
        return false;
    
    if(stake*100/mf->full_stake_all > QUORUM)
        return true;

    return false;
}

