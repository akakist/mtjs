#include "md/md_SlashEvidence.h"
#include "nodeService.h"
#include "tools_mt.h"
#include "s_ed.h"
#include <cctype>
#include <algorithm>


bool Node::Service::byzantine_env(const char* name) const
{
    const char* v=getenv(name);
    if(!v || !*v)
        return false;
    std::string s(v);
    size_t start=0;
    while(start<=s.size())
    {
        size_t end=s.find(',',start);
        std::string tok=s.substr(start, end==std::string::npos ? std::string::npos : end-start);
        while(!tok.empty() && std::isspace((unsigned char)tok.front())) tok.erase(0,1);
        while(!tok.empty() && std::isspace((unsigned char)tok.back())) tok.pop_back();
        if(!tok.empty() && tok==this_node_name.container)
            return true;
        if(end==std::string::npos)
            break;
        start=end+1;
    }
    return false;
}


bool Node::Service::BlockStartCERT(const MsgData::BlockStartCERT *r, const NODE_id &src_node, const route_t &route)
{
    if(!verify_blockStartCERT(r))    
    {
        logNode("if(!verify_blockStartCERT(r))!!!!!!!!!!!!!!!!!!!!!!!!!!!");
        return true;
    }
    data_cache_add(r->getHash(),r);
    // auto mf=getMetaFull();
    // auto &bt=l_blocks[prev_root_hash_Z()];
    
    // if(!bt.blockStartCERT.valid())
    // {
    //     bt.blockStartCERT=r;
    // }
    // /// Если серт обновился, нод прибавилось, с тем же самым hb, то заменяем
    // if(bt.blockStartCERT->hb_hash==r->hb_hash)
    // {
    //     bt.blockStartCERT=r;
    //     DBG(logNode("set blockStartCERT %s",r->hb_hash.str().c_str()));
    // }
    return true;
}

bool Node::Service::GetTxREQ(const MsgData::GetTxREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    if(!r->hb.valid())
        return true;
    auto mf=getMetaFull();
    // Tx request/response is only liveness, not a quorum vote.  A node whose
    // local round already advanced must still answer a request for the same
    // base/epoch; otherwise a tx sitting in its pool is delayed by whole blocks.
    if(!can_validate(r->hb))
        return true;
    data_cache_add(r->hb->getHash(), r->hb.get());

    REF_getter<MsgData::GetTxRSP> tt=new MsgData::GetTxRSP();
    tt->hb_hash=r->hb->getHash();
    for(auto& z: transaction_pool)
        tt->trs.push_back(z.second);
    // Respond even when empty: the leader uses these answers as a liveness
    // collection set for the current HB.  Direct broadcasts carry no reply
    // route, so answer the signer directly.
    if(auto ip=mf->getIP(src_node))
        send_NodeMsg_direct(tt.get(), *ip);
    else
        pass_NodeMsgRSP(tt.get(), route);
    return true;
}

bool Node::Service::GetTxRSP(const MsgData::GetTxRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;
    for (auto &z : r->trs)
    {
        THASH_id h = z->getHash();
        if (transaction_pool.count(h)) continue;   // уже проверена при приёме
        // tx от пира проходят ту же проверку, что и от клиента
        ADDRESS_id senderAddress;
        uint64_t key_id=0;
        if (auto err = check_tx_admission(z, &senderAddress, &key_id))
        {
            logNode("GetTxRSP: drop tx %s from %s: %s", base16::encode(h.container).c_str(),
                    src_node.container.c_str(), err->c_str());
            continue;
        }
        z->sender_addr=senderAddress;
        z->sender_key_id=key_id;
        z->sender_resolved=true;
        transaction_pool.insert({h, z});
    }
    if(!r->hb_hash.container.empty())
        hb_blocks[r->hb_hash].tx_responded.insert(src_node);

    // Post-consensus mini-debounce: reset on every answer while waiting for
    // the collection to drain.  GetTxREQ stops as soon as quorum is reached,
    // so duplicate answers are bounded.
    auto mf=getMetaFull();
    if(mf->leader().name==this_node_name && !r->hb_hash.container.empty())
    {
        auto &bt=l_blocks[prev_root_hash_Z()];
        if(bt.hb_0.valid() && bt.hb_0->getHash()==r->hb_hash)
            sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_TX_DEBOUNCE,NULL,NULL,0.5,this));
    }
    
    XPASS;
    return true;
}

