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
    MUTEX_INSPECTOR;
    auto it=mf->prev_stakes.find(n);
    if(it==mf->prev_stakes.end())
        return false;
    stake=it->second;
    return true;
}
}


void Node::Service::subblock_process(int round, const route_t& route,
                               const REF_getter<BlockMetaFull>& mf,
                               REF_getter<MsgData::attachment_data>& att,
                            //    REF_getter<MsgData::BlockAcceptedREQ>& last_cert,
                               const THASH_id& expected_prev,
                                const REF_getter<MsgData::HeartBeatREQ>& hb, bool is_finished, REF_getter<MsgData::Round>& rnd)
{
    MUTEX_INSPECTOR;

    bool signed_by_me=false;
    bool is_in_committe_me=mf->isMemberCommitte(this_node_name);
    for(auto& ih: rnd->accepted)
    {
        if(ih.second->node_validators.count(this_node_name))
            signed_by_me=true;
    }

    if(is_in_committe_me && !signed_by_me)
    {
        // Оффер обычно уже в кеше (бродкаст). Если нет — тянем и вернёмся сюда же.
        auto key= "lock-process"+prev_root_hash_Z().container+"/"+std::to_string(round);
        auto hkey=blake2b_hash(key);
#ifdef ASYNC_DL        
        async_dl(rnd->offer_hash, mf->leader_ip, [this,route,hkey,hb,rnd, round](bool){
                    if(!data_cache_get(hkey).valid())
                    {
                        DBG(logNode("process_offer: оффер %s", rnd->offer_hash.str().c_str());)
                        process_offer(rnd->offer_hash, rnd, route, round, hb);
                        data_cache_add(hkey,new MsgData::Integer(1));
                    }
                });
#else                
                    if(!data_cache_get(hkey).valid())
                    {
                        DBG(logNode("process_offer: оффер %s", rnd->offer_hash.str().c_str());)
                        process_offer(rnd->offer_hash, rnd, route, round, hb);
                        data_cache_add(hkey,new MsgData::Integer(1));
                    }
                
#endif                
        return; 
    }

    i128 maxstake_committe=i128(0);
    i128 maxstake_all=i128(0);
    THASH_id winner_commitee;
    THASH_id winner_all;
    for(auto& s2:rnd->accepted)
    {
        i128 stake_committee=i128(0);
        i128 stake_all=i128(0);
        for(auto &z: s2.second->node_validators)
        {
            auto st=mf->getPrevStake(z);
            if(mf->isMemberCommitte(z))
                stake_committee+=st;
            stake_all+=st;
        }
        if(stake_committee>maxstake_committe)
        {
            maxstake_committe=stake_committee;
            winner_commitee=s2.first;
        }
        if(stake_all>maxstake_all)
        {
            maxstake_all=stake_all;
            winner_all=s2.first;
        }
    }

    bool quorum_committe=(maxstake_committe*100)/mf->full_stake_committe > QUORUM;
    bool quorum_all=(maxstake_all*100)/mf->full_stake_all > QUORUM;

    // Комитет и сеть должны сойтись на одном хеше.
    if(quorum_all && winner_commitee!=winner_all)
        throw CommonError("subblock_process: winner_commitee %s != winner_all %s (offer=%s round=%d)",
                          winner_commitee.str().c_str(), winner_all.str().c_str(),
                          rnd->offer_hash.str().c_str(), round);

    // Серт ТОЛЬКО этого субблока (не наследуем от предыдущего).
    REF_getter<MsgData::BlockAcceptedREQ> this_cert=nullptr;

    if(quorum_all)
    {
        this_cert=rnd->accepted[winner_all];
        if(!this_cert->blockInfo.valid())
            throw CommonError("subblock_process: accepted cert without blockInfo @#452");
        att=att_from_cache(this_cert->blockInfo->att_data_hash);
        finalize_round(round,route,att,this_cert);
        return;
    }

    if(quorum_committe)
    {
        auto &ba=rnd->accepted[winner_all];
        if(!ba->node_validators.count(this_node_name))
        {
            if(!ba->blockInfo.valid())
                throw CommonError("subblock_process: accepted cert without blockInfo @#460");
            DBG(logNode("subblock_process: before apply_diffs: attdata '%s'",ba->blockInfo->att_data_hash.str().c_str());)
            auto key= "lock-apply-diffs"+prev_root_hash_Z().container+"/"+std::to_string(round);
            auto hkey=blake2b_hash(key);
#ifdef ASYNC_DL            
            async_dl({ba->blockInfo->att_data_hash}, mf->leader_ip, [this,route,round,hkey,ba,rnd](bool){
                if(!data_cache_get(hkey,true).valid())
                {
                    DBG(logNode("subblock_process: apply_diffs");)
                    apply_diffs(ba->blockInfo->att_data_hash, route, round,  ba->blockInfo);
                    data_cache_add(hkey,new MsgData::Integer(1),true);
                }
            });
#else
                if(!data_cache_get(hkey,true).valid())
                {
                    DBG(logNode("subblock_process: apply_diffs");)
                    apply_diffs(ba->blockInfo->att_data_hash, route, round,  ba->blockInfo);
                    data_cache_add(hkey,new MsgData::Integer(1),true);
                }
#endif            
            return;
        }
    }
    return;
}

