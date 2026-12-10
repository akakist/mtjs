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


void Node::Service::apply_diffs(const REF_getter<MsgData::BlockInfo>& b)
{
    MUTEX_INSPECTOR;

    auto mf=getMetaFull();
    Rollback roll;

    // Уже применён/закоммичен? Тогда повторно не применяем.
    if(b->new_root_hash1 == prev_root_hash_Z())
    {
        logNode("apply_diffs: block %s already committed (root=%s) -> skip",
                b->getHash().str().c_str(), b->new_root_hash1.str().c_str());
        return;
    }
    // Детектор двойного применения одного и того же BlockInfo.
    {
        static std::map<std::string,int> applied;
        auto key=this_node_name.container+"/"+b->getHash().str();
        int n=++applied[key];
        if(n>1)
            logNode("apply_diffs: DOUBLE APPLY block=%s count=%d",
                    b->getHash().str().c_str(), n);
    }
    DBG(logNode("apply_diffs: BlockInfo hash %s",b->getHash().str().c_str()));
    DBG(logNode("att %s",b->att_data_hash.str().c_str()));
    auto att_ref=DC_GET(attachment_data, b->att_data_hash);
    if(!att_ref.valid())
    {
        // Аттач ещё не доехал. Его рассылают все валидаторы, так что просто
        // ждём: повтор придёт со следующим сообщением/раундом.
        logNode("apply_diffs: att %s not cached yet, skip", b->att_data_hash.str().c_str());
        return;
    }
    auto att_data=att_ref.get();

    if(!att_data)
        throw CommonError("if(!att_data) #8463");

    // Кеш content-addressed, но объект могли изменить ПОСЛЕ data_cache_add.
    // getHash() считается заново, поэтому сверка ловит именно такой случай.
    {
        auto fresh=att_data->getHash();
        if(fresh != b->att_data_hash)
        {
            logNode("apply_diffs: att hash mismatch fresh=%s expected=%s -> skip",
                    fresh.str().c_str(), b->att_data_hash.str().c_str());
            return;
        }
    }

    // Комитет исполняет оффер и НЕ применяет диффы: иначе состояние
    // сдвинется дважды. Применение — путь не-комитета.
    if(mf->isMemberCommitte(this_node_name))
    {
        logNode("apply_diffs: we are committee -> execute path, skip apply (block=%s)",
                b->getHash().str().c_str());
        return;
    }
    // Если мы уже исполняли этот раунд сами, применять диффы нельзя:
    // получится двойное изменение состояния (исполнение + применение).
    {
        auto &btc=l_blocks[{b->prev_root, mf->round}];
        if(btc.processed)
        {
            logNode("apply_diffs: we already executed this round -> skip apply (block=%s)",
                    b->getHash().str().c_str());
            return;
        }
    }
    // Аттач должен относиться к офферу, который мы приняли. Иначе это блок
    // из брошенного раунда: его диффы не соответствуют нашему BlockInfo.
    {
        auto &btc=l_blocks[{b->prev_root, mf->round}];
        if(btc.pushOfferCERT.valid() && b->offer_hash != btc.pushOfferCERT->offer_hash)
        {
            logNode("apply_diffs: att %s из чужого оффера (%s != %s) -> skip",
                    b->att_data_hash.str().c_str(), b->offer_hash.str().c_str(),
                    btc.pushOfferCERT->offer_hash.str().c_str());
            return;
        }
    }
    logNode("apply_diffs: att %s diffs=%zu prev_root=%s",
            b->att_data_hash.str().c_str(), att_data->diffs.size(), b->prev_root.str().c_str());

    // База: свёртка дерева должна равняться prev_root блока. Иначе диффы лягут
    // на чужое состояние, и корень не сойдётся (нода разъедется).
    {
        auto expected=b->prev_root;
        // Проверка базы НЕ должна трогать батч блока: в нём может лежать
        // уже исполненный результат, ожидающий серта для коммита.
        _db_to_save chk;
        auto pre=proceed_merkle_on_transaction_pool_hashers(root, chk);
        if(expected.container.size() && pre!=expected)
        {
            logNode("[DIAG] apply_diffs: root mismatch folded=%s expected=%s -> reload",
                    pre.str().c_str(), expected.str().c_str());
            root=getRoot(db_state.get(), prev_block);
            _db_to_save chk2;
            pre=proceed_merkle_on_transaction_pool_hashers(root, chk2);
            logNode("[DIAG] apply_diffs: after reload folded=%s expected=%s",
                    pre.str().c_str(), expected.str().c_str());
            if(pre!=expected)
            {
                logNode("apply_diffs: still mismatch -> skip (нужен sync)");
                return;
            }
        }
    }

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

    {
        std::string ik; size_t inn=0;
        for (auto& z : db_to_save_Z.cells)
            if (z.first.size()<32) { ik += base16::encode(z.first); ik += base16::encode(z.second); inn++; }
        logNode("[DIAG] apply_diffs INNER: n=%zu hash=%s (folded=%s expected=%s)",
                inn, blake2b_hash(ik).str().c_str(), new_root_hash.str().c_str(), b->new_root_hash1.str().c_str());
    }
    if(new_root_hash!=b->new_root_hash1)
    {
        logNode("apply_diffs: root mismatch new=%s expected=%s diffs=%zu -> reload tree",
                new_root_hash.str().c_str(), b->new_root_hash1.str().c_str(), att_data->diffs.size());
        // Дерево уже изменено применёнными диффами — сразу возвращаем его к
        // закоммиченному состоянию, иначе следующие раунды работают на грязном.
        db_to_save_Z.cells.clear();
        root=getRoot(db_state.get(), prev_block);
        return;
    }
    REF_getter<MsgData::ValidateBlockRSP> rq=new MsgData::ValidateBlockRSP;
    rq->blockInfo=b;
    rq->node_validator=this_node_name;
    rq->sig.sign(my_sk_bls, b->getHash().container);

    broadcast_MsgEvent_via_broadcaster(rq.get(),mf->tree_all_nodes);
    // pass_NodeMsgRSP(rq.get(),poppedFrontRoute(route));

    {
        _db_to_save tmp;
        auto cur=proceed_merkle_on_transaction_pool_hashers(root,tmp);

        logNode("[DIAG] apply_diffs END: folded=%s expected=%s", cur.str().c_str(), b->new_root_hash1.str().c_str());
    }

}


