#include "nodeService.h"
#include "tools_mt.h"
#include "QUORUM.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"
#include "md/md_Abort.h"
#include "cells.h"

using namespace MsgData;

namespace
{
bool abort_target_is_current(const REF_getter<MsgData::AbortTarget>& target,
                             const REF_getter<MsgData::ValidateBlockCERT>& prev)
{
    if(!target.valid())
        return false;
    if(target->prev_root != (prev.valid() ? prev->blockInfo->new_root_hash1 : THASH_id()))
        return false;
    if(target->new_epoch != (prev.valid() ? prev->blockInfo->heart_beat->new_epoch + 1 : 0))
        return false;
    if(prev.valid() && target->head_block_hash != prev->blockInfo->getHash())
        return false;
    return true;
}
}

REF_getter<MsgData::AbortTarget> Node::Service::make_abort_target()
{
    MUTEX_INSPECTOR;
    auto t=new MsgData::AbortTarget();
    t->prev_root=prev_root_hash_Z();
    t->new_epoch=epoch_current();
    t->head_block_hash=prev_block.valid() ? prev_block->blockInfo->getHash() : THASH_id();

    // Empty transition is a pure function of base state and epoch.  Use the
    // previous block timestamp so all nodes compute the same root.
    root=getRoot(db_state.get(), prev_block);
    db_to_save_Z.clear();
    local_deletes.clear();
    TIME_mks ts;
    if(prev_block.valid())
        ts=prev_block->blockInfo->heart_beat->block_timestamp;
    REF_getter<MsgData::HeartBeatREQ> hb=new MsgData::HeartBeatREQ(
            t->prev_root, t->new_epoch, ts, 0, t->head_block_hash);
    b_params b;
    b.meta=getMetaFull();
    b.hb=hb;
    b.att_data=new MsgData::attachment_data;
    MsgData::TxCollection txs;
    t->new_root=execute_block(b,hb,&txs);

    db_to_save_Z.clear();
    local_deletes.clear();
    root=getRoot(db_state.get(), prev_block);
    return t;
}

bool Node::Service::verify_abort_evidence(const REF_getter<MsgData::AbortEvidence>& ev,
                                          const REF_getter<MsgData::AbortTarget>& target,
                                          BlockMetaFull* mf)
{
    MUTEX_INSPECTOR;
    if(!ev.valid() || !target.valid() || !mf)
        return false;
    if(ev->prev_root != target->prev_root || ev->new_epoch != target->new_epoch)
        return false;
    if(ev->block_votes.size() < 2)
        return false;

    std::map<THASH_id,std::set<NODE_id>> support;
    std::set<NODE_id> voters;
    for(auto &v : ev->block_votes)
    {
        if(!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
            return false;
        if(v->blockInfo->prev_root != target->prev_root)
            return false;
        if(v->blockInfo->heart_beat->prev_root_hash_1 != target->prev_root)
            return false;
        if(v->blockInfo->heart_beat->new_epoch != target->new_epoch)
            return false;
        auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), v->node_validator);
        if(!nd.valid() || v->key_id >= nd->bls_keys_count())
            return false;
        if(!v->verify(nd->get_bls_key(v->key_id)))
            return false;
        support[v->blockInfo->getHash()].insert(v->node_validator);
        voters.insert(v->node_validator);
    }
    if(support.size() < 2)
        return false;

    i128 full=mf->full_stake_all;
    if(full <= 0)
        return false;
    i128 voted_stake=i128(0);
    for(auto &n : voters)
    {
        auto it=mf->prev_stakes.find(n);
        if(it==mf->prev_stakes.end())
            return false;
        voted_stake+=it->second;
    }
    if(voted_stake > full)
        return false;
    i128 U=full-voted_stake;

    // Even an unseen candidate could get all uncast stake.
    if(U * 100 > i128(QUORUM) * full)
        return false;

    for(auto &z : support)
    {
        i128 S=i128(0);
        for(auto &n : z.second)
        {
            auto it=mf->prev_stakes.find(n);
            if(it==mf->prev_stakes.end())
                return false;
            S+=it->second;
        }
        if((S + U) * 100 > i128(QUORUM) * full)
            return false;
    }
    return true;
}