bool Node::Service::verify_round_sigs(int round, const route_t& route, const REF_getter<MsgData::Round>& b,
                               const REF_getter<BlockMetaFull>& mf)
{
    MUTEX_INSPECTOR;
    (void)round; (void)route;
    // Кэш проверенных субблоков этого блока. Ключ — хеш содержимого:
    // пока субблок добирает голоса, хеш меняется -> перепроверяем.
    auto& bt=l_blocks[prev_root_hash_Z()];
    const THASH_id h=b->getHash();
    // if(bt.verified_subblocks.count(h))
    //     return true;

    bool ok=true;
    // else if(auto* sb=dynamic_cast<MsgData::SubblockAccepted*>(b.get()))
    {
        for(auto& ih: b->accepted)
        {
            auto acc=ih.second;
            std::vector<blst_cpp::PublicKey> pks;
            for(auto& n: acc->node_validators)
            {
                auto pk=mf->getBlsPk(n);
                if(!pk) { ok=false; break; }
                pks.push_back(*pk);
            }
            if(!ok) break;
            if(pks.size() && !acc->agg_sig.verify(pks,ih.first.container))
                { ok=false; break; }
        }
    }
    return ok;
}


// ── единая шина статуса блока ──────────────────────────────────────────
bool Node::Service::BlockStatusREQ(const MsgData::BlockStatusREQ *e, const NODE_id& src_node,
                                   const route_t& route, const bcEvent::NodeMsgREQ* envelope)
{
    MUTEX_INSPECTOR;
    // (void)src_node; (void)route;
    // Всё выводим из сертов: высота/база не нужны отдельными полями.
    THASH_id base_root = prev_root_hash_Z();
    auto & bt=l_blocks[base_root];
    int64_t epoch = epoch_current();

    auto mf=getMetaFull();

    if(!e || !e->hb.valid())
        return true;

    // Мы позади: статус построен на более новом корне, чем наш prev_block.
    // Догоняемся (prev-block -> sync) и НЕ обрабатываем этот статус —
    // иначе чужой статус ляжет в l_blocks под ключом нашего старого корня.
    if (!sync_in_progress && e->hb->prev_root_hash_1 != prev_root_hash_Z())
    {
        logNode("BlockStatusREQ: prev_root mismatch remote=%s local=%s, asking prev-block",
                e->hb->prev_root_hash_1.str().c_str(), prev_root_hash_Z().str().c_str());
        sendEvent(mf->leader_ip,ServiceEnum::Node, new bcEvent::GetPrevBlockREQ(e->hb->prev_root_hash_1,
                                               ListenerBase::serviceId));
        return true;
    }

    if(bt.block_status.valid() && !bt.block_status->hb->equals(e->hb))
    {
        logNode("if(bt.block_status.valid() && !bt.block_status->hb->equals(e->hb))");
        return true;
    }
    // Содержимое освежаем на каждом статусе: лидер добавляет серты в
    // rounds[round].subblocks по мере голосования (hb при этом тот же).
    bt.block_status=e;

    // Улика: подпись лидера над байтами статуса. Берём из конверта сразу,
    // чтобы потом (при расхождении/форке) не искать payload заново.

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
    bool is_finished=bt.block_status->is_finished;

    // ── субблоки текущего раунда: консенсус по цепочке ──────────────────
    // Субблоки последовательны: как только один не готов — дальше не идём.
    // Аттачи и серт копятся по ходу, финализация — здесь, а не в subblock_process.
    auto round_it=bt.block_status->rounds.find(mf->round);
    if(round_it==bt.block_status->rounds.end())
        throw CommonError("if(round_it==bt.block_status->rounds.end())");
    
        auto& rnd=round_it->second;
    {
        REF_getter<MsgData::attachment_data> att;
        REF_getter<MsgData::BlockAcceptedREQ> last_cert=nullptr;
        // База раунда для sb_0; дальше — финальный корень предыдущего субблока.
        THASH_id expected_prev=e->hb->prev_root_hash_1;
        // for(auto& kv: round_it->second->subblocks)   // map по индексу субблока
        {
            // подписи проверяем ДО входа в subblock_process: там только консенсус
            if(!verify_round_sigs(mf->round,route,round_it->second,mf))
            {
                // битый статус: виноват лидер (он обязан проверять подписи до
                // включения в агрегат). Конверт даёт улику — подпись лидера над payload.
                // auto* sbb=dynamic_cast<MsgData::SubblockBase*>(kv.second.get());
                // const std::string oh=sbb? round_it->second->offer_hash.str() : std::string("?");
                if(envelope)
                    logNode("BlockStatusREQ: offer=%s: подписи не сходятся; "
                            "лидер=%s sig=%zu payload=%s @#456",
                            rnd->offer_hash.str().c_str(),
                            envelope->node_signer.container.c_str(), envelope->signature.size(),
                            blake2b_hash(envelope->msg_payload).str().c_str());
                else
                    logNode("BlockStatusREQ: offer=%s: подписи не сходятся (без конверта) @#457",
                            rnd->offer_hash.str().c_str());
                return true;
            }
            subblock_process(mf->round,route,mf,att,expected_prev,e->hb, is_finished,round_it->second);
        }
    }
    return true;
}