void Node::Service::commitFinalBlock(const REF_getter<MsgData::ValidateBlockCERT>& ba,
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

    // Перед записью: корневая гранула ("") должна быть в батче, и её хеш
    // должен совпадать с new_root_hash1 коммитируемого блока. Иначе запись
    // оставит листья без нового корня — ровно та порча, которую ловим.
    {
        auto it=db_to_save_Z.cells.find("");
        auto expected=ba->blockInfo->new_root_hash1;
        if(it==db_to_save_Z.cells.end())
        {
            logNode("commit: NO ROOT GRANULE in batch (expected %s) -> abort write",
                    expected.str().c_str());
            return;
        }
        auto h=blake2b_hash(it->second);
        if(h != expected)
        {
            logNode("commit: ROOT GRANULE mismatch granule=%s expected=%s -> abort write",
                    h.str().c_str(), expected.str().c_str());
            return;
        }
    }
    DBG(logNode("db_state->write_granules_batch(db_to_save_Z);");)
    logNode("commit: write_granules_batch START cells=%zu", (size_t)db_to_save_Z.cells.size());
    {
        auto tw=getNow();
        db_state->write_granules_batch(db_to_save_Z);
        logNode("commit: write_granules_batch END took %lld us", (long long)(getNow().v - tw.v));
    }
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
    l_blocks.clear();
    block_meta.clear();
    tx_sent.clear();   // sent живёт до конца блока

    for (auto &z : att->tx_hashes)
    {
        MUTEX_INSPECTOR;
        auto it = transaction_pool.find(z);
        if (it != transaction_pool.end())
        {
            transaction_pool.erase(it);
            DBG(logNode("removed tx %s", base16::encode(z.container).c_str()));
        }
    }
    {
        contractHost->contract_cache.clear();
        // Свернуть in-memory дерево и сравнить с корнем из БД. Совпало —
        // кеш состояния НЕ трогаем: getRoot читает и распаковывает всё дерево,
        // а на каждый блок это дорого.
        auto t0=getNow();
        _db_to_save tmp;
        auto cur=proceed_merkle_on_transaction_pool_hashers(root,tmp);
        auto dt=(long long)(getNow().v - t0.v);
        auto expected=prev_root_hash_Z();
        if(expected.container.size() && cur==expected)
        {
            logNode("commit END: tree kept folded=%s (fold %lld us)", cur.str().c_str(), dt);
        }
        else
        {
            logNode("commit END: mismatch folded=%s expected=%s -> reload", cur.str().c_str(), expected.str().c_str());
            root=getRoot(db_state.get(),prev_block);
        }
    }
}

