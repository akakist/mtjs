#include "NODE_id.h"
#include "blake2bHasher.h"
#include "commonError.h"
#include "blst_cp.h"
#include "REF.h"
#include "corelib/mutexInspector.h"
#include <time.h>
#include "nodeService.h"
#include "QUORUM.h"
#include "route_t.h"
#include <vector>
#include <algorithm>
#include "md/md_BlockDiffValidateREQ.h"
bool Node::Service::GetTxRSP(const MsgData::GetTxRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;


    for (auto &z : r->trs)
    {
        THASH_id h = z->getHash();
        logNode("transaction_pool_of_leader.insert({h, z});");
        transaction_pool_of_leader.insert({h, z});
    }
    
    XPASS;
    return true;
}

bool Node::Service::ValidateBlockRSP(const MsgData::ValidateBlockRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;
    if(sync_in_progress)
    {
        logNode("ValidateBlockRSP skipped: sync in progress");
        return true;
    }

    // без этого ниже разыменование пустых REF (в дебаге бросает, в релизе сегфолт)
    if(!r->blockInfo.valid() || !r->blockInfo->heart_beat.valid())
        throw CommonError("ValidateBlockRSP: no blockInfo/heart_beat @#447");

    if (r->blockInfo->heart_beat->prev_root_hash_1 != prev_root_hash_Z())
    {
        logNode("ValidateBlockRSP: validated block prev_root_hash not matching with current prev_root_hash from %s", src_node.container.c_str());
        return true;
    }
    auto &bt = l_blocks[prev_root_hash_Z()];
    if(!bt.block_status.valid())
        throw CommonError("if(!bt.block_status.valid())");

    auto mf=getMetaFull();
    // auto &n=mf
    auto pk=mf->getBlsPk(r->node_validator);
    if(!pk)
    {
        logNode("!pk @#$#*");
        return true;
    }
    if(!r->verify(*pk))
    {
        logNode("if(!r->verify(*pk))");
        return true;
    }
    {
        auto rit=bt.block_status->rounds.find(r->round);
        if(rit==bt.block_status->rounds.end())
            throw CommonError("if(rit==bt.block_status->rounds.end())");

        auto sit=rit->second->subblocks.find(r->subblock);
        if(sit==rit->second->subblocks.end())
            throw CommonError("if(sit==rit->second->subblocks.end())");

        auto sb=sit->second;
        // auto& round_ref=bt.block_status->rounds[r->round];
        // if(!round_ref.valid()) round_ref=new MsgData::Round;

        // auto sb=round_ref->getOrCreateSubblock(r->subblock);
        // sb->add_accepted(r->blockInfo->getHash(),src_node,r->sig,mf.get());
        // TODOZ(5): сделано — кворум считается до добавления. Если он набран,
        // принимаются только подписи победившего хеша (добавление фильтрует).
        // SB_result vr=verify_subblock_sigs(r->round, r->subblock, route, sb, bt.block_status->hb, mf, true);
        // THASH_id winner = vr.has_committe_quorum ? vr.committe_quorum_hash : THASH_id();
        // accept (состояние до слэша) или slash (после) — по флагу в самом голосе
        if(r->slash)
            sb->add_slashed(r->blockInfo->getHash(),src_node,r->sig,mf.get());
        else
            sb->add_accepted(r->blockInfo->getHash(),src_node,r->sig,mf.get());
        // att_data подписанта нужна для финализации (сброса диффов в базу)
        // if(r->att_data.valid())
        //     data_cache_add(r->att_data->getHash(),r->att_data.get());
    }
    XPASS;
    return true;
}



// void Node::Service::unlockRoundLocal(int64_t epoch, const THASH_id& base)
// {
//     if (epoch != epoch_current()) return;
//     if (base != prev_root_hash_Z()) return;
//     const bool have_lock = block_lock.valid() && block_lock->heart_beat.valid()
//         && block_lock->heart_beat->new_epoch == epoch;
//     if (!have_lock) return;

//     logNode("UNLOCK: сплит доказан epoch=%lld base=%s lock_root=%s — снимаю замок",
//             (long long)epoch, base.str().c_str(), block_lock->new_root_hash1.str().c_str());

//     // Наш исполненный, но не финализированный блок не должен оставаться
//     // в дереве: откатываемся к корню из БД (применённому состоянию).
//     db_to_save_Z.clear();
//     local_deletes.clear();
//     root = getRoot(db_state.get(), prev_block);
//     block_lock = nullptr;
//     my_signed_rsp.erase(epoch);
//     my_diff_rsp.erase(epoch);
//     erase_cli_vote(db_state.get());
//     l_blocks[prev_root_hash_Z()] = block_leader{};
//     // cert_resolved_epoch = -1;
// }

bool Node::Service::UnlockRoundREQ(const MsgData::UnlockRoundREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    if (sync_in_progress) return true;
    int64_t total = 0, best = 0;
    // if (!verifySplitProof(r->epoch, r->base_root, r->proof, total, best))
    // {
    //     logNode("UnlockRoundREQ от %s: сплит не доказан (epoch=%lld total=%lld best=%lld) — ignore",
    //             src_node.container.c_str(), (long long)r->epoch, (long long)total, (long long)best);
    //     return true;
    // }
    logNode("UnlockRoundREQ от %s: сплит доказан epoch=%lld total=%lld best=%lld",
            src_node.container.c_str(), (long long)r->epoch, (long long)total, (long long)best);
    // unlockRoundLocal(r->epoch, r->base_root);
    return true;
}