void Node::Service::process_offer(const THASH_id & offer, const REF_getter<MsgData::Round>& status, const route_t &route, 
    int round, const REF_getter<MsgData::HeartBeatREQ>&  hb)
{
    MUTEX_INSPECTOR;

    auto prev_root_hash=prev_root_hash_Z();
    b_params b;
    b.meta=getMetaFull();
    
    bool err = false;

    // Лидер детерминирован слотом: блок должен прийти от current_leader().
    // cli.node_leader (кэш из GetTxREQ) больше не источник истины — иначе нода,
    // пропустившая GetTxREQ (например, после синка), выпадает из раунда.
    // Достройку блока новым лидером это допускает: src_node — текущий лидер,
    // а hb->node_leader может быть предыдущим (кто изначально предложил).
    // auto cl=t.meta->leader();
    // {
    // }
    if (!err)
    {

        MUTEX_INSPECTOR;
        // auto new_root_hash =
        auto d=data_cache_get(offer);
        if(!d.valid())
        {
            logNode("cannot find offer");
            return;
        }
        auto validateBlockREQ = dynamic_cast<MsgData::ValidateBlockREQ*>(d.get());
        if(!validateBlockREQ)
        {
            logNode("if(!t.validateBlockREQ.valid())");
            return;
        }
        

        auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
        b.fees = FeesSnapshot{
            .gas_per_token        = v->getValue("gas_per_token"),
            .gas_per_byte         = v->getValue("gas_per_byte"),
            .gas_per_jsi_step     = v->getValue("gas_per_jsi_step"),
            .gas_per_hostcall     = v->getValue("gas_per_hostcall"),
            .gas_per_call         = v->getValue("gas_per_call"),
            .min_tx_fee           = v->getValue("min_tx_fee"),
            .gas_node_create      = v->getValue("gas_node_create"),
            .gas_node_enable      = v->getValue("gas_node_enable"),
            .gas_node_stake       = v->getValue("gas_node_stake"),
            .gas_node_update      = v->getValue("gas_node_update"),
            .gas_node_disable     = v->getValue("gas_node_disable"),
            .gas_contract_deploy  = v->getValue("gas_contract_deploy"),
            .gas_create_base      = v->getValue("gas_create_base"),
            .ttl_seconds_per_gas  = v->getValue("ttl_seconds_per_gas"),
            .gas_create_address   = v->getValue("gas_create_address"),
        };
        b.blockStatusREQ=l_blocks[prev_root_hash_Z()].block_status;
        // Корень ДО этого субблока: для sb_0 — база раунда (hb->prev_root_hash_1),
        // для остальных — корень, накопленный предыдущими субблоками.
        // proceed_merkle до execute_block безвреден: на чистом дереве даёт текущий корень,
        // его дамп потом перезапишется внутри execute_block.
        // const THASH_id prev_root = (subblock == 0)
        //     ? b.blockStatusREQ->hb->prev_root_hash_1
        //     : proceed_merkle_on_transaction_pool_hashers(root, db_to_save_Z);
        auto new_root_hash = execute_block(b, b.blockStatusREQ->hb,validateBlockREQ);
                
        std::map<std::string, std::string> diffs;
        for(auto& z:db_to_save_Z.cells)
        {
            if(z.first.size()==32)
            {
                diffs[z.first]=z.second;
            }
            
        }
        std::vector<THASH_id> tx_hashes;
        for(auto & z:validateBlockREQ->transaction_bodies)
            tx_hashes.push_back(z->getHash());

        b.att_data->tx_hashes = tx_hashes;
        b.att_data->diffs = diffs;
        data_cache_add(b.att_data->getHash(),b.att_data.get());
        // cacheBlockPayloads(t.att_data);

        if(this_node_name==b.meta->leader().name)
        {
            REF_getter<MsgData::BlockDiffValidateREQ> rq=new MsgData::BlockDiffValidateREQ;
            rq->att_data=b.att_data;
            DBG(logNode("broadcast_MsgEvent_via_broadcaster: att_data %s",rq->att_data->getHash().str().c_str());)
            broadcast_MsgEvent_via_broadcaster(rq.get(),b.meta->tree_all_nodes);
        }

        DBG(logNode("in blockinfo atthash %s",b.att_data->getHash().str().c_str());)
        REF_getter<MsgData::BlockInfo> blockInfo = new MsgData::BlockInfo(new_root_hash,b.att_data->getHash(), offer,prev_root_hash_Z(),b.blockStatusREQ->hb, round);

        REF_getter<MsgData::ValidateBlockRSP> rsp = new MsgData::ValidateBlockRSP();

        rsp->blockInfo = blockInfo;
        if (getenv("MTJS_TREE_DUMP")) {
            std::string dbg;
            for (auto& z : diffs)
                dbg += base16::encode(z.first).substr(0,12) + ":" +
                       base16::encode(blake2b_hash(z.second).container).substr(0,12) + " ";
            logNode("[DIAG leader diff] n=%zu %s", diffs.size(), dbg.c_str());
        }
        // rsp->att_data = t.att_data;

        data_cache_add(b.att_data->getHash(),b.att_data.get());

        rsp->node_validator = this_node_name;
        rsp->sign(my_sk_bls);
        DBG(logNode("ValidateBlockRSP: подписан epoch=%lld root=%s",
                (long long)b.blockStatusREQ->hb->new_epoch, new_root_hash.str().c_str());)
        pass_NodeMsgRSP(rsp.get(), route);
    }
#ifdef MEMLEAK_CHECK
    logNode("!!!!!!!!!!!!!! global REF count %d", get_global_refcount());
    std::vector<std::string> v;
    // root->print_calcers(v);
    // for (auto &z : v)
    // {
    //     printf("calcer %s\n", z.c_str());
    // }
#endif
    return;

}


