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
    // Once a height has an active offer, a different HB from a newly rotated
    // leader is not a second slot: refuse tx collection for it.  That leader
    // then either receives the existing offer from periodic rebroadcasts or
    // misses the slot; it must not gather tx quorum and create a split offer.
    {
        auto &bt=l_blocks[prev_root_hash_Z()];
        if(bt.pushOfferREQ.valid() && bt.pushOfferREQ->hb.valid()
           && r->hb->getHash()!=bt.pushOfferREQ->hb->getHash())
        {
            logNode("GetTxREQ: reject HB %s, active offer HB is %s",
                    r->hb->getHash().str().c_str(),
                    bt.pushOfferREQ->hb->getHash().str().c_str());
            return true;
        }
        if(bt.stage_cert.valid() && bt.stage_cert->blockInfo.valid()
           && bt.stage_cert->blockInfo->heart_beat.valid()
           && r->hb->getHash()!=bt.stage_cert->blockInfo->heart_beat->getHash())
        {
            logNode("GetTxREQ: reject HB %s, stage cert HB is %s",
                    r->hb->getHash().str().c_str(),
                    bt.stage_cert->blockInfo->heart_beat->getHash().str().c_str());
            return true;
        }
    }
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
    if(!tx_quorum_reached(bt.hb_0->getHash()))
    {
        DBG(logNode("ALARM_BLOCK_START_END: wait tx quorum for hb=%s",
                    bt.hb_0->getHash().str().c_str()));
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
    bt.offers.insert({offer->getHash(), REF_getter<MsgData::PushOfferREQ>(offer)});
    persist_round_journal(true);
    broadcast_MsgEvent_via_broadcaster(offer.get(),mf->tree_all_nodes);
    bt.last_offer_broadcast=iUtils->getNow();

    // The leader executes its own offer immediately.  Followers execute on
    // PushOfferREQ/TxCollection; bt.processed prevents a second execution.
    if(mf->isMemberCommitte(this_node_name))
        process_offer(offer, bt.hb_0);
}

static void add_unique_hash(std::set<std::string>& seen, std::vector<THASH_id>& out, const THASH_id& h)
{
    if(h.container.empty())
        return;
    if(seen.insert(h.container).second)
        out.push_back(h);
}

void Node::Service::refresh_round_pins(const REF_getter<MsgData::RoundJournal>& j)
{
    MUTEX_INSPECTOR;
    std::set<std::string> pins;
    if(j.valid())
    {
        for(auto &h : j->tx_collections) pins.insert(h.container);
        for(auto &h : j->slash_evidence) pins.insert(h.container);
        for(auto &h : j->attachments) pins.insert(h.container);
    }
    round_pin.swap(pins);
}