void Node::Service::ALARM_BLOCK_START_END()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(mf->leader().name!=this_node_name)
        return;
    auto &bt=l_blocks[prev_root_hash_Z()];
    if(bt.pushOfferREQ.valid())
        return;
    if(has_current_block_votes())
        return;
    if(!bt.hb_0.valid())
    {
        logNode("ALARM_BLOCK_START_END: no hb");
        return;
    }

    // Byzantine test hook: a leader splits its signed offer into two
    // conflicting candidates for the same base/epoch.  Both offers are signed
    // by the leader; half of the validators get each one.  This is a test-only
    // behavior gated by byzantine_double_offer=<node>.
    if(byzantine_env("byzantine_double_offer"))
    {
        {
            REF_getter<MsgData::TxCollection> txA=new MsgData::TxCollection;
            txA->txs=collectTx();
            std::vector<NodeElement> groupA, groupB, commOthers, nonOthers;
            bool leaderFound=false;
            for(auto &n: mf->vne)
            {
                if(n.name==this_node_name)
                {
                    groupA.push_back(n);
                    leaderFound=true;
                }
                else if(mf->committe_members.count(n.name))
                    commOthers.push_back(n);
                else
                    nonOthers.push_back(n);
            }
            for(size_t i=0;i<commOthers.size();++i)
                (i%2==0 ? groupB : groupA).push_back(commOthers[i]);
            for(size_t i=0;i<nonOthers.size();++i)
                (i%2==0 ? groupA : groupB).push_back(nonOthers[i]);
            bool groupBHasCommittee=false;
            for(auto &n: groupB)
                if(mf->committe_members.count(n.name))
                    groupBHasCommittee=true;

            auto ekid=my_ed_key_id();
            if(leaderFound && !groupB.empty() && groupBHasCommittee && ekid)
            {
                REF_getter<MsgData::TxCollection> txB=new MsgData::TxCollection;
                // A second signed offer must differ even when the tx pool is
                // empty.  A Byzantine leader may legitimately equivocate on
                // the slot descriptor itself; timestamp+1 keeps base/epoch
                // identical while producing a distinct signed HB/offer.
                REF_getter<MsgData::HeartBeatREQ> hbB=new MsgData::HeartBeatREQ(
                        bt.hb_0->prev_root_hash_1, bt.hb_0->new_epoch,
                        TIME_mks{bt.hb_0->block_timestamp.v + 1},
                        bt.hb_0->round, bt.hb_0->leader, bt.hb_0->head_block_cert);
                data_cache_add(txA->getHash(),txA.get());
                data_cache_add(txB->getHash(),txB.get());
                data_cache_add(hbB->getHash(),hbB.get());

                REF_getter<MsgData::PushOfferREQ> offerA=new MsgData::PushOfferREQ;
                offerA->hb=bt.hb_0;
                offerA->leader=this_node_name;
                offerA->txs_hash=txA->getHash();
                offerA->leader_ed_key_id=*ekid;
                offerA->leader_sig=sign_ed(my_sk_ed, offerA->getSignHash().container);

                REF_getter<MsgData::PushOfferREQ> offerB=new MsgData::PushOfferREQ;
                offerB->hb=hbB;
                offerB->leader=this_node_name;
                offerB->txs_hash=txB->getHash();
                offerB->leader_ed_key_id=*ekid;
                offerB->leader_sig=sign_ed(my_sk_ed, offerB->getSignHash().container);

                data_cache_add(offerA->getHash(),offerA.get());
                data_cache_add(offerB->getHash(),offerB.get());

                // Every validator needs both collections when it gets its
                // candidate; both are content-addressed and harmless.
                broadcast_MsgEvent_via_broadcaster(txA.get(),mf->tree_all_nodes);
                broadcast_MsgEvent_via_broadcaster(txB.get(),mf->tree_all_nodes);

                bt.pushOfferREQ=offerA;
                TreeNode treeA=buildTree(groupA);
                TreeNode treeB=buildTree(groupB);
                broadcast_MsgEvent_via_broadcaster(offerA.get(),treeA);
                broadcast_MsgEvent_via_broadcaster(offerB.get(),treeB);
                logNode("byzantine_double_offer: A=%zu B=%zu commA=%zu commB=%zu txA=%zu",
                        groupA.size(),groupB.size(),
                        (size_t)std::count_if(groupA.begin(),groupA.end(),[&](const NodeElement& n){return mf->committe_members.count(n.name)>0;}),
                        (size_t)std::count_if(groupB.begin(),groupB.end(),[&](const NodeElement& n){return mf->committe_members.count(n.name)>0;}),
                        txA->txs.size());
                if(mf->isMemberCommitte(this_node_name))
                    process_offer(offerA,bt.hb_0);
                return;
            }
            logNode("byzantine_double_offer: cannot split (leader=%d groupB=%zu commB=%d key=%d)",
                    (int)leaderFound,(size_t)groupB.size(),(int)groupBHasCommittee,(int)(bool)ekid);
        }
    }

    REF_getter<MsgData::TxCollection> txcoll=new MsgData::TxCollection;
    txcoll->txs=collectTx();
    data_cache_add(txcoll->getHash(),txcoll.get());
    logNode("TxCollection broadcast: txs=%zu hash=%s",
            txcoll->txs.size(), txcoll->getHash().str().c_str());
    broadcast_MsgEvent_via_broadcaster(txcoll.get(),mf->tree_committe);

    REF_getter<MsgData::PushOfferREQ> offer=new MsgData::PushOfferREQ;
    offer->hb=bt.hb_0;
    offer->leader=this_node_name;
    offer->txs_hash=txcoll->getHash();
    // SlashEvidence: лидер собирает конфликты из slash_votes, рассылает
    // (один раз — sent_evidence), а в оффер кладёт только хеши.
    // Группировка по keyId: два голоса должны быть одной версии ключа.
    for (auto &nv : slash_votes)
    {
        auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), nv.first);
        if (!nd.valid() || nd->get_slashed_epoch() != 0)
            continue;
        for (auto &ver : nv.second)
            for (auto &ev : ver.second)
                if (ev.second.size() > 1)
                {
                    REF_getter<MsgData::SlashEvidence> se = new MsgData::SlashEvidence;
                    for (auto &v : ev.second)
                        se->votes.push_back(v.second);
                    if (se->votes.size() < 2) continue;
                    auto eh=se->getHash();
                    if (!sent_evidence.count(eh))
                    {
                        data_cache_add(eh, se.get());
                        broadcast_MsgEvent_via_broadcaster(se.get(), mf->tree_all_nodes);
                        sent_evidence.insert(eh);
                    }
                    offer->slash_evidence.push_back(eh);
                }
    }
    {
        auto ekid=my_ed_key_id();
        if(!ekid)
        {
            logNode("offer sign: my ed key not found in node state");
            return;
        }
        offer->leader_ed_key_id=*ekid;
        offer->leader_sig=sign_ed(my_sk_ed, offer->getSignHash().container);
    }
    bt.pushOfferREQ=offer;
    data_cache_add(offer->getHash(),offer.get());
    broadcast_MsgEvent_via_broadcaster(offer.get(),mf->tree_all_nodes);

    // The leader executes its own offer immediately.  Followers execute on
    // PushOfferREQ/TxCollection; bt.processed prevents a second execution.
    if(mf->isMemberCommitte(this_node_name))
        process_offer(offer, bt.hb_0);
}