bool Node::Service::verify_abort_cert(const REF_getter<MsgData::AbortTargetCERT>& cert,
                                      BlockMetaFull* mf)
{
    MUTEX_INSPECTOR;
    if(!cert.valid() || !cert->target.valid() || !cert->evidence.valid() || !mf)
        return false;
    if(cert->nodes.empty())
        return false;
    if(!verify_abort_evidence(cert->evidence, cert->target, mf))
        return false;

    i128 stake=i128(0);
    std::vector<blst_cpp::PublicKey> pks;
    for(auto &z : cert->nodes)
    {
        auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), z.first);
        if(!nd.valid() || z.second >= nd->bls_keys_count())
            return false;
        auto it=mf->prev_stakes.find(z.first);
        if(it==mf->prev_stakes.end())
            return false;
        stake+=it->second;
        pks.push_back(nd->get_bls_key(z.second));
    }
    if(stake * 100 <= i128(QUORUM) * mf->full_stake_all)
        return false;
    return cert->agg_sig.verify(pks, MsgData::AbortTargetRSP::signHash(cert->target->getHash()).container);
}

bool Node::Service::verify_abort_block_cert(const REF_getter<MsgData::ValidateBlockCERT>& lc,
                                            BlockMetaFull* mf)
{
    MUTEX_INSPECTOR;
    if(!lc.valid() || !lc->abort_cert.valid() || !lc->blockInfo.valid() || !mf)
        return false;
    auto cert=lc->abort_cert;
    auto target=cert->target;
    if(!target.valid())
        return false;
    if(!verify_abort_cert(cert, mf))
        return false;
    auto bi=lc->blockInfo;
    if(!bi->heart_beat.valid())
        return false;
    if(bi->prev_root != target->prev_root || bi->new_root_hash1 != target->new_root)
        return false;
    if(bi->heart_beat->new_epoch != target->new_epoch)
        return false;
    if(bi->heart_beat->prev_root_hash_1 != target->prev_root)
        return false;
    if(bi->heart_beat->head_block_hash != target->head_block_hash)
        return false;
    if(bi->offer_hash != target->getHash() || bi->offer_cert_hash != cert->getHash())
        return false;
    if(bi->att_data_hash.container.size()!=0)
        return false;
    return true;
}

REF_getter<MsgData::ValidateBlockCERT> Node::Service::make_abort_block_cert(
        const REF_getter<MsgData::AbortTargetCERT>& cert)
{
    MUTEX_INSPECTOR;
    auto target=cert->target;
    TIME_mks ts;
    if(prev_block.valid())
        ts=prev_block->blockInfo->heart_beat->block_timestamp;
    REF_getter<MsgData::HeartBeatREQ> hb=new MsgData::HeartBeatREQ(
            target->prev_root,target->new_epoch,ts,0,target->head_block_hash);
    REF_getter<MsgData::BlockInfo> bi=new MsgData::BlockInfo(
            target->new_root, THASH_id(), target->getHash(), target->prev_root,
            hb, cert->getHash());
    REF_getter<MsgData::ValidateBlockCERT> lc=new MsgData::ValidateBlockCERT();
    lc->blockInfo=bi;
    lc->abort_cert=cert;
    lc->node_validators=cert->nodes;
    // This field is not used for abort-block verification (verify_block_cert
    // sees abort_cert), but ValidateBlockCERT::getBuffer() serializes it and
    // AggregateSignature refuses an empty value.  Reuse the target certificate
    // aggregate so the abort block can be persisted as ...last_block....
    lc->agg_sig=cert->agg_sig;
    return lc;
}