void Node::Service::apply_diffs(const THASH_id &att_hash, const route_t& route, int round, const REF_getter<MsgData::BlockInfo>& b)
{
    MUTEX_INSPECTOR;

    Rollback roll;
    auto d=data_cache_get(att_hash);
    if(!d.valid())
        throw CommonError("if(!d.valid()) @345");
    auto att_data=dynamic_cast<MsgData::attachment_data*>(d.get());

    if(!att_data)
        throw CommonError("if(!att_data) #8463");

    for(auto& z: att_data->diffs)
    {
        if(z.first.size()!=32) throw CommonError("if(z.first.size()!=32)");
        THASH_id h;
        h.container=z.first;
        auto leaf=cells::replaceLeaf(root.get(),db_state.get(), h, &roll,z.second,true);
    }

    // свёртку пишем сразу в блоковый батч: в ней внутренние узлы меркла и корень,
    // а листья и так накоплены аксессорами в db_to_save_Z
    auto new_root_hash=proceed_merkle_on_transaction_pool_hashers(root,db_to_save_Z);

    if(new_root_hash!=b->new_root_hash1)
    {
        throw CommonError("apply_diffs: if(new_root_hash!=b->new_root_hash1)");
    }
    REF_getter<MsgData::ValidateBlockRSP> rq=new MsgData::ValidateBlockRSP;
    rq->blockInfo=b;
    rq->node_validator=this_node_name;
    rq->sig.sign(my_sk_bls, b->getHash().container);

    pass_NodeMsgRSP(rq.get(),poppedFrontRoute(route));

}