void Node::Service::request_round_state()
{
    MUTEX_INSPECTOR;
    if(!prev_block.valid() || sync_in_progress)
        return;
    auto &bt=l_blocks[prev_root_hash_Z()];
    auto now=iUtils->getNow();
    if(!bt.round_recovery_probe)
    {
        bt.round_recovery_probe=true;
        bt.round_recovery_since=now;
    }
    if(bt.last_round_req.v && (now - bt.last_round_req).v < 1000000)
        return;
    bt.last_round_req=now;
    auto mf=getMetaFull();
    REF_getter<MsgData::GetRoundREQ> rq=new MsgData::GetRoundREQ();
    rq->prev_root=prev_root_hash_Z();
    rq->new_epoch=epoch_current();
    // Send directly to every validator: a dead node in the broadcast tree must
    // not cut off the whole subtree during round recovery.
    for(auto &z : mf->vne)
    {
        if(z.name==this_node_name || z.ip.empty())
            continue;
        send_NodeMsg_direct(rq.get(), z.ip);
    }
    logNode("GetRoundREQ: request base=%s epoch=%lld",
            prev_root_hash_Z().str().c_str(), (long long)epoch_current());
}

bool Node::Service::GetRoundREQ(const MsgData::GetRoundREQ* r, const NODE_id &src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    if(!r || src_node==this_node_name)
        return true;
    if(!prev_block.valid())
        return true;
    const THASH_id base=prev_root_hash_Z();
    const int64_t ep=epoch_current();
    auto mf=getMetaFull();
    auto ip=mf->getIP(src_node);
    if(!ip)
        return true;
    if(r->prev_root != base || r->new_epoch != ep)
    {
        // A returned node may be several committed blocks behind and still
        // send GetRoundREQ for its old base.  Give it our head certificate;
        // ValidateBlockCERT will start the normal sync/catch-up path.
        if(r->new_epoch < ep || (r->new_epoch == ep && r->prev_root != base))
        {
            if(prev_block.valid())
                send_NodeMsg_direct(prev_block.get(), *ip);
            logNode("GetRoundREQ: behind from=%s req=%lld/%s head=%lld/%s -> send head cert",
                    src_node.container.c_str(), (long long)r->new_epoch,
                    r->prev_root.str().c_str(), (long long)ep, base.str().c_str());
        }
        return true;
    }
    auto &bt=l_blocks[base];
    logNode("GetRoundREQ: answer from=%s base=%s epoch=%lld",
            src_node.container.c_str(), base.str().c_str(), (long long)ep);

    // Active offer and its content-addressed bodies/evidence.  Answering the
    // requester directly avoids the broadcast-tree hole left by an offline
    // internal node (the requester may be behind it, but it still reaches us).
    if(bt.pushOfferREQ.valid())
    {
        send_NodeMsg_direct(bt.pushOfferREQ.get(), *ip);
        if(!bt.pushOfferREQ->txs_hash.container.empty())
        {
            auto tv=data_cache_get(bt.pushOfferREQ->txs_hash);
            if(tv.valid())
                send_NodeMsg_direct(tv.get(), *ip);
        }
        for(auto &eh : bt.pushOfferREQ->slash_evidence)
        {
            auto ev=data_cache_get(eh);
            if(ev.valid())
                send_NodeMsg_direct(ev.get(), *ip);
        }
    }

    // Current-round votes and the attachments they refer to.  Votes are sent
    // after attachments, so a non-committee node can apply the diff on the
    // first alarm instead of seeing a missing attachment.
    std::set<THASH_id> vote_hashes, att_hashes;
    std::vector<REF_getter<MsgData::ValidateBlockRSP>> votes;
    for(auto &nv : slash_votes)
        for(auto &kv : nv.second)
            for(auto &ev : kv.second)
            {
                if(ev.first != ep)
                    continue;
                for(auto &hv : ev.second)
                {
                    auto &v=hv.second;
                    if(!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
                        continue;
                    if(v->blockInfo->prev_root != base
                       || v->blockInfo->heart_beat->prev_root_hash_1 != base
                       || v->blockInfo->heart_beat->new_epoch != ep)
                        continue;
                    if(vote_hashes.insert(v->getHash()).second)
                        votes.push_back(v);
                    if(!v->blockInfo->att_data_hash.container.empty())
                        att_hashes.insert(v->blockInfo->att_data_hash);
                }
            }
    for(auto &ah : att_hashes)
    {
        auto av=data_cache_get(ah);
        auto *att=dynamic_cast<MsgData::attachment_data*>(av.get());
        if(!att)
            continue;
        REF_getter<MsgData::BlockDiffValidateREQ> ar=
            new MsgData::BlockDiffValidateREQ(REF_getter<MsgData::attachment_data>(att));
        send_NodeMsg_direct(ar.get(), *ip);
    }
    for(auto &v : votes)
        send_NodeMsg_direct(v.get(), *ip);

    // If a no-quorum decision is already in progress, let the requester see
    // the same target/evidence and sign it too.
    for(auto &as : abort_states)
    {
        auto &st=as.second;
        if(!st.target.valid() || !st.evidence.valid())
            continue;
        if(st.target->prev_root != base || st.target->new_epoch != ep)
            continue;
        REF_getter<MsgData::AbortOffer> ao=new MsgData::AbortOffer();
        ao->target=st.target;
        ao->evidence=st.evidence;
        send_NodeMsg_direct(ao.get(), *ip);
    }
    return true;
}

void Node::Service::TIMER_BLOCK_START()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(getenv("MTJS_TRACE_EVENTS"))
        logNode("[TRACE] TIMER_BLOCK_START round=%d leader=%s me=%s is_leader=%d epoch=%lld",
                mf->round, mf->leader().name.container.c_str(), this_node_name.container.c_str(),
                (int)(mf->leader().name==this_node_name), (long long)epoch_current());
    if(prev_block.valid() && !sync_in_progress)
    {
        auto age=(iUtils->getNow() - last_block_commit_time).v;
        // A stalled round can be missing an offer, votes, attachments, or a
        // quorum on every node.  Ask the other validators for the current
        // round; each node needs the same repair, not only the ones with an
        // empty l_blocks entry.  Measure from the last commit, not from the
        // previous block's start timestamp: a normal 200-tx block may take
        // longer than one ROUND_DURATION to execute.
        if(age >= 3 * ROUND_DURATION)
            request_round_state();
    }
    if(mf->leader().name==this_node_name)
    {
        auto &bt=l_blocks[prev_root_hash_Z()];
        // A leader that is about to create a new offer must first look for an
        // existing active offer/votes.  This is shorter than the general
        // repair probe: an old leader restarting during a stall must not race
        // the peers that still hold the offer.
        if(prev_block.valid() && !sync_in_progress && !bt.pushOfferREQ.valid())
        {
            auto age=(iUtils->getNow() - last_block_commit_time).v;
            if(age >= ROUND_DURATION)
                request_round_state();
        }
        if(!bt.pushOfferREQ.valid() && !has_current_block_votes()
           && bt.round_recovery_probe
           && (iUtils->getNow() - bt.round_recovery_since).v < 1000000)
            return;
        if(!bt.pushOfferREQ.valid() && has_current_block_votes())
            return;
        if(!bt.hb_0.valid())
        {
            THASH_id bh;
            if(prev_block.valid())
                bh=prev_block->getHash();
            bt.hb_0=new MsgData::HeartBeatREQ(prev_root_hash_Z(),epoch_current(),iUtils->getNow(),mf->round,this_node_name, bh);
        }
        auto hb_hash=bt.hb_0->getHash();
        // The leader itself is one known tx source for this HB.  The initial
        // alarm is a post-consensus mini-debounce; every GetTxRSP resets it.
        bool first_self=hb_blocks[hb_hash].tx_responded.insert(this_node_name).second;
        if(first_self)
            sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_TX_DEBOUNCE,NULL,NULL,0.5,this));
        if(!hb_blocks[hb_hash].head_cert_sent && prev_block.valid())
        {
            broadcast_MsgEvent_via_broadcaster(prev_block.get(),mf->tree_all_nodes);
            hb_blocks[hb_hash].head_cert_sent=true;
        }
        if(!bt.pushOfferREQ.valid() && !tx_quorum_reached(hb_hash))
        {
            REF_getter<MsgData::GetTxREQ> rq=new MsgData::GetTxREQ();
            rq->hb=bt.hb_0;
            broadcast_MsgEvent_via_broadcaster(rq.get(), mf->tree_all_nodes);
        }
        bool deadline=false;
        if(prev_block.valid())
        {
            auto age=(iUtils->getNow() - prev_block->blockInfo->heart_beat->block_timestamp).v;
            deadline = (age % ROUND_DURATION) >= ROUND_DURATION/2;
        }
        else
        {
            deadline = transaction_pool.size() > 0;
        }
        if(deadline)
            ALARM_BLOCK_START_END();
    }
    return;
}