bool Node::Service::prepare_abort_state(const REF_getter<MsgData::AbortTarget>& target)
{
    MUTEX_INSPECTOR;
    if(!abort_target_is_current(target, prev_block))
        return false;
    root=getRoot(db_state.get(), prev_block);
    db_to_save_Z.clear();
    local_deletes.clear();
    TIME_mks ts;
    if(prev_block.valid())
        ts=prev_block->blockInfo->heart_beat->block_timestamp;
    REF_getter<MsgData::HeartBeatREQ> hb=new MsgData::HeartBeatREQ(
            target->prev_root,target->new_epoch,ts,0,target->head_block_hash);
    b_params b;
    b.meta=getMetaFull();
    b.hb=hb;
    b.att_data=new MsgData::attachment_data;
    MsgData::TxCollection txs;
    auto nr=execute_block(b,hb,&txs);
    if(nr != target->new_root)
    {
        logNode("abort: empty transition root %s != target %s",
                nr.str().c_str(), target->new_root.str().c_str());
        db_to_save_Z.clear();
        local_deletes.clear();
        root=getRoot(db_state.get(), prev_block);
        return false;
    }
    return true;
}

void Node::Service::commit_abort_target(const REF_getter<MsgData::AbortTargetCERT>& cert)
{
    MUTEX_INSPECTOR;
    if(!cert.valid() || !cert->target.valid())
        return;
    auto mf=getMetaFull();
    if(!abort_target_is_current(cert->target, prev_block))
        return;
    if(!verify_abort_cert(cert, mf.get()))
    {
        logNode("abort: cert verify failed");
        return;
    }
    if(!prepare_abort_state(cert->target))
        return;
    auto lc=make_abort_block_cert(cert);
    REF_getter<MsgData::attachment_data> att=new MsgData::attachment_data;
    logNode("abort: commit target epoch=%lld root=%s",
            (long long)cert->target->new_epoch, cert->target->new_root.str().c_str());
    commitFinalBlock(lc, att);
}

void Node::Service::maybe_create_abort_offer()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    int64_t epoch=epoch_current();
    if(signed_abort_targets.count(epoch))
        return;
    if(journal_loaded_at.v)
    {
        const auto age=(iUtils->getNow() - journal_loaded_at).v;
        if(age < ROUND_DURATION)
        {
            const double wait_sec=(ROUND_DURATION - age) / 1000000.0;
            sendEvent(ServiceEnum::Timer,
                      new timerEvent::ResetAlarm(timers::ALARM_VALIDATE_BLOCK_END,
                                                 NULL,NULL,wait_sec,this));
            return;
        }
    }

    REF_getter<MsgData::AbortEvidence> ev=new MsgData::AbortEvidence();
    ev->prev_root=prev_root_hash_Z();
    ev->new_epoch=epoch;
    std::set<THASH_id> seen;
    for(auto &nv : slash_votes)
        for(auto &ver : nv.second)
            for(auto &ep : ver.second)
            {
                if(ep.first != epoch)
                    continue;
                for(auto &hb : ep.second)
                {
                    auto &v=hb.second;
                    if(!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
                        continue;
                    if(v->blockInfo->prev_root != ev->prev_root
                       || v->blockInfo->heart_beat->prev_root_hash_1 != ev->prev_root
                       || v->blockInfo->heart_beat->new_epoch != epoch)
                        continue;
                    if(!seen.insert(v->getHash()).second)
                        continue;
                    ev->block_votes.push_back(v);
                }
            }
    if(ev->block_votes.size() < 2)
        return;

    // Check the no-quorum condition before touching the pending state.
    REF_getter<MsgData::AbortTarget> dummy=new MsgData::AbortTarget();
    dummy->prev_root=ev->prev_root;
    dummy->new_epoch=ev->new_epoch;
    dummy->head_block_hash=prev_block.valid()?prev_block->blockInfo->getHash():THASH_id();
    if(!verify_abort_evidence(ev,dummy,mf.get()))
        return;

    auto target=make_abort_target();
    if(!abort_target_is_current(target,prev_block))
        return;
    if(!verify_abort_evidence(ev,target,mf.get()))
        return;
    if(abort_offers_sent.count(target->getHash()))
        return;
    if(abort_states.count(target->getHash()))
        return;

    REF_getter<MsgData::AbortOffer> offer=new MsgData::AbortOffer();
    offer->target=target;
    offer->evidence=ev;
    abort_offers_sent.insert(target->getHash());
    abort_state_t &st=abort_states[target->getHash()];
    st.target=target;
    st.evidence=ev;
    broadcast_MsgEvent_via_broadcaster(offer.get(), mf->tree_all_nodes);
    sign_abort_target(offer);
}