void Node::Service::commitFinalBlock(const REF_getter<MsgData::BlockAcceptedREQ>& ba,
                                     const REF_getter<MsgData::attachment_data>& att
                                     )
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    auto info=ba->blockInfo;

    if(this_node_name==mf->leader().name)
    {
        // Видимое движение блоков: одна строка на блок (только лидер).
        logNode("[block] epoch=%lld new_root=%s prev_root=%s",
                (long long)info->heart_beat->new_epoch,
                info->new_root_hash1.str().c_str(), info->prev_root.str().c_str());
        size_t sz=0;
        for(auto& z:db_to_save_Z.cells)
        {
            sz+=z.second.size();
        }
        DBG(logNode("db_state->write_granules_batch %d granules, total size %d",(int)db_to_save_Z.cells.size(),(int)sz);)
    }


    db_to_save_Z.add("...last_block...",ba->getBuffer());

    // Кеш консенсуса живёт ровно один блок: его дисковые записи (флаги, голоса)
    // удаляем в том же батче, что состояние — атомарно.
    for(auto& k: data_cache_disk_keys)
        db_to_save_Z.erase(k);
    data_cache_disk_keys.clear();

    // stale: читаем старые гранулы ПЕРЕД записью → евент в GrainReader
    std::vector<std::pair<std::string,std::string>> stale;
    for (auto& z : db_to_save_Z.cells) {
        std::string old_body;
        if (db_state->getGranule(z.first, &old_body) == 0 && !old_body.empty() && old_body != z.second)
            stale.push_back({blake2b_hash(old_body).container, old_body});
    }

    int64_t now = getNow().v;
    for (auto& z : stale)
        stale_cache[z.first] = { z.second, now };

    DBG(logNode("db_state->write_granules_batch(db_to_save_Z);");)
    db_state->write_granules_batch(db_to_save_Z);
    if (!local_deletes.empty()) {
        int skipped = 0;
        for (auto& id : local_deletes) {
            // Ячейку могли пересоздать в этом же блоке (удаление -> создание):
            // если она есть в батче, удалять её из БД нельзя — иначе живая
            // запись пропадёт и получим "hash not matched".
            if (db_to_save_Z.cells.count(id)) { skipped++; continue; }
            db_state->eraseGranule(id);
        }
        logNode("compact: physically deleted %d cells (skipped rewritten: %d)",
                (int)local_deletes.size() - skipped, skipped);
        local_deletes.clear();
    }
    db_to_save_Z.clear();

    sendEvent(ServiceEnum::BlockStreamer, new bcEvent::StreamBlock(ba, att, this));

    prev_block=ba;
    accepted_signed.clear();
    l_blocks.clear();
    block_meta.clear();
    tx_sent.clear();   // sent живёт до конца блока

    for (auto &z : att->tx_hashes)
    {
        MUTEX_INSPECTOR;
        auto it = transaction_pool_of_leader.find(z);
        if (it != transaction_pool_of_leader.end())
        {
            transaction_pool_of_leader.erase(it);
            DBG(logNode("removed tx %s", base16::encode(z.container).c_str()));
        }
    }
    {
        contractHost->contract_cache.clear();
        root=getRoot(db_state.get(),prev_block);
    }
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
    DBG(logNode("ValidateBlockRSP: atthash %s from %s",r->blockInfo->att_data_hash.str().c_str(),src_node.container.c_str());)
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
        auto rit=bt.block_status->rounds.find(r->blockInfo->round);
        if(rit==bt.block_status->rounds.end())
            throw CommonError("if(rit==bt.block_status->rounds.end())");

        {
            rit->second->add_accepted(r,src_node,mf.get());
        }
    }
    XPASS;
    return true;
}