void Node::Service::ALARM_TX_DEBOUNCE()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(mf->leader().name!=this_node_name)
        return;
    auto &bt=l_blocks[prev_root_hash_Z()];
    if(!bt.hb_0.valid() || !tx_quorum_reached(bt.hb_0->getHash()))
        return;
    ALARM_BLOCK_START_END();
}

bool Node::Service::tx_quorum_reached(const THASH_id& hb_hash)
{
    MUTEX_INSPECTOR;
    auto it=hb_blocks.find(hb_hash);
    if(it==hb_blocks.end())
        return false;
    auto mf=getMetaFull();
    if(mf->full_stake_all<=0)
        return false;
    i128 stake=i128(0);
    for(auto &n: it->second.tx_responded)
    {
        auto p=mf->prev_stakes.find(n);
        if(p!=mf->prev_stakes.end())
            stake+=p->second;
    }
    return stake*100 > i128(QUORUM)*mf->full_stake_all;
}


bool Node::Service::BlockStartRSP(const MsgData::BlockStartRSP* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(getenv("MTJS_TRACE_EVENTS"))
        logNode("[TRACE] BlockStartRSP from=%s hb=%s", src_node.container.c_str(), r->hb_hash.str().c_str());
    auto &bt=l_blocks[prev_root_hash_Z()];
    auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), src_node);
    if(!nd.valid() || r->key_id >= nd->bls_keys_count())
    {
        logNode("BlockStartRSP: bad node/keyId (%s,%u) -> skip",
                src_node.container.c_str(), (unsigned)r->key_id);
        return true;
    }
    if(!r->sig.verify(nd->get_bls_key(r->key_id),r->hb_hash.container))
    {
        logNode("sig verify failed from %s",src_node.container.c_str());
        return true;
    }
    if(!hb_lock_check_hash(r->hb_hash))
    {
        logNode("BlockStartRSP: hb_lock busy -> skip");
        return true;
    }
    // if(r->hb_hash.container!=bt.hb->getHash().container)
    // {
    //     logNode("if(!r->hb->equals(bt.hb))");
    //     return true;
    // }
    if(!bt.blockStartCERT.valid())
        { logNode("BlockStartRSP: no blockStartCERT -> skip"); return true; }
    auto &z =bt.blockStartCERT;
    if(r->hb_hash!=z->hb_hash)
    {
        logNode("BlockStartRSP: hb_hash mismatch (%s != %s) -> skip",
                r->hb_hash.str().c_str(), z->hb_hash.str().c_str());
        return true;
    }
    if(!z->nodes.count(src_node))
    {
        DBG(logNode("blockStartCERT: add sig from %s",src_node.container.c_str()));
        z->nodes.insert({src_node, r->key_id});
        z->sig.add(r->sig);
    }
    hb_lock_touch_hash(r->hb_hash);
    // Аларм больше не нужен: сборку оффера дёргает TIMER_BLOCK_START.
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
    auto &bt=l_blocks[prev_root_hash_Z()];
    // Увидели более высокую эпоху — значит мы отстали. Просим у отправителя
    // его последний ValidateBlockCERT: проверка и запуск sync произойдут в
    // обработчике GetPrevBlockRSP.
    if(r->hb->new_epoch > epoch_current())
    {
    MUTEX_INSPECTOR;
        /// ничего не подписываем, поскольку высота не та        
        return true;
    }
    if(src_node!=mf->leader().name)
    {
        DBG(logNode("[TRACE] BlockStartREQ rejected: sender is not my leader"));
        return true;
    }

    if(!can_validate(r->hb))
    {
    MUTEX_INSPECTOR;
        DBG(logNode("[TRACE] BlockStartREQ rejected: base/epoch mismatch (hb_prev=%s my=%s hb_epoch=%lld my=%lld)",
                          r->hb->prev_root_hash_1.str().c_str(), prev_root_hash_Z().str().c_str(),
                          (long long)r->hb->new_epoch, (long long)epoch_current()));
        return true;
    }
    if(r->hb->leader!=mf->leader().name)
    {
        DBG(logNode("[TRACE] BlockStartREQ rejected: hb leader mismatch"));
        return true;
    }

    data_cache_add(r->hb->getHash(),r->hb.get());
    if(!hb_lock_check(r->hb))
    {
        logNode("BlockStartREQ: hb_lock busy -> cache only hb=%s",
                r->hb->getHash().str().c_str());
        return true;
    }
    
    auto &hbs=hb_blocks[r->hb->getHash()];
    if(!hbs.replied_blockstart)
    {
    MUTEX_INSPECTOR;
        auto kid=my_bls_key_id();
        if(!kid)
        {
            logNode("BlockStartREQ: my bls key not found in node state -> skip RSP");
        }
        else if(!hb_lock_acquire(r->hb))
        {
            logNode("BlockStartREQ: hb_lock busy -> skip RSP hb=%s",
                    r->hb->getHash().str().c_str());
        }
        else
        {
            REF_getter<MsgData::BlockStartRSP> rs=new MsgData::BlockStartRSP;
            rs->hb_hash=r->hb->getHash();
            rs->key_id=*kid;
            rs->sig.sign(my_sk_bls,rs->hb_hash.container);

            if(auto ip=mf->getIP(src_node))
                send_NodeMsg_direct(rs.get(), *ip);
            else
                pass_NodeMsgRSP(rs.get(),poppedFrontRoute(route));
            hbs.replied_blockstart=true;
        }
    }



    REF_getter<MsgData::GetTxRSP> tt=new MsgData::GetTxRSP();
    for(auto& z: transaction_pool)
    {
    MUTEX_INSPECTOR;
        // if(!bt.sent_tx.count(z.first))
        {
            tt->trs.push_back(z.second);
            // bt.sent_tx.insert(z.first);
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
    // Only a contiguous nonce sequence starting at the account nonce can
    // execute.  Keep future-nonce transactions in the pool instead of
    // dropping them after a failed block execution; otherwise an incomplete
    // GetTx answer set permanently loses the high-nonce tail (and with it
    // every low-nonce transaction that arrives in a later round).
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
        std::string sender = z.second->sender_resolved ? z.second->sender_addr.addr : sk->first;
        ordered[sender][nonce].push_back(z.second);
    }
    transaction_pool.clear();
    std::vector<REF_getter<MsgData::TX>> out;
    for (auto &x : ordered) {
        ADDRESS_id sender;
        sender.addr = x.first;
        auto u = cells::getAddressStateNoCreateConst(root.get(), db_state.get(), sender);
        int64_t next = u.valid() ? u->getNonce() : -1;
        for (auto &y : x.second) {
            const int64_t nonce = y.first;
            if (next >= 0 && nonce < next)
                continue;  // already consumed stale tx
            for (auto &z : y.second) {
                transaction_pool.insert_or_assign(z->getHash(), z);
                if (next >= 0 && nonce == next && out.size() < (size_t)MAX_TXS_PER_BLOCK) {
                    out.push_back(z);
                    next++;
                }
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
    // Пустой набор подписантов невалиден, и BLST на пустом агрегате бросает.
    if(blockStartCERT->nodes.size()==0)
        return false;
    std::vector<blst_cpp::PublicKey> pks;
    for(auto& z: blockStartCERT->nodes)
    {
        auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), z.first);
        if(!nd.valid())
        {
            logNode("verify_blockStartCERT: unknown pk %s -> invalid", z.first.container.c_str());
            return false;
        }
        if(z.second >= nd->bls_keys_count())
        {
            logNode("verify_blockStartCERT: bad keyId=%u for %s -> invalid",
                    (unsigned)z.second, z.first.container.c_str());
            return false;
        }
        pks.push_back(nd->get_bls_key(z.second));
        stake+=mf->getPrevStake(z.first);
    }
    if(!blockStartCERT->sig.verify(pks,blockStartCERT->hb_hash.container))
        return false;
    
    if(stake*100/mf->full_stake_all > QUORUM)
        return true;

    return false;
}

