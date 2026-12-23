#include "md/md_SlashEvidence.h"
#include "nodeService.h"
#include "tools_mt.h"
#include "s_ed.h"
#include <cctype>
#include <algorithm>
#include "md_BlockCERT.h"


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


bool Node::Service::GetTxRSP(const MsgData::GetTxRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;
    logNode("GetTxRSP:");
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
    auto mf=getMetaFull();
    auto cur_hb=slot_hb(epoch_current());
    const bool current = cur_hb.valid() && !r->hb_hash.container.empty()
        && cur_hb->getHash()==r->hb_hash;
    if(current)
        hb_blocks[r->hb_hash].tx_responded.insert(src_node);

    // Post-consensus mini-debounce: reset on every answer for the current HB.
    if(current && mf->leader().name==this_node_name)
        sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_TX_DEBOUNCE,NULL,NULL,0.5,this));
    
    XPASS;
    return true;
}

void Node::Service::ALARM_BLOCK_START_END()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(mf->leader().name!=this_node_name)
        return;
    const int64_t ep=epoch_current();
    if(slot_offer(ep).valid())
        return;
    if(has_current_block_votes())
        return;
    auto hb=slot_hb(ep);
    if(!hb.valid())
    {
        logNode("ALARM_BLOCK_START_END: no hb");
        return;
    }
    if(!tx_quorum_reached(hb->getHash()))
    {
        DBG(logNode("ALARM_BLOCK_START_END: wait tx quorum for hb=%s",
                    hb->getHash().str().c_str()));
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
                data_cache_add(txA->getHash(),txA.get());
                data_cache_add(txB->getHash(),txB.get());

                REF_getter<MsgData::PushOfferREQ> offerA=new MsgData::PushOfferREQ;
                offerA->hb=hb;
                offerA->leader=this_node_name;
                offerA->txs_hash=txA->getHash();
                offerA->leader_ed_key_id=*ekid;
                offerA->leader_sig=sign_ed(my_sk_ed, offerA->getSignHash().container);

                REF_getter<MsgData::PushOfferREQ> offerB=new MsgData::PushOfferREQ;
                offerB->hb=hb;
                // Same HB, but the deprecated v1 field makes the signed
                // content distinct even when both tx collections are empty.
                // This is a test-only leader-equivocation hook; receivers do
                // not require the field to be empty.
                offerB->blockStartCERT_hash=hb->getHash();
                offerB->leader=this_node_name;
                offerB->txs_hash=txB->getHash();
                offerB->leader_ed_key_id=*ekid;
                offerB->leader_sig=sign_ed(my_sk_ed, offerB->getSignHash().container);

                // Every validator needs both collections when it gets its
                // candidate; both are content-addressed and harmless.
                broadcast_MsgEvent_via_broadcaster(txA.get(),mf->tree_all_nodes);
                broadcast_MsgEvent_via_broadcaster(txB.get(),mf->tree_all_nodes);

                slot_put(ep,"offer",offerA);
                TreeNode treeA=buildTree(groupA);
                TreeNode treeB=buildTree(groupB);
                broadcast_MsgEvent_via_broadcaster(offerA.get(),treeA);
                broadcast_MsgEvent_via_broadcaster(offerB.get(),treeB);
                logNode("byzantine_double_offer: A=%zu B=%zu commA=%zu commB=%zu txA=%zu",
                        groupA.size(),groupB.size(),
                        (size_t)std::count_if(groupA.begin(),groupA.end(),[&](const NodeElement& n){return mf->committe_members.count(n.name)>0;}),
                        (size_t)std::count_if(groupB.begin(),groupB.end(),[&](const NodeElement& n){return mf->committe_members.count(n.name)>0;}),
                        txA->txs.size());
                local_round(ep).last_offer_broadcast=iUtils->getNow();
                if(mf->isMemberCommitte(this_node_name))
                    process_offer(offerA,hb);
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
    offer->hb=hb;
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
    slot_put(ep,"offer",offer);
    broadcast_MsgEvent_via_broadcaster(offer.get(),mf->tree_all_nodes);
    local_round(ep).last_offer_broadcast=iUtils->getNow();

    // The leader executes its own offer immediately.  Followers execute on
    // PushOfferREQ/TxCollection; local round state prevents a second execution.
    if(mf->isMemberCommitte(this_node_name))
        process_offer(offer, hb);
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
    auto bc=slot_blockcert(epoch_current());
    i128 max_com=i128(0);
    i128 max_all=i128(0);
    if(bc.valid())
    for(auto &z: bc->m_ValidateBlockCERT)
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
    if(sync_in_progress)
        return;
    auto mf=getMetaFull();
    const int64_t ep=epoch_current();
    auto &rl=local_round(ep);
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
    if(prev_block.valid()
       && (!last_head_cert_broadcast.v
           || (now-last_head_cert_broadcast).v >= 2000000))
    {
        send_stage(prev_block.get());
        last_head_cert_broadcast=now;
        if(getenv("MTJS_TRACE_EVENTS"))
            logNode("round stage: rebroadcast committed head epoch=%lld",
                    (long long)prev_block->blockInfo->heart_beat->new_epoch);
    }

    // Own vote is persisted in the height slot, so it survives a restart and
    // can be repeated without a vote journal.
    {
        auto my_vote=slot_get_as<MsgData::ValidateBlockRSP>(ep,"my_block_signature",msgid::ValidateBlockRSP);
        if(my_vote.valid()
           && (!rl.last_vote_broadcast.v || (now-rl.last_vote_broadcast).v >= 1000000))
        {
            send_stage(my_vote.get());
            rl.last_vote_broadcast=now;
            if(getenv("MTJS_TRACE_EVENTS"))
                logNode("round stage: rebroadcast own vote epoch=%lld block=%s",
                        (long long)ep, my_vote->blockInfo.valid()
                            ? my_vote->blockInfo->getHash().str().c_str() : "(none)");
        }
    }

    // Normal operation: only the leader repeats the active offer/BlockCERT
    // map.  Nonleaders still repeat their own vote and the committed head
    // cert; when the round is demonstrably stalled they also publish their
    // local map/offer so a withholding leader cannot block recovery.
    const bool is_leader=(mf->leader().name==this_node_name);
    if(!is_leader && !stalled)
        return;
    auto bc=slot_blockcert(ep);
    THASH_id winner_com, winner_all;
    bool quorum_com=false, quorum_all=false;
    round_quorum(mf.get(), winner_com, quorum_com, winner_all, quorum_all);
    if(bc.valid() && (quorum_com || quorum_all))
    {
        const THASH_id &winner=quorum_all ? winner_all : winner_com;
        if(!rl.last_cert_broadcast.v
           || rl.last_cert_broadcast_hash != winner
           || (now-rl.last_cert_broadcast).v >= 1000000)
        {
            // The map is the stage proof: it carries every candidate and every
            // signer the node knows.  A full certificate inside it is final.
            send_stage(bc.get());
            rl.last_cert_broadcast=now;
            rl.last_cert_broadcast_hash=winner;
            if(getenv("MTJS_TRACE_EVENTS"))
                logNode("round stage: broadcast BlockCERT map winner=%s committee=%d full=%d",
                        winner.str().c_str(), (int)quorum_com, (int)quorum_all);
        }
        return;
    }
    auto offer=slot_offer(ep);
    if(offer.valid()
       && (!rl.last_offer_broadcast.v || (now-rl.last_offer_broadcast).v >= 1000000))
    {
        send_stage(offer.get());
        rl.last_offer_broadcast=now;
    }
}
bool Node::Service::has_committe_quorum(BlockMetaFull* mf, MsgData::BlockCERT *bs)
{
    THASH_id winner_com;
    bool quorum_committe=false;
    i128 max_com=i128(0);
    for(auto &z: bs->m_ValidateBlockCERT)
    {
        auto &c=z.second;
        if(!c.valid() || !c->blockInfo.valid() || !c->blockInfo->heart_beat.valid())
            continue;
        if(c->blockInfo->prev_root != prev_root_hash_Z()
           || c->blockInfo->heart_beat->new_epoch != epoch_current())
            continue;
        i128 stake_com=i128(0);
        for(auto &n: c->node_validators)
        {
            auto st=mf->getPrevStake(n.first);
            if(mf->isMemberCommitte(n.first))
                stake_com+=st;
        }
        if(stake_com > max_com)
        {
            max_com=stake_com;
            winner_com=z.first;
        }
    }
    return mf->full_stake_committe.v
        && (max_com*100/mf->full_stake_committe > QUORUM);
}
bool Node::Service::HeartBeatREQ(const MsgData::HeartBeatREQ* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    if(!r)
        return true;
    auto mf=getMetaFull();
    const int64_t ep=epoch_current();

    // Future HB: this node is behind.  Do not check against its stale local
    // leader/offer first.  The head certificate is either for the current
    // active height (commit it if it is full) or for a still future height
    // (start head-cert sync).
    auto consider_head = [this, src_node](const REF_getter<MsgData::ValidateBlockCERT>& hc) {
        if(!hc.valid() || !hc->blockInfo.valid() || !hc->blockInfo->heart_beat.valid())
            return;
        const int64_t e=epoch_current();
        if(hc->blockInfo->heart_beat->new_epoch == e
           && hc->blockInfo->prev_root == prev_root_hash_Z())
        {
            data_cache_add(hc->getHash(),hc);
            merge_blockcert_cert(e,hc);
            ensure_cached_cert_progress();
            return;
        }
        if(hc->blockInfo->heart_beat->new_epoch > e)
        {
            head_certs[src_node]=hc;
            sendEvent(ServiceEnum::Timer,
                      new timerEvent::ResetAlarm(timers::ALARM_SYNC_REQUIRED,NULL,NULL,0.2,this));
        }
    };
    if(r->new_epoch > ep)
    {
        if(r->head_block_cert.container.empty())
            return true;
        auto cached=data_cache_get(r->head_block_cert);
        auto *hc=dynamic_cast<MsgData::ValidateBlockCERT*>(cached.get());
        if(hc)
        {
            consider_head(REF_getter<MsgData::ValidateBlockCERT>(hc));
            return true;
        }
        auto ip=mf->getIP(src_node);
        if(!ip || ip->empty())
            return true;
        for(auto &z: dl_tasks)
            if(z.second.need == r->head_block_cert)
                return true;
        const THASH_id head_hash=r->head_block_cert;
        async_dl(head_hash, *ip, [this,head_hash,consider_head](bool ok)->void {
            if(!ok)
                return;
            auto p=data_cache_get(head_hash);
            auto *c=dynamic_cast<MsgData::ValidateBlockCERT*>(p.get());
            if(c)
                consider_head(REF_getter<MsgData::ValidateBlockCERT>(c));
        });
        return true;
    }
    if(r->new_epoch < ep)
        return true; // stale

    // Same height must use the same base.  At genesis both are empty/zero.
    if(r->prev_root_hash_1 != prev_root_hash_Z()
       || r->new_epoch != ep)
        return true;
    if(!can_validate(REF_getter<MsgData::HeartBeatREQ>(const_cast<MsgData::HeartBeatREQ*>(r))))
        return true;

    // An offer freezes the HB for the height; ignore any later HB.  This is
    // also the receiver-side rule for a leader that keeps broadcasting HB.
    if(slot_offer(ep).valid())
        return true;

    if(mf->leader().name!=src_node)
        return true;

    auto hb=slot_hb(ep);
    bool need_reply_tx=false;
    if(hb.valid())
    {
        if(hb->new_epoch != r->new_epoch
           || hb->prev_root_hash_1 != r->prev_root_hash_1
           || hb->block_timestamp != r->block_timestamp
           || hb->head_block_cert != r->head_block_cert)
            return true;
        if(r->round < hb->round)
            return true;
        if(r->round == hb->round)
            return true;
        need_reply_tx=true;
    }
    else
    {
        hb=r;
        need_reply_tx=true;
    }
    if(need_reply_tx)
    {
        slot_put(ep,"hb",r);
        REF_getter<MsgData::GetTxRSP> tt=new MsgData::GetTxRSP();
        tt->hb_hash=r->getHash();
        for(auto& z: transaction_pool)
            tt->trs.push_back(z.second);
        if(auto ip=mf->getIP(src_node))
            send_NodeMsg_direct(tt.get(), *ip);
        else
            pass_NodeMsgRSP(tt.get(), route);
    }
    return true;
}