REF_getter<MsgData::RoundJournal> Node::Service::make_round_journal()
{
    MUTEX_INSPECTOR;
    REF_getter<MsgData::RoundJournal> j=new MsgData::RoundJournal();
    if(!prev_block.valid())
        return j;
    j->prev_root=prev_root_hash_Z();
    j->epoch=epoch_current();

    std::set<std::string> offer_seen;
    std::set<std::string> vote_seen;
    std::set<std::string> abort_offer_seen;
    std::set<std::string> abort_rsp_seen;
    std::set<std::string> tx_seen, ev_seen, att_seen;

    auto add_offer=[&](const REF_getter<MsgData::PushOfferREQ>& o)
    {
        if(!o.valid() || !o->hb.valid())
            return;
        if(o->hb->prev_root_hash_1 != j->prev_root || o->hb->new_epoch != j->epoch)
            return;
        if(!offer_seen.insert(o->getHash().container).second)
            return;
        j->offers.push_back(o);
        add_unique_hash(tx_seen, j->tx_collections, o->txs_hash);
        for(auto &h : o->slash_evidence)
            add_unique_hash(ev_seen, j->slash_evidence, h);
    };
    auto add_vote=[&](const REF_getter<MsgData::ValidateBlockRSP>& v)
    {
        if(!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
            return;
        if(v->blockInfo->prev_root != j->prev_root
           || v->blockInfo->heart_beat->prev_root_hash_1 != j->prev_root
           || v->blockInfo->heart_beat->new_epoch != j->epoch)
            return;
        if(!vote_seen.insert(v->getHash().container).second)
            return;
        j->votes.push_back(v);
        add_unique_hash(att_seen, j->attachments, v->blockInfo->att_data_hash);
    };

    auto bit=l_blocks.find(j->prev_root);
    if(bit!=l_blocks.end())
    {
        auto &bt=bit->second;
        for(auto &z : bt.offers)
            add_offer(z.second);
        if(bt.pushOfferREQ.valid())
        {
            add_offer(bt.pushOfferREQ);
            if(bt.pushOfferREQ->hb.valid()
               && bt.pushOfferREQ->hb->prev_root_hash_1 == j->prev_root
               && bt.pushOfferREQ->hb->new_epoch == j->epoch)
                j->active_offer_hash=bt.pushOfferREQ->getHash();
        }
    }

    for(auto &nv : slash_votes)
        for(auto &kv : nv.second)
            for(auto &ev : kv.second)
            {
                if(ev.first != j->epoch)
                    continue;
                for(auto &hv : ev.second)
                    add_vote(hv.second);
            }

    for(auto &as : abort_states)
    {
        auto &st=as.second;
        if(!st.target.valid() || !st.evidence.valid())
            continue;
        if(st.target->prev_root != j->prev_root || st.target->new_epoch != j->epoch)
            continue;
        REF_getter<MsgData::AbortOffer> ao=new MsgData::AbortOffer();
        ao->target=st.target;
        ao->evidence=st.evidence;
        if(abort_offer_seen.insert(ao->getHash().container).second)
            j->abort_offers.push_back(ao);
        for(auto &v : st.evidence->block_votes)
        {
            if(v.valid() && v->blockInfo.valid())
                add_unique_hash(att_seen, j->attachments, v->blockInfo->att_data_hash);
        }
        for(auto &z : st.rsps)
        {
            auto &rsp=z.second;
            if(!rsp.valid())
                continue;
            if(abort_rsp_seen.insert(rsp->getHash().container).second)
                j->abort_target_rps.push_back(rsp);
        }
    }

    refresh_round_pins(j);
    return j;
}

void Node::Service::persist_round_journal(bool force)
{
    MUTEX_INSPECTOR;
    if(loading_round_journal || !prev_block.valid())
        return;
    // Consensus-critical events (own vote/offer, own abort target) are forced.
    // Incoming votes/evidence are coalesced: one snapshot per short interval,
    // so a ten-node cluster does not issue ten synchronous journal writes per
    // block for the same state.
    const auto now=iUtils->getNow();
    if(!force && last_round_journal_write.v
       && (now-last_round_journal_write).v < 250000)
        return;
    auto j=make_round_journal();
    if(j->offers.empty() && j->votes.empty() && j->abort_offers.empty())
        return;
    try
    {
        hour_cache_ensure();
        hour_cache.put_inf("round.journal", j->getBuffer());
        last_round_journal_write=now;
        if(getenv("MTJS_DATA_TRACE") || getenv("MTJS_JOURNAL_TRACE"))
        {
            logNode("RoundJournal persisted epoch=%lld offers=%zu votes=%zu",
                    (long long)j->epoch, j->offers.size(), j->votes.size());
            // Recovery tests freeze the live chain exactly at this marker.
            // Without an explicit flush a redirected stdout can hold the line
            // for seconds, long after the round has moved on.
            fflush(stdout);
        }
    }
    catch(std::exception &e)
    {
        logNode("RoundJournal persist error: %s", e.what());
    }
}

void Node::Service::clear_round_journal()
{
    MUTEX_INSPECTOR;
    if(hour_cache.opened())
        hour_cache.erase_inf("round.journal");
    round_pin.clear();
}

bool Node::Service::RoundJournalREQ(const MsgData::RoundJournal* r, const NODE_id &src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    (void)src_node;
    (void)route;
    if(!r || !prev_block.valid())
        return true;
    if(r->prev_root != prev_root_hash_Z() || r->epoch != epoch_current())
        return true;
    REF_getter<MsgData::RoundJournal> j=const_cast<MsgData::RoundJournal*>(r);
    refresh_round_pins(j);

    const bool was_loading=loading_round_journal;
    loading_round_journal=true;
    try
    {
        // Votes first: ValidateBlockRSP verifies the signatures and sets the
        // own-vote fence before an offer can trigger process_offer.
        for(auto &v : j->votes)
            if(v.valid())
            {
                ValidateBlockRSP(v.get(), v->node_validator, route_t());
                if(v->node_validator == this_node_name && v->blockInfo.valid())
                {
                    // Set the fence only if ValidateBlockRSP actually stored
                    // this own vote after verifying its signature.
                    auto nit=slash_votes.find(this_node_name);
                    if(nit!=slash_votes.end())
                    {
                        auto kit=nit->second.find(v->key_id);
                        if(kit!=nit->second.end())
                        {
                            auto eit=kit->second.find(v->blockInfo->heart_beat->new_epoch);
                            if(eit!=kit->second.end()
                               && eit->second.count(v->blockInfo->getHash()))
                                my_block_votes[j->epoch]=v->blockInfo->getHash();
                        }
                    }
                }
            }
        // Replay the stored active offer first: on a local reload that is
        // the offer chosen before the restart, and offering it first preserves
        // the one-offer lock instead of letting hash order pick a different
        // candidate.
        {
            std::vector<REF_getter<MsgData::PushOfferREQ> > replay;
            replay.reserve(j->offers.size());
            REF_getter<MsgData::PushOfferREQ> active;
            if(j->active_offer_hash.container.size())
            {
                for(auto &o: j->offers)
                    if(o.valid() && o->getHash()==j->active_offer_hash)
                    {
                        active=o;
                        break;
                    }
            }
            if(active.valid())
                replay.push_back(active);
            for(auto &o: j->offers)
                if(o.valid() && (!active.valid() || o->getHash()!=active->getHash()))
                    replay.push_back(o);
            for(auto &o : replay)
                PushOfferREQ(o.get(), o->leader, route_t());
        }
        for(auto &ao : j->abort_offers)
            if(ao.valid())
                AbortOffer(ao.get(), NODE_id(), route_t());
        for(auto &rsp : j->abort_target_rps)
            if(rsp.valid())
            {
                AbortTargetRSP(rsp.get(), rsp->node_validator, route_t());
                if(rsp->node_validator == this_node_name)
                {
                    auto ait=abort_states.find(rsp->target_hash);
                    if(ait!=abort_states.end() && ait->second.rsps.count(this_node_name))
                        signed_abort_targets[j->epoch]=rsp->target_hash;
                }
            }

        auto &bt=l_blocks[prev_root_hash_Z()];
        // If we already had an active offer, it wins (first-offer lock).  Only
        // when no local offer exists do we adopt the stored journal choice.
        if(!bt.pushOfferREQ.valid() && j->active_offer_hash.container.size())
        {
            auto oit=bt.offers.find(j->active_offer_hash);
            if(oit!=bt.offers.end() && oit->second.valid() && oit->second->hb.valid())
            {
                bt.pushOfferREQ=oit->second;
                bt.hb_0=oit->second->hb;
            }
        }
    }
    catch(...)
    {
        loading_round_journal=was_loading;
        throw;
    }
    loading_round_journal=was_loading;
    if(!was_loading)
        persist_round_journal(false);
    return true;
}

void Node::Service::load_round_journal()
{
    MUTEX_INSPECTOR;
    if(!prev_block.valid())
        return;
    try
    {
        hour_cache_ensure();
        std::string body;
        if(!hour_cache.get_inf("round.journal", body) || body.empty())
            return;
        inBuffer in(body);
        auto id=in.get_PN();
        if(id!=msgid::RoundJournal)
        {
            logNode("RoundJournal: bad stored type %d", id);
            hour_cache.erase_inf("round.journal");
            return;
        }
        REF_getter<MsgData::Base> base=msgFactory.create(id);
        base->unpack(in);
        auto j=REF_getter<MsgData::RoundJournal>(static_cast<MsgData::RoundJournal*>(base.get()));
        if(j->prev_root != prev_root_hash_Z() || j->epoch != epoch_current())
        {
            hour_cache.erase_inf("round.journal");
            round_pin.clear();
            return;
        }
        loading_round_journal=true;
        RoundJournalREQ(j.get(), NODE_id(), route_t());
        loading_round_journal=false;
        // Persist the merged state (replayed votes/offers can have advanced it).
        journal_loaded_at=iUtils->getNow();
        persist_round_journal(true);
        logNode("RoundJournal loaded epoch=%lld offers=%zu votes=%zu abort=%zu",
                (long long)j->epoch, j->offers.size(), j->votes.size(), j->abort_offers.size());
    }
    catch(std::exception &e)
    {
        loading_round_journal=false;
        logNode("RoundJournal load error: %s", e.what());
    }
}

void Node::Service::promote_round_cache_pins()
{
    MUTEX_INSPECTOR;
    if(round_pin.empty() || !hour_cache.opened())
        return;
    for(auto &h : round_pin)
    {
        std::string body;
        if(hour_cache.get_current(h, body))
            continue;
        if(!hour_cache.get_any(h, body))
        {
            if(getenv("MTJS_DATA_TRACE"))
                logNode("cache pin: missing %s", h.c_str());
            continue;
        }
        try
        {
            hour_cache.put(h, body);
        }
        catch(std::exception &e)
        {
            logNode("cache pin: promote %s failed: %s", h.c_str(), e.what());
        }
    }
}

bool Node::Service::round_quorum(BlockMetaFull* mf,
                                  THASH_id& winner_com, bool& quorum_com,
                                  THASH_id& winner_all, bool& quorum_all)
{
    MUTEX_INSPECTOR;
    winner_com=THASH_id();
    winner_all=THASH_id();
    quorum_com=false;
    quorum_all=false;
    auto &bt=l_blocks[prev_root_hash_Z()];
    i128 max_com=i128(0);
    i128 max_all=i128(0);
    for(auto &z: bt.m_ValidateBlockCERT)
    {
        auto &c=z.second;
        if(!c.valid() || !c->blockInfo.valid() || !c->blockInfo->heart_beat.valid())
            continue;
        if(c->blockInfo->prev_root != prev_root_hash_Z()
           || c->blockInfo->heart_beat->new_epoch != epoch_current())
            continue;
        i128 stake_all=i128(0);
        i128 stake_com=i128(0);
        for(auto &n: c->node_validators)
        {
            auto st=mf->getPrevStake(n.first);
            if(mf->isMemberCommitte(n.first))
                stake_com+=st;
            stake_all+=st;
        }
        if(stake_all > max_all)
        {
            max_all=stake_all;
            winner_all=z.first;
        }
        if(stake_com > max_com)
        {
            max_com=stake_com;
            winner_com=z.first;
        }
    }
    quorum_com = mf->full_stake_committe.v
        ? (max_com*100/mf->full_stake_committe > QUORUM) : false;
    quorum_all = mf->full_stake_all.v
        ? (max_all*100/mf->full_stake_all > QUORUM) : false;
    return true;
}

void Node::Service::rebroadcast_round_stage()
{
    MUTEX_INSPECTOR;
    if(!prev_block.valid() || sync_in_progress)
        return;
    auto mf=getMetaFull();
    auto &bt=l_blocks[prev_root_hash_Z()];
    const auto now=iUtils->getNow();
    // The broadcast tree still contains nodes that just went offline.  Its
    // ACK timeout only retries the same dead branch, so while a round is
    // stalled retransmit the small stage objects directly.  Normal operation
    // keeps using the tree; deterministic tree fallback work is separate.
    const bool stalled = last_block_commit_time.v
        && (now-last_block_commit_time).v >= ROUND_DURATION;
    auto send_stage = [&](const REF_getter<MsgData::Base>& obj) {
        if(stalled)
        {
            for(auto &n: mf->vne)
                if(n.name!=this_node_name && !n.ip.empty())
                    send_NodeMsg_direct(obj, n.ip);
        }
        else
            broadcast_MsgEvent_via_broadcaster(obj, mf->tree_all_nodes);
    };

    // Repeat the committed head certificate so a returning validator can
    // start catch-up from any live peer even if the current leader already
    // sent its one-shot head certificate.
    if(!last_head_cert_broadcast.v
       || (now-last_head_cert_broadcast).v >= 2000000)
    {
        send_stage(prev_block.get());
        last_head_cert_broadcast=now;
        if(getenv("MTJS_TRACE_EVENTS"))
            logNode("round stage: rebroadcast committed head epoch=%lld",
                    (long long)prev_block->blockInfo->heart_beat->new_epoch);
    }

    // Individual votes are broadcast once when cast, and repeated until the
    // round ends.  A node that missed a tree branch can thus recover all
    // votes without fetching a journal.
    {
        auto mv=my_block_votes.find(epoch_current());
        if(mv!=my_block_votes.end()
           && (!bt.last_vote_broadcast.v || (now-bt.last_vote_broadcast).v >= 1000000))
        {
            REF_getter<MsgData::ValidateBlockRSP> my_vote;
            auto nit=slash_votes.find(this_node_name);
            if(nit!=slash_votes.end())
            {
                for(auto &kv: nit->second)
                {
                    auto eit=kv.second.find(epoch_current());
                    if(eit==kv.second.end())
                        continue;
                    auto vit=eit->second.find(mv->second);
                    if(vit!=eit->second.end() && vit->second.valid())
                    {
                        my_vote=vit->second;
                        break;
                    }
                }
            }
            if(my_vote.valid())
            {
                send_stage(my_vote.get());
                bt.last_vote_broadcast=now;
                if(getenv("MTJS_TRACE_EVENTS"))
                    logNode("round stage: rebroadcast own vote epoch=%lld block=%s",
                            (long long)epoch_current(), mv->second.str().c_str());
            }
        }
    }

    THASH_id winner_com, winner_all;
    bool quorum_com=false, quorum_all=false;
    round_quorum(mf.get(), winner_com, quorum_com, winner_all, quorum_all);
    if(quorum_com || quorum_all)
    {
        const THASH_id &winner=quorum_all ? winner_all : winner_com;
        auto it=bt.m_ValidateBlockCERT.find(winner);
        if(it==bt.m_ValidateBlockCERT.end() || !it->second.valid())
            return;
        if(!bt.last_cert_broadcast.v
           || bt.last_cert_broadcast_hash != winner
           || (now-bt.last_cert_broadcast).v >= 1000000)
        {
            send_stage(it->second.get());
            bt.last_cert_broadcast=now;
            bt.last_cert_broadcast_hash=winner;
            if(getenv("MTJS_TRACE_EVENTS"))
                logNode("round stage: broadcast BlockCERT %s committee=%d full=%d",
                        winner.str().c_str(), (int)quorum_com, (int)quorum_all);
        }
        return;
    }
    if(bt.stage_cert.valid())
    {
        if(!bt.last_cert_broadcast.v
           || bt.last_cert_broadcast_hash != bt.stage_cert->getHash()
           || (now-bt.last_cert_broadcast).v >= 1000000)
        {
            send_stage(bt.stage_cert.get());
            bt.last_cert_broadcast=now;
            bt.last_cert_broadcast_hash=bt.stage_cert->getHash();
            if(getenv("MTJS_TRACE_EVENTS"))
                logNode("round stage: rebroadcast received BlockCERT %s",
                        bt.stage_cert->getHash().str().c_str());
        }
        return;
    }
    if(bt.pushOfferREQ.valid()
       && (!bt.last_offer_broadcast.v || (now-bt.last_offer_broadcast).v >= 1000000))
    {
        send_stage(bt.pushOfferREQ.get());
        bt.last_offer_broadcast=now;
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
    if(prev_block.valid() && !sync_in_progress)
    {
        rebroadcast_round_stage();
    }
    if(mf->leader().name==this_node_name)
    {
        auto &bt=l_blocks[prev_root_hash_Z()];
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