void add_accepted(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n, BlockMetaFull* mf, std::map<THASH_id, REF_getter<MsgData::ValidateBlockCERT> >& accepted, const i128& minstake)
{
    // тот же вариант — это дубль, а не эквивокация
    i128 stake=i128(0);
    THASH_id winner;
    std::map<THASH_id, i128> stakes;
    auto h=r->blockInfo->getHash();

    for(auto& z:accepted)
    {
        for(auto x: z.second->node_validators)
        {
            stakes[z.first]+=mf->getPrevStake(x);
        }
    }
    for(auto& z:stakes)
    {
        if(z.second> stake)
        {
            stake=z.second;
            winner=z.first;
        }
    }
    // После кворума принимаем только победивший хеш. Важно не создавать
    // серт для проигравшего хеша: у него не будет ни одной подписи, и
    // сериализация статуса упадёт на "empty aggregate signature".
    if(stake * 100 / mf->full_stake_committe > QUORUM && h != winner)
        return;

    if(!accepted.count(h))
    {
        accepted.insert({h,new MsgData::ValidateBlockCERT});
        accepted[h]->blockInfo=r->blockInfo;
    }
    if(accepted[h]->blockInfo->heart_beat->round!=r->blockInfo->heart_beat->round)
    {
        return;   
    }
    // В серт (и в кворум) берём только нод со стейком >= minstake.
    // Новые/мелкие ноды продолжают получать рассылку (дерево их не игнорирует),
    // но их подпись не участвует в акцепте.
    {
        auto st=mf->getPrevStake(n);
        if(minstake.v && st < minstake)
        {
            logErr2("add_accepted: %s stake=%s < minstake=%s -> не включаем",
                    n.container.c_str(), st.str().c_str(), minstake.str().c_str());
            return;
        }
    }
    accepted[h]->agg_sig.add(r->sig);
    accepted[h]->node_validators.insert(n);
}