void Node::Service::refresh_leader_tx_state(const REF_getter<MsgData::HeartBeatREQ>& hb)
{
    if(!hb.valid())
        return;
    const THASH_id h=hb->getHash();
    bool changed=false;
    if(leader_hb_hash.container.empty() || leader_hb_hash != h)
    {
        hb_blocks.clear();
        leader_hb_hash=h;
        changed=true;
    }
    bool first=hb_blocks[h].tx_responded.insert(this_node_name).second;
    if(changed || first)
        sendEvent(ServiceEnum::Timer,
                  new timerEvent::ResetAlarm(timers::ALARM_TX_DEBOUNCE,NULL,NULL,0.5,this));
}

void Node::Service::TIMER_BLOCK_START()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    int64_t ep=epoch_current();
    if(getenv("MTJS_TRACE_EVENTS"))
        logNode("[TRACE] TIMER_BLOCK_START round=%d leader=%s me=%s is_leader=%d epoch=%lld",
                mf->round, mf->leader().name.container.c_str(), this_node_name.container.c_str(),
                (int)(mf->leader().name==this_node_name), (long long)ep);

    // All nodes repeat the committed head, their own vote, a BlockCERT map
    // that has reached quorum, or the active offer.  This is what lets a node
    // that missed the original broadcast recover without a journal fanout.
    if(!sync_in_progress)
    {
        ensure_cached_cert_progress();
        // ensure_cached_cert_progress() may have committed a full
        // certificate; recompute the active height before using slots.
        mf=getMetaFull();
        ep=epoch_current();
        // A node that restarted with the active offer in its height cache must
        // be able to execute/vote without waiting for a fresh PushOffer.
        auto cached_offer=slot_offer(ep);
        if(cached_offer.valid() && mf->isMemberCommitte(this_node_name)
           && !local_round(ep).processed
           && !cached_offer->txs_hash.container.empty()
           && data_cache_get(cached_offer->txs_hash).valid())
            process_offer(cached_offer, cached_offer->hb);
        rebroadcast_round_stage();
    }

    if(mf->leader().name!=this_node_name)
        return;

    auto blockcert=slot_blockcert(ep);
    if(blockcert.valid() && has_committe_quorum(mf.get(), blockcert.get()))
    {
        // A committee certificate already exists.  Never send HB over it.
        // The map is repeated by rebroadcast_round_stage().
    }
    else if(slot_offer(ep).valid())
    {
        // Offer freezes the HB.  The leader only repeats the offer.
    }
    else
    {
        auto hb=slot_hb(ep);
        if(!hb.valid())
        {
            THASH_id bh;
            if(prev_block.valid())
                bh=prev_block->getHash();
            hb=new MsgData::HeartBeatREQ(prev_root_hash_Z(), ep, iUtils->getNow(),
                                         mf->round, bh);
            slot_put(ep,"hb",hb);
        }
        else if(hb->round != mf->round)
        {
            hb->round=mf->round;
            slot_put(ep,"hb",hb);
        }
        if(hb.valid())
        {
            refresh_leader_tx_state(hb);
            broadcast_MsgEvent_via_broadcaster(hb.get(), mf->tree_all_nodes);
        }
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

void Node::Service::ALARM_TX_DEBOUNCE()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(mf->leader().name!=this_node_name)
        return;
    auto hb=slot_hb(epoch_current());
    if(!hb.valid() || !tx_quorum_reached(hb->getHash()))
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