bool Node::Service::sign_abort_target(const REF_getter<MsgData::AbortOffer>& offer)
{
    MUTEX_INSPECTOR;
    if(!offer.valid() || !offer->target.valid() || !offer->evidence.valid())
        return false;
    auto mf=getMetaFull();
    if(!abort_target_is_current(offer->target, prev_block))
        return false;
    if(!verify_abort_evidence(offer->evidence, offer->target, mf.get()))
        return false;
    int64_t epoch=offer->target->new_epoch;
    auto kid=my_bls_key_id();
    if(!kid)
    {
        logNode("abort: my bls key not found");
        return false;
    }
    if(!abort_target_begin(epoch, offer->target))
        return false;
    auto &st=abort_states[offer->target->getHash()];
    if(!st.target.valid())
    {
        st.target=offer->target;
        st.evidence=offer->evidence;
    }
    REF_getter<MsgData::AbortTargetRSP> rsp=new MsgData::AbortTargetRSP();
    rsp->target_hash=offer->target->getHash();
    rsp->node_validator=this_node_name;
    rsp->key_id=*kid;
    rsp->sign(my_sk_bls);
    // Aggregate locally first; AbortTargetRSP persists the journal entry before
    // the signature reaches peers (broadcast may not loop back to self).
    AbortTargetRSP(rsp.get(), this_node_name, route_t());
    broadcast_MsgEvent_via_broadcaster(rsp.get(), mf->tree_all_nodes);
    return true;
}

bool Node::Service::AbortOffer(const MsgData::AbortOffer* r, const NODE_id &src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    if(!r->target.valid() || !r->evidence.valid())
        return true;
    if(!abort_target_is_current(r->target,prev_block))
        return true;
    auto mf=getMetaFull();
    if(!verify_abort_evidence(r->evidence, r->target, mf.get()))
    {
        logNode("AbortOffer: evidence invalid");
        return true;
    }
    auto fresh=make_abort_target();
    if(fresh->getHash()!=r->target->getHash())
    {
        logNode("AbortOffer: target new_root/head mismatch");
        return true;
    }
    auto target_hash=r->target->getHash();
    auto &st=abort_states[target_hash];
    if(!st.target.valid())
    {
        st.target=r->target;
        st.evidence=r->evidence;
    }
    // persist_round_journal(false);
    REF_getter<MsgData::AbortOffer> offer(r);
    sign_abort_target(offer);
    return true;
}

bool Node::Service::AbortTargetRSP(const MsgData::AbortTargetRSP* r, const NODE_id &src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    auto it0=abort_states.find(r->target_hash);
    if(it0==abort_states.end())
        return true;
    auto &st=it0->second;
    if(!st.target.valid() || !st.evidence.valid())
        return true;
    if(!abort_target_is_current(st.target,prev_block))
        return true;
    auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), r->node_validator);
    if(!nd.valid() || r->key_id >= nd->bls_keys_count())
        return true;
    if(!r->verify(nd->get_bls_key(r->key_id)))
        return true;
    // Keep the signed RSP itself for restart/recovery, not only the aggregate.
    st.rsps[r->node_validator]=REF_getter<MsgData::AbortTargetRSP>(r);
    if(r->node_validator==this_node_name && st.target.valid())
        slot_put(st.target->new_epoch,"my_abort_signature",r);
    // persist_round_journal(r->node_validator == this_node_name);
    if(st.nodes.count(r->node_validator))
        return true;
    st.nodes.insert({r->node_validator,r->key_id});
    st.agg_sig.add(r->sig);

    auto mf=getMetaFull();
    i128 stake=i128(0);
    for(auto &z: st.nodes)
    {
        auto it=mf->prev_stakes.find(z.first);
        if(it!=mf->prev_stakes.end())
            stake+=it->second;
    }
    if(stake * 100 <= i128(QUORUM) * mf->full_stake_all)
        return true;
    if(st.cert_sent)
        return true;
    st.cert_sent=true;
    REF_getter<MsgData::AbortTargetCERT> cert=new MsgData::AbortTargetCERT();
    cert->target=st.target;
    cert->evidence=st.evidence;
    cert->nodes=st.nodes;
    cert->agg_sig=st.agg_sig;
    if(!verify_abort_cert(cert,mf.get()))
    {
        logNode("AbortTargetCERT: local aggregate verify failed");
        return true;
    }
    broadcast_MsgEvent_via_broadcaster(cert.get(), mf->tree_all_nodes);
    commit_abort_target(cert);
    return true;
}