bool Node::Service::ValidateBlockRSP(const MsgData::ValidateBlockRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;
    // logNode("ValidateBlockRSP @33");
    if(sync_in_progress)
    {
        logNode("ValidateBlockRSP skipped: sync in progress");
        return true;
    }
    DBG(logNode("ValidateBlockRSP: atthash %s from %s",r->blockInfo->att_data_hash.str().c_str(),src_node.container.c_str());)
    // без этого ниже разыменование пустых REF (в дебаге бросает, в релизе сегфолт)
    if(!r->blockInfo.valid() || !r->blockInfo->heart_beat.valid())
        throw CommonError("ValidateBlockRSP: no blockInfo/heart_beat @#447");

    {   // отладка догона: только если скип реально задан
        auto sk=catchup_skip_until();
        if(sk>0 && r->blockInfo->heart_beat->new_epoch <= sk) return true;
    }

    // Поздний голос за уже принятую (или более старую) эпоху — штатная ситуация:
    // события долетают асинхронно после коммита. Отсекаем до тяжёлых проверок и без лога.
    if(r->blockInfo->heart_beat->new_epoch < epoch_current())
        return true;

    if (r->blockInfo->heart_beat->prev_root_hash_1 != prev_root_hash_Z())
    {
        logNode("ValidateBlockRSP: prev_root mismatch (vote_epoch=%lld my_epoch=%lld vote_prev=%s my_prev=%s) from %s",
                (long long)r->blockInfo->heart_beat->new_epoch, (long long)epoch_current(),
                r->blockInfo->heart_beat->prev_root_hash_1.str().c_str(),
                prev_root_hash_Z().str().c_str(), src_node.container.c_str());
        return true;
    }
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];

    // hb внутри BlockInfo должен совпадать с тем, что мы приняли в BlockStartCERT.
    // Это закрывает сразу эпоху, раунд и базу: они все внутри hb_hash.
    if(bt.blockStartCERT.valid() && r->blockInfo->heart_beat->getHash() != bt.blockStartCERT->hb_hash)
    {
        logNode("ValidateBlockRSP: hb mismatch vote_hb=%s cert_hb=%s from %s",
                r->blockInfo->heart_beat->getHash().str().c_str(),
                bt.blockStartCERT->hb_hash.str().c_str(), src_node.container.c_str());
        return true;
    }
    // if(!bt.block_status.valid())
    //     throw CommonError("if(!bt.block_status.valid())");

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

    if(!bt.pushOfferCERT.valid())
    {
        logNode("if(!bt.pushOfferCERT.valid()) 22#");
        return true;
    }
    if(r->blockInfo->offer_hash!=bt.pushOfferCERT->offer_hash)
    {
        logNode("if(r->blockInfo->offer_hash!=bt.pushOfferCERT->offer_hash)");
        return true;
    }
    auto h=r->blockInfo->getHash();
        {
        i128 minstake=i128(0);
        auto vv=cells::getValuesNoCreateConst(root.get(), db_state.get());
        if(vv.valid()) minstake=i128(vv->getValue("validator_min_stake"));
        add_accepted(r,src_node,mf.get(),bt.m_ValidateBlockCERT,minstake);
    }

    {
        size_t hashes=bt.m_ValidateBlockCERT.size(), votes=0;
        std::string hs;
        for(auto& z:bt.m_ValidateBlockCERT)
        {
            votes+=z.second->node_validators.size();
            hs+=z.first.str().substr(0,8)+":"+std::to_string(z.second->node_validators.size())+" ";
        }
        logNode("votes: hashes=%zu total=%zu [%s]", hashes, votes, hs.c_str());
    }
    sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_VALIDATE_BLOCK_END,NULL,NULL,0.05,this));

    XPASS;
    return true;
}

void Node::Service::ALARM_VALIDATE_BLOCK_END()
{
    // logNode("void Node::Service::ALARM_VALIDATE_BLOCK_END()");
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    THASH_id winner_all;
    i128 maxstake_all;
    THASH_id winner_com;
    i128 maxstake_com;
    for(auto& z: bt.m_ValidateBlockCERT)
    {
        i128 stake_all;
        i128 stake_committe;
        for(auto& n: z.second->node_validators)
        {
            auto s=mf->getPrevStake(n);
            if(mf->isMemberCommitte(n))
            {
                stake_committe+=s;
            }
            stake_all+=s;
        }
        if(stake_all > maxstake_all)
        {
            maxstake_all=stake_all;
            winner_all=z.first;
        }
        if(stake_committe > maxstake_com)
        {
            maxstake_com=stake_committe;
            winner_com=z.first;
        }

    }
    
    bool quorum_committe=maxstake_com * 100 / mf->full_stake_committe > QUORUM;
    bool quorum_all=maxstake_all*100 / mf->full_stake_all > QUORUM;

    DBG(logNode("ALARM_VALIDATE_BLOCK_END: quorum_committe %d",quorum_committe));
    DBG(logNode("ALARM_VALIDATE_BLOCK_END: quorum_all %d",quorum_all));
    if(quorum_committe && !mf->isMemberCommitte(this_node_name) && !bt.diff_applied ) 
    {
        bt.diff_applied=true;
        apply_diffs(bt.m_ValidateBlockCERT[winner_com]->blockInfo);
        DBG(logNode("apply_diffs"));
    }
    if(winner_all!=winner_com)
    throw CommonError("if(winner_all!=winner_com)");
    if(quorum_all)
    {
        DBG(logNode("quorum_all"));
        auto &ba=bt.m_ValidateBlockCERT[winner_all];
        auto d=data_cache_get(ba->blockInfo->att_data_hash);
        if(!d.valid())
            throw CommonError("if(!d.valid())");
        auto *att=dynamic_cast<MsgData::attachment_data*> (d.get());
        if(!att)
            throw CommonError("if(!att)");
        finalize_round(att,ba);
    }
    else 
    {
        DBG(logNode("ALARM_VALIDATE_BLOCK_END: !quorum_all"));
    }
}