bool Node::Service::AbortTargetCERT(const MsgData::AbortTargetCERT* r, const NODE_id &src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    if(!r->target.valid() || !r->evidence.valid())
        return true;
    if(!abort_target_is_current(r->target,prev_block))
        return true;
    auto mf=getMetaFull();
    if(!verify_abort_cert(REF_getter<MsgData::AbortTargetCERT>(r),mf.get()))
    {
        logNode("AbortTargetCERT: verify failed");
        return true;
    }
    commit_abort_target(REF_getter<MsgData::AbortTargetCERT>(r));
    return true;
}

bool Node::Service::has_current_block_votes()
{
    MUTEX_INSPECTOR;
    const THASH_id base=prev_root_hash_Z();
    const int64_t epoch=epoch_current();
    for(auto &nv : slash_votes)
        for(auto &ver : nv.second)
            for(auto &ep : ver.second)
            {
                if(ep.first != epoch)
                    continue;
                for(auto &hb : ep.second)
                {
                    auto &v=hb.second;
                    if(!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
                        continue;
                    if(v->blockInfo->prev_root == base
                       && v->blockInfo->heart_beat->prev_root_hash_1 == base
                       && v->blockInfo->heart_beat->new_epoch == epoch)
                        return true;
                }
            }
    return false;
}

bool Node::Service::block_vote_begin(int64_t epoch, const REF_getter<MsgData::BlockInfo>& bi)
{
    MUTEX_INSPECTOR;
    if(!bi.valid())
        return false;
    if(my_block_votes.count(epoch))
        return false;
    try
    {
        hour_cache_ensure();
        std::string abort_body;
        if(hour_cache.get_inf("voted.abort."+std::to_string(epoch), abort_body))
            return false;
        std::string key="voted.block."+std::to_string(epoch);
        std::string body;
        if(hour_cache.get_inf(key, body))
        {
            inBuffer in(body);
            REF_getter<MsgData::BlockInfo> old=new MsgData::BlockInfo();
            old->unpack2(in);
            if(old->getHash()!=bi->getHash())
                logNode("block_vote_begin: epoch=%lld already voted %s, new %s",
                        (long long)epoch, old->getHash().str().c_str(),
                        bi->getHash().str().c_str());
            return false;
        }
        hour_cache.put_inf(key, bi->getBuffer());
    }
    catch(std::exception &e)
    {
        logNode("block_vote_begin: cache error %s", e.what());
        return false;
    }
    my_block_votes[epoch]=bi->getHash();
    return true;
}

bool Node::Service::abort_target_begin(int64_t epoch, const REF_getter<MsgData::AbortTarget>& target)
{
    MUTEX_INSPECTOR;
    if(!target.valid())
        return false;
    try
    {
        hour_cache_ensure();
        std::string key="voted.abort."+std::to_string(epoch);
        std::string body;
        if(hour_cache.get_inf(key, body))
        {
            inBuffer in(body);
            REF_getter<MsgData::AbortTarget> old=new MsgData::AbortTarget();
            old->unpack2(in);
            if(old->getHash()!=target->getHash())
                logNode("abort_target_begin: epoch=%lld already signed abort target %s, new %s",
                        (long long)epoch, old->getHash().str().c_str(),
                        target->getHash().str().c_str());
            return false;
        }
        hour_cache.put_inf(key, target->getBuffer());
    }
    catch(std::exception &e)
    {
        logNode("abort_target_begin: cache error %s", e.what());
        return false;
    }
    signed_abort_targets[epoch]=target->getHash();
    return true;
}
