#include "CDatabaseRocksdb.h"
#include <malloc.h>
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


bool Node::Service::removeTreeChildByDbId(const std::string& dbid, Rollback* roll, TIME_mks block_ts)
{
    MUTEX_INSPECTOR;
    if(dbid.empty())
        return false;
    std::vector<std::string> path;
    if(dbid.size()==32)
    {
        path.emplace_back(dbid,0,1);
        path.emplace_back(dbid,1,1);
        path.emplace_back(dbid,2,1);
        path.emplace_back(dbid,3,1);
        path.emplace_back(dbid,4,28);
    }
    else if(dbid.size()<=4)
    {
        for(char c: dbid)
            path.emplace_back(1,c);
    }
    else
        return false;
    auto node=cells::getByPathNoCreate(root.get(), db_state.get(), path, true, roll, block_ts);
    if(!node.valid())
        return false;
    auto *p=node->parent;
    if(!p)
        return false;
    bool removed=p->children_hashes.erase(node->m_id)>0;
    p->children_ptrs.erase(node->m_id);
    p->markDirty(block_ts);
    return removed;
}

void Node::Service::apply_certified_block(const REF_getter<MsgData::BlockInfo>& bi)
{
    MUTEX_INSPECTOR;
    if(!bi.valid() || !bi->heart_beat.valid())
        return;
    if(bi->prev_root != prev_root_hash_Z()
       || bi->heart_beat->new_epoch != epoch_current()
       || bi->att_data_hash.container.empty())
        return;
    const int64_t ep=epoch_current();
    auto &rl=local_round(ep);
    if(rl.processed || rl.diff_applied)
        return;
    auto active=slot_offer(ep);
    if(active.valid() && bi->offer_hash != active->getHash())
    {
        logNode("certified apply: block %s belongs to another offer %s (active %s) -> skip",
                bi->getHash().str().c_str(), bi->offer_hash.str().c_str(),
                active->getHash().str().c_str());
        return;
    }
    auto av=data_cache_get(bi->att_data_hash);
    if(!av.valid())
        return;
    auto *att=dynamic_cast<MsgData::attachment_data*>(av.get());
    if(!att)
        return;
    rl.diff_applied=true;
    rl.diff_applied_hash=bi->getHash();
    apply_diffs(bi);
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
        { logNode("apply_diffs: no att_data %s -> skip", b->att_data_hash.str().c_str()); return; }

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

    // Если мы уже исполняли этот раунд сами, применять диффы нельзя:
    // получится двойное изменение состояния (исполнение + применение).
    {
        const int64_t ep=b->heart_beat->new_epoch;
        if(local_round(ep).processed)
        {
            logNode("apply_diffs: we already executed this round -> skip apply (block=%s)",
                    b->getHash().str().c_str());
            return;
        }
    }
    // If we have the active offer for this round, its diff attachment must
    // belong to that offer.  (No offer certificate exists in v2.)
    {
        auto active=slot_offer(b->heart_beat->new_epoch);
        if(active.valid() && b->offer_hash != active->getHash())
        {
            logNode("apply_diffs: att %s из чужого оффера (%s != %s) -> skip",
                    b->att_data_hash.str().c_str(), b->offer_hash.str().c_str(),
                    active->getHash().str().c_str());
            return;
        }
    }
    DBG(logNode("apply_diffs: att %s diffs=%zu prev_root=%s",
            b->att_data_hash.str().c_str(), att_data->diffs.size(), b->prev_root.str().c_str()));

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

    // Compact/GC deletions are not diffs: replay them before applying leaves,
    // so the tree matches the committee state root.  A later diff may recreate
    // the same path; that is why deletions go first.
    for(auto& id: att_data->deletes)
    {
        removeTreeChildByDbId(id, &roll, b->heart_beat->block_timestamp);
        bool have=false;
        for(auto &x: local_deletes) if(x==id) { have=true; break; }
        if(!have) local_deletes.push_back(id);
    }

    // keyId берём до применения диффов: ключ, которым подписываем голос,
    // должен быть найден в базовом состоянии (ротация в этом блоке не должна
    // менять версию, которой мы голосуем).
    auto base_key_id = my_bls_key_id();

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
        logNode("apply_diffs: root mismatch new=%s expected=%s diffs=%zu deletes=%zu -> reload tree",
                new_root_hash.str().c_str(), b->new_root_hash1.str().c_str(), att_data->diffs.size(), att_data->deletes.size());
        // Дерево уже изменено применёнными диффами — сразу возвращаем его к
        // закоммиченному состоянию, иначе следующие раунды работают на грязном.
        db_to_save_Z.cells.clear();
        root=getRoot(db_state.get(), prev_block);
        return;
    }
    // Подписываем только то, что можем провалидировать по своей БД.
    if(!can_validate(b->heart_beat))
    {
        logNode("validate: cannot validate base -> skip vote for %s", b->getHash().str().c_str());
        return;
    }
    if(!base_key_id)
    {
        logNode("validate: my bls key not found in node state -> skip vote for %s",
                b->getHash().str().c_str());
        return;
    }
    {
        const int64_t ep=b->heart_beat->new_epoch;
        if(!block_vote_begin(ep, b))
        {
            logNode("validate: durable vote fence refused block vote epoch=%lld",
                    (long long)ep);
            return;
        }
    }
    REF_getter<MsgData::ValidateBlockRSP> rq=new MsgData::ValidateBlockRSP;
    rq->blockInfo=b;
    rq->node_validator=this_node_name;
    rq->key_id=*base_key_id;
    rq->sig.sign(my_sk_bls, b->getHash().container);

    // Keep our own vote locally (and persist it through the journal) before
    // it reaches peers; a dead internal broadcast-tree node may hide loopback.
    ValidateBlockRSP(rq.get(), this_node_name, route_t());
    broadcast_MsgEvent_via_broadcaster(rq.get(),mf->tree_all_nodes);
    // pass_NodeMsgRSP(rq.get(),poppedFrontRoute(route));

    {
        _db_to_save tmp;
        auto cur=proceed_merkle_on_transaction_pool_hashers(root,tmp);

        DBG(logNode("[DIAG] apply_diffs END: folded=%s expected=%s", cur.str().c_str(), b->new_root_hash1.str().c_str()));
    }

}

            extern int get_global_refcount();

void Node::Service::commitFinalBlock(const REF_getter<MsgData::ValidateBlockCERT>& ba,
                                     const REF_getter<MsgData::attachment_data>& att
                                     )
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    auto info=ba->blockInfo;
    const int64_t old_epoch=epoch_current();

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

    if (!stale.empty()) {
        hour_cache_ensure();
        for (auto& z : stale)
            hour_cache.put(z.first, z.second);
    }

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
    DBG(logNode("commit: write_granules_batch START cells=%zu", (size_t)db_to_save_Z.cells.size()));
    {
        auto tw=getNow();
        const int wrc=db_state->write_granules_batch(db_to_save_Z);
        DBG(logNode("commit: write_granules_batch END took %lld us", (long long)(getNow().v - tw.v)));
        if (wrc != 0)
        {
            // Батч один, поэтому RocksDB либо записал всё, либо ничего.
            // Не двигаем prev_block и возвращаем дерево к состоянию из БД;
            // иначе память и диск разойдутся и нода уйдёт в форк.
            logNode("commit: state write FAILED rc=%d -> abort commit, reload root", wrc);
            db_to_save_Z.clear();
            local_deletes.clear();
            root=getRoot(db_state.get(), prev_block);
            throw CommonError("commit: state write failed rc=%d", wrc);
        }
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

    if(!ba->abort_cert.valid())
        sendEvent(ServiceEnum::BlockStreamer, new bcEvent::StreamBlock(ba, att, this));

    prev_block=ba;
    last_block_commit_time=iUtils->getNow();
    // Keep the committed head certificate fetchable by lagging peers.
    data_cache_add(ba->getHash(),ba);
    if(!ba->abort_cert.valid())
        broadcast_MsgEvent_via_broadcaster(ba.get(), mf->tree_all_nodes);
    hb_lock_clear("commit");
    abort_states.clear();
    abort_offers_sent.clear();
    signed_abort_targets.clear();
    // Drop heights older than the retained window (default: keep last committed
    // and current active).  Slot 3 alone is left for a node that missed exactly
    // one block; older nodes synchronise.
    cleanup_slot_cache(old_epoch, epoch_current());
    // Диагностика памяти: раз в 10 эпох на каждой ноде (временно, для поиска утечки).
    if(prev_block.valid()
       && prev_block->blockInfo.valid()
       && prev_block->blockInfo->heart_beat.valid()
       && prev_block->blockInfo->heart_beat->new_epoch % 10 == 0)
    {
        long rss=0;
        if(FILE* f=fopen("/proc/self/status","r"))
        {
            char line[256];
            while(fgets(line,sizeof(line),f))
                if(sscanf(line,"VmRSS: %ld kB",&rss)==1) break;
            fclose(f);
        }
        long heap_mb=0, mmap_mb=0, arena_mb=0;
#if defined(__GLIBC__)
        struct mallinfo2 mi = mallinfo2();
        heap_mb  = (long)(mi.uordblks / 1048576);
        mmap_mb  = (long)(mi.hblkhd   / 1048576);
        arena_mb = (long)(mi.arena    / 1048576);
#endif
        long mt_mb=0, bc_mb=0, rd_mb=0;
        if(auto *rodb=dynamic_cast<CDatabaseRocksdb*>(db_state.get()))
        {
            std::string v;
            auto parse=[&](const char* prop, long &out){
                v.clear();
                if(rodb->db_ptr->GetProperty(prop,&v)) out=atol(v.c_str())/(1024*1024);
            };
            parse("rocksdb.cur-size-all-mem-tables", mt_mb);
            parse("rocksdb.block-cache-usage", bc_mb);
            parse("rocksdb.estimate-table-readers-mem", rd_mb);
        }
        long hc_mt_mb=0, hc_bc_mb=0, hc_rd_mb=0, hc_sst_mb=0;
        size_t hc_cf=0;
        if (hour_cache.opened())
        {
            hc_cf = hour_cache.cf_count();
            std::string v;
            auto parse=[&](const char* prop, long &out){
                v.clear();
                if(hour_cache.get_property(prop, v)) out=atol(v.c_str())/(1024*1024);
            };
            parse("rocksdb.cur-size-all-mem-tables", hc_mt_mb);
            parse("rocksdb.block-cache-usage", hc_bc_mb);
            parse("rocksdb.estimate-table-readers-mem", hc_rd_mb);
            parse("rocksdb.total-sst-files-size", hc_sst_mb);
        }
        size_t slash_nodes=slash_votes.size(), slash_vers=0, slash_eps=0, slash_n=0;
        for (auto &nv : slash_votes)
        {
            slash_vers += nv.second.size();
            for (auto &ver : nv.second)
            {
                slash_eps += ver.second.size();
                for (auto &ep : ver.second) slash_n += ep.second.size();
            }
        }
        size_t filter_n=filter_NodeMsgREQ.size(), filter_seq=0;
        for (auto &fn : filter_NodeMsgREQ)
            for (auto &ft : fn.second)
                filter_seq += ft.second.size();
        logNode("MEMSTAT epoch=%lld rss=%ldMB heap=%ldMB mmap=%ldMB arena=%ldMB memtables=%ldMB blockcache=%ldMB readers=%ldMB pool=%zu data_cache=%zu hb_blocks=%zu round_local=%zu block_meta=%zu evq=%zu hc_cf=%zu hc_mt=%ldMB hc_bc=%ldMB hc_rd=%ldMB hc_sst=%ldMB slash_nodes=%zu slash_kv=%zu slash_ep=%zu slash_n=%zu sent_ev=%zu filter_n=%zu filter_seq=%zu head_certs=%zu dck=%zu dels=%zu dl=%zu lastsync=%zu",
                (long long)prev_block->blockInfo->heart_beat->new_epoch, rss/1024,
                heap_mb, mmap_mb, arena_mb, mt_mb, bc_mb, rd_mb,
                transaction_pool.size(), data_cache.size(), hb_blocks.size(),
                round_local.size(), block_meta.size(),
                getPendingCount(), hc_cf, hc_mt_mb, hc_bc_mb, hc_rd_mb, hc_sst_mb,
                slash_nodes, slash_vers, slash_eps, slash_n, sent_evidence.size(),
                filter_n, filter_seq, head_certs.size(), data_cache_disk_keys.size(),
                local_deletes.size(), dl_tasks.size(), last_sync_req_time.size());
    }
    hb_blocks.clear();
    leader_hb_hash=THASH_id();
    round_local.clear();
    block_meta.clear();
    // clear_round_journal();
    // tx_sent удалён: см. комментарий в hb.cpp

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
            DBG(logNode("commit END: tree kept folded=%s (fold %lld us)", cur.str().c_str(), dt));
        }
        else
        {
            logNode("commit END: mismatch folded=%s expected=%s -> reload", cur.str().c_str(), expected.str().c_str());
            root=getRoot(db_state.get(),prev_block);
        }
    }

    // Диагностика утечки: после коммита (когда всё записано и почищено)
    // перечитываем root из БД и меряем RSS до/после reload и trim.
    if(this_node_name.container=="n1" && prev_block.valid()
       && prev_block->blockInfo.valid()
       && prev_block->blockInfo->heart_beat.valid()
       && prev_block->blockInfo->heart_beat->new_epoch % 10 == 0)
    {
        auto read_rss=[]()->long{
            long r=0;
            if(FILE* f=fopen("/proc/self/status","r")) {
                char line[256];
                while(fgets(line,sizeof(line),f))
                    if(sscanf(line,"VmRSS: %ld kB",&r)==1) break;
                fclose(f);
            }
            return r;
        };
        long rss2=read_rss();
        root=getRoot(db_state.get(), prev_block);
        long rss3=read_rss();
        malloc_trim(0);
        long rss4=read_rss();
        logNode("MEMRELOAD epoch=%lld rss %ld -> %ld (reload root) -> %ld (trim) MB",
                (long long)prev_block->blockInfo->heart_beat->new_epoch,
                rss2/1024, rss3/1024, rss4/1024);
#ifdef MEMLEAK_CHECK
        {
            // extern int get_global_refcount();
            logNode("REFCOUNT-DUMP epoch=%lld begin",
                    (long long)prev_block->blockInfo->heart_beat->new_epoch);
            get_global_refcount();
        }
#endif
    }
    process_pending_offers();
}

void add_accepted(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n, BlockMetaFull* mf, std::map<THASH_id, REF_getter<MsgData::ValidateBlockCERT> >& accepted, const i128& minstake, uint32_t src_ver)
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
            stakes[z.first]+=mf->getPrevStake(x.first);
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
    // A vote can be replayed (retransmission, self-loopback).
    // It is the same signature and stake, not a second vote: adding the
    // signature to the aggregate again would corrupt it.
    if(accepted[h]->node_validators.count(n))
        return;
    accepted[h]->agg_sig.add(r->sig);
    accepted[h]->node_validators.insert({n, src_ver});
}


bool Node::Service::ValidateBlockRSP(const MsgData::ValidateBlockRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;
    // logNode("ValidateBlockRSP @33");
    if(sync_in_progress)
    {
    }
    DBG(logNode("ValidateBlockRSP: atthash %s from %s",r->blockInfo->att_data_hash.str().c_str(),src_node.container.c_str());)
    // без этого ниже разыменование пустых REF (в дебаге бросает, в релизе сегфолт)
    if(!r->blockInfo.valid() || !r->blockInfo->heart_beat.valid())
        { logNode("ValidateBlockRSP: no blockInfo/heart_beat -> skip"); return true; }

    {   // отладка догона: только если скип реально задан
        auto sk=catchup_skip_until();
        if(sk>0 && r->blockInfo->heart_beat->new_epoch <= sk) return true;
    }

    // Голос — это предложение: ничего не отсекаем по эпохе/базе, иначе
    // отставшая нода никогда не соберёт кворум и не сможет догнать.

    auto mf=getMetaFull();

    // if(!bt.block_status.valid())
    //     throw CommonError("if(!bt.block_status.valid())");

    // Голос подписан ключом версии key_id; проверяем именно им.
    auto nd_for_pk=cells::getNodeNoCreateConst(root.get(), db_state.get(), r->node_validator);
    if(!nd_for_pk.valid())
    {
        logNode("ValidateBlockRSP: unknown node %s -> skip", r->node_validator.container.c_str());
        return true;
    }
    if(r->key_id >= nd_for_pk->bls_keys_count())
    {
        logNode("ValidateBlockRSP: bad keyId=%u for %s -> skip",
                (unsigned)r->key_id, r->node_validator.container.c_str());
        return true;
    }
    if(!r->verify(nd_for_pk->get_bls_key(r->key_id)))
    {
        logNode("if(!r->verify(*pk))");
        return true;
    }

    // Слеш-контейнер: (нода, keyId, эпоха) -> blockInfo_hash -> голос.
    // Два разных blockInfo в одной эпохе от одной ноды (одной версии ключа) =
    // доказательство эквивокации.
    {
        const int64_t ep = r->blockInfo->heart_beat->new_epoch;
        const THASH_id bh = r->blockInfo->getHash();
        auto &by_ep = slash_votes[r->node_validator][r->key_id][ep];
        auto it = by_ep.find(bh);
        if (it == by_ep.end())
        {
            if (!by_ep.empty())
            {
                logErr2("EQUIVOCATION node=%s keyId=%u epoch=%lld blockA=%s blockB=%s",
                        r->node_validator.container.c_str(), (unsigned)r->key_id,
                        (long long)ep, by_ep.begin()->first.str().c_str(), bh.str().c_str());
            }
            by_ep[bh] = r;
        }
        // тот же blockInfo — дубль, ничего не делаем
    }

    if(false)
    {
    }
    auto h=r->blockInfo->getHash();
    // A late vote for an older (or future) height must not enter the current
    // height aggregation: one old committee certificate in bt would poison
    // winner selection and make all current votes lose.  It is still kept in
    // slash_votes as evidence, which is enough for equivocation/abort proofs.
    const bool current_vote = r->blockInfo->prev_root == prev_root_hash_Z()
        && r->blockInfo->heart_beat->new_epoch == epoch_current();
    REF_getter<MsgData::BlockCERT> bcm;
    if(current_vote)
    {
        bcm=slot_blockcert(r->blockInfo->heart_beat->new_epoch);
        if(!bcm.valid())
            bcm=new MsgData::BlockCERT;
        i128 minstake=i128(0);
        auto vv=cells::getValuesNoCreateConst(root.get(), db_state.get());
        if(vv.valid()) minstake=i128(vv->getValue("validator_min_stake"));
        add_accepted(r,r->node_validator,mf.get(),bcm->m_ValidateBlockCERT,minstake,r->key_id);
        if(!bcm->m_ValidateBlockCERT.empty())
            slot_put(r->blockInfo->heart_beat->new_epoch,"blockcert",bcm);
        if(r->node_validator==this_node_name)
            slot_put(r->blockInfo->heart_beat->new_epoch,"my_block_signature",r);
    }

    // Byzantine test hook: on seeing the other candidate for the same chain
    // position, sign it too and broadcast the conflicting vote.  This bypasses
    // the durable own-vote fence on purpose and is enabled only by
    // double_sign=<node>.
    if(byzantine_env("double_sign")
       && r->node_validator != this_node_name
       && r->blockInfo->prev_root == prev_root_hash_Z()
       && r->blockInfo->heart_beat->new_epoch == epoch_current())
    {
        const int64_t ep=r->blockInfo->heart_beat->new_epoch;
        auto mv=my_block_votes.find(ep);
        if(mv!=my_block_votes.end() && mv->second != r->blockInfo->getHash()
           && byzantine_double_signed.insert(ep).second)
        {
            auto kid=my_bls_key_id();
            if(kid)
            {
                REF_getter<MsgData::ValidateBlockRSP> d=new MsgData::ValidateBlockRSP;
                d->blockInfo=r->blockInfo;
                d->node_validator=this_node_name;
                d->key_id=*kid;
                d->sign(my_sk_bls);
                broadcast_MsgEvent_via_broadcaster(d.get(),mf->tree_all_nodes);
                logNode("byzantine_double_sign: node=%s epoch=%lld first=%s second=%s",
                        this_node_name.container.c_str(),(long long)ep,
                        mv->second.str().c_str(),r->blockInfo->getHash().str().c_str());
            }
        }
    }

#ifdef DEBUG
    if(bcm.valid())
    {
        size_t hashes=bcm->m_ValidateBlockCERT.size(), votes=0;
        std::string hs;
        for(auto& z:bcm->m_ValidateBlockCERT)
        {
            votes+=z.second->node_validators.size();
            hs+=z.first.str().substr(0,8)+":"+std::to_string(z.second->node_validators.size())+" ";
        }
        logNode("votes: hashes=%zu total=%zu [%s]", hashes, votes, hs.c_str());
    }
#endif
    // if(current_vote)
    //     persist_round_journal(r->node_validator == this_node_name);

    sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_VALIDATE_BLOCK_END,NULL,NULL,0.05,this));

    XPASS;
    return true;
}

bool Node::Service::merge_blockcert_cert(int64_t height,
                                          const REF_getter<MsgData::ValidateBlockCERT>& cert)
{
    if(!cert.valid() || !cert->blockInfo.valid() || !cert->blockInfo->heart_beat.valid())
        return false;
    if(cert->blockInfo->prev_root != prev_root_hash_Z()
       || cert->blockInfo->heart_beat->new_epoch != height)
        return false;
    auto mf=getMetaFull();
    bool in_full=false, in_com=false;
    if(!verify_block_cert_level(cert,mf.get(),&in_full,&in_com))
        return false;

    auto bcm=slot_blockcert(height);
    if(!bcm.valid())
        bcm=new MsgData::BlockCERT;
    const THASH_id key=cert->blockInfo->getHash();
    auto it=bcm->m_ValidateBlockCERT.find(key);
    bool changed=false;
    if(it==bcm->m_ValidateBlockCERT.end())
    {
        bcm->m_ValidateBlockCERT[key]=cert;
        changed=true;
    }
    else
    {
        auto cur=it->second;
        if(!cur.valid() || !cur->blockInfo.valid() || cur->getHash()==cert->getHash())
            return false;
        bool cur_full=false, cur_com=false;
        bool cur_ok=verify_block_cert_level(cur,mf.get(),&cur_full,&cur_com);
        bool replace=!cur_ok;
        if(cur_ok)
        {
            const int in_rank=(in_full?2:0)+(in_com?1:0);
            const int cur_rank=(cur_full?2:0)+(cur_com?1:0);
            auto is_superset=[](const std::map<NODE_id,uint32_t>& a,
                                const std::map<NODE_id,uint32_t>& b) {
                for(auto &z: b)
                {
                    auto it=a.find(z.first);
                    if(it==a.end() || it->second!=z.second)
                        return false;
                }
                return true;
            };
            const bool in_sup=is_superset(cert->node_validators,cur->node_validators);
            const bool cur_sup=is_superset(cur->node_validators,cert->node_validators);
            if(in_rank>cur_rank)
                replace=true;
            else if(in_rank==cur_rank)
            {
                if(in_sup && !cur_sup)
                    replace=true;
                else if(cert->node_validators.size()>cur->node_validators.size())
                    replace=true;
            }
        }
        if(replace)
        {
            bcm->m_ValidateBlockCERT[key]=cert;
            changed=true;
        }
    }
    if(changed)
        slot_put(height,"blockcert",bcm);
    return changed;
}

void Node::Service::try_commit_block_cert(const REF_getter<MsgData::ValidateBlockCERT>& cert)
{
    if(!cert.valid() || !cert->blockInfo.valid() || !cert->blockInfo->heart_beat.valid())
        return;
    if(cert->blockInfo->prev_root != prev_root_hash_Z()
       || cert->blockInfo->heart_beat->new_epoch != epoch_current())
        return;
    const THASH_id att_hash=cert->blockInfo->att_data_hash;
    if(att_hash.container.empty())
        return;
    auto av=data_cache_get(att_hash);
    if(av.valid())
    {
        auto *att=dynamic_cast<MsgData::attachment_data*>(av.get());
        if(att)
            commit_block_cert_if_current(cert, REF_getter<MsgData::attachment_data>(att));
        return;
    }
    auto mf=getMetaFull();
    std::string ip;
    for(auto &z: cert->node_validators)
    {
        auto p=mf->getIP(z.first);
        if(p && !p->empty()) { ip=*p; break; }
    }
    if(ip.empty())
    {
        auto p=mf->getIP(mf->leader().name);
        if(p) ip=*p;
    }
    if(ip.empty())
        return;
    for(auto &z: dl_tasks)
        if(z.second.need==att_hash)
            return;
    async_dl(att_hash, ip, [this,cert,att_hash](bool ok)->void {
        if(!ok) return;
        auto av2=data_cache_get(att_hash);
        auto *att=dynamic_cast<MsgData::attachment_data*>(av2.get());
        if(att)
            commit_block_cert_if_current(cert, REF_getter<MsgData::attachment_data>(att));
    });
}

void Node::Service::try_stage_block_cert(const REF_getter<MsgData::ValidateBlockCERT>& cert)
{
    if(!cert.valid() || !cert->blockInfo.valid() || !cert->blockInfo->heart_beat.valid())
        return;
    if(cert->blockInfo->prev_root != prev_root_hash_Z()
       || cert->blockInfo->heart_beat->new_epoch != epoch_current())
        return;
    const THASH_id att_hash=cert->blockInfo->att_data_hash;
    if(att_hash.container.empty())
        return;
    auto av=data_cache_get(att_hash);
    if(av.valid())
    {
        apply_certified_block(cert->blockInfo);
        return;
    }
    auto mf=getMetaFull();
    std::string ip;
    for(auto &z: cert->node_validators)
    {
        auto p=mf->getIP(z.first);
        if(p && !p->empty()) { ip=*p; break; }
    }
    if(ip.empty()) return;
    for(auto &z: dl_tasks)
        if(z.second.need==att_hash)
            return;
    async_dl(att_hash, ip, [this,cert,att_hash](bool ok)->void {
        if(!ok) return;
        auto av2=data_cache_get(att_hash);
        auto *att=dynamic_cast<MsgData::attachment_data*>(av2.get());
        if(att)
            apply_certified_block(cert->blockInfo);
    });
}

void Node::Service::try_stage_offer_candidate()
{
    auto mf=getMetaFull();
    if(mf->isMemberCommitte(this_node_name))
        return;
    const int64_t ep=epoch_current();
    auto &rl=local_round(ep);
    if(rl.processed || rl.diff_applied)
        return;
    auto offer=slot_offer(ep);
    if(!offer.valid())
        return;
    auto bc=slot_blockcert(ep);
    if(!bc.valid())
        return;
    const THASH_id oh=offer->getHash();
    for(auto &z: bc->m_ValidateBlockCERT)
    {
        auto c=z.second;
        if(!c.valid() || !c->blockInfo.valid() || !c->blockInfo->heart_beat.valid())
            continue;
        if(c->blockInfo->offer_hash != oh
           || c->blockInfo->prev_root != prev_root_hash_Z()
           || c->blockInfo->heart_beat->new_epoch != ep)
            continue;
        try_stage_block_cert(c);
        return;
    }
}

void Node::Service::ensure_cached_cert_progress()
{
    const int64_t ep=epoch_current();
    auto bc=slot_blockcert(ep);
    if(!bc.valid())
        return;
    auto mf=getMetaFull();
    THASH_id wc,wa;
    bool qc=false,qa=false;
    round_quorum(mf.get(),wc,qc,wa,qa);
    if(qa && wa.container.size())
    {
        auto it=bc->m_ValidateBlockCERT.find(wa);
        if(it!=bc->m_ValidateBlockCERT.end() && it->second.valid())
        {
            try_commit_block_cert(it->second);
            return;
        }
    }
    if(qc && wc.container.size())
    {
        auto it=bc->m_ValidateBlockCERT.find(wc);
        if(it!=bc->m_ValidateBlockCERT.end() && it->second.valid())
            try_stage_block_cert(it->second);
        return;
    }
    // A non-committee validator may still need to apply a candidate from the
    // offer it received even when the committee is split and no committee
    // certificate can form.  One valid vote is enough to supply BlockInfo.
    try_stage_offer_candidate();
}

bool Node::Service::BlockCERT(const MsgData::BlockCERT* r,
                              const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    if(!r)
        return true;
    auto mf=getMetaFull();
    const int64_t ep=epoch_current();
    for(auto &z: r->m_ValidateBlockCERT)
    {
        auto c=z.second;
        if(!c.valid() || !c->blockInfo.valid() || !c->blockInfo->heart_beat.valid())
            continue;
        if(c->blockInfo->prev_root != prev_root_hash_Z()
           || c->blockInfo->heart_beat->new_epoch != ep)
            continue;
        bool full=false, committee=false;
        if(!verify_block_cert_level(c,mf.get(),&full,&committee))
            continue;
        merge_blockcert_cert(ep,c);
    }
    ensure_cached_cert_progress();
    return true;
}

void Node::Service::ALARM_VALIDATE_BLOCK_END()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    const int64_t ep=epoch_current();
    auto bc=slot_blockcert(ep);
    THASH_id winner_all, winner_com;
    bool quorum_committe=false;
    bool quorum_all=false;
    round_quorum(mf.get(), winner_com, quorum_committe, winner_all, quorum_all);

    DBG(logNode("ALARM_VALIDATE_BLOCK_END: quorum_committe %d",quorum_committe));
    DBG(logNode("ALARM_VALIDATE_BLOCK_END: quorum_all %d",quorum_all));
    if(bc.valid() && quorum_all && winner_all.container.size())
    {
        auto it=bc->m_ValidateBlockCERT.find(winner_all);
        if(it!=bc->m_ValidateBlockCERT.end() && it->second.valid())
        {
            try_commit_block_cert(it->second);
            return;
        }
    }
    if(bc.valid() && quorum_committe && winner_com.container.size())
    {
        auto it=bc->m_ValidateBlockCERT.find(winner_com);
        if(it!=bc->m_ValidateBlockCERT.end() && it->second.valid())
            try_stage_block_cert(it->second);
    }
    else
    {
        try_stage_offer_candidate();
    }
    // Safety is decided by quorum_all / the no-quorum abort proof, not by
    // comparing committee and total local maxima.  A full certificate commits
    // above; otherwise the round may be aborted by the complete no-quorum proof.
    maybe_create_abort_offer();
}

void Node::Service::commit_block_cert_if_current(const REF_getter<MsgData::ValidateBlockCERT>& cert,
                                                 const REF_getter<MsgData::attachment_data>& att)
{
    MUTEX_INSPECTOR;
    if(!att.valid() || !cert.valid() || !cert->blockInfo.valid())
        return;
    if(cert->blockInfo->heart_beat->new_epoch != epoch_current()
       || cert->blockInfo->prev_root != prev_root_hash_Z())
        return;

    auto mf=getMetaFull();

    if(this_node_name==mf->leader().name)
    {
        std::vector<std::string> nnn;
        for(auto& z: cert->node_validators)
        {
            nnn.push_back(z.first.container);
        }
        logNode("commit_block_cert_if_current: %s",iUtils->join(",",nnn).c_str());

    }

    const int64_t ep=epoch_current();
    auto &rl=local_round(ep);
    if(rl.processed || rl.diff_applied)
    {
        // A split can make a non-committee validator apply the losing
        // candidate first.  If a different candidate's certificate wins,
        // roll back the pending batch to the base and apply the winner
        // before committing; otherwise commitFinalBlock would refuse the
        // batch because its root belongs to the losing block.
        if(!mf->isMemberCommitte(this_node_name) && rl.diff_applied
           && rl.diff_applied_hash.container.size()
           && rl.diff_applied_hash != cert->blockInfo->getHash())
        {
            logNode("commit: switch applied block %s -> cert %s",
                    rl.diff_applied_hash.str().c_str(),
                    cert->blockInfo->getHash().str().c_str());
            root=getRoot(db_state.get(), prev_block);
            db_to_save_Z.clear();
            local_deletes.clear();
            rl.diff_applied=false;
            rl.diff_applied_hash=THASH_id();
            slot_erase(ep,"offer");
            apply_diffs(cert->blockInfo);
            rl.diff_applied=true;
            rl.diff_applied_hash=cert->blockInfo->getHash();
        }
        commitFinalBlock(cert, att);
    }
    else
        finalize_round(att, cert);
}

bool Node::Service::ValidateBlockCERT(const MsgData::ValidateBlockCERT* r, const NODE_id & src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    bool full=false;
    bool committee=false;
    if(!verify_block_cert_level(r,mf.get(),&full,&committee))
        return true;
    data_cache_add(r->getHash(),r);

    // The current height goes into the local BlockCERT map.  Full and
    // committee certificates are then advanced by the same path as a map
    // received over the network; partial certs are just evidence/votes.
    if(r->blockInfo->heart_beat->new_epoch == epoch_current()
       && r->blockInfo->prev_root == prev_root_hash_Z())
    {
        auto cert=REF_getter<MsgData::ValidateBlockCERT>(r);
        merge_blockcert_cert(epoch_current(), cert);
        ensure_cached_cert_progress();
        return true;
    }

    // Height classification:
    //   cert_epoch > local active height -> future, start catch-up;
    //   cert_epoch == local active height with a different base -> fork
    //       (not a catch-up target for this node);
    //   cert_epoch <= committed head -> old, only cache it.
    // Catch-up is driven by the validated certificate broadcast, not by HB.
    const int64_t cert_epoch=r->blockInfo->heart_beat->new_epoch;
    if(cert_epoch > epoch_current())
    {
        head_certs[src_node]=r;
        sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_SYNC_REQUIRED,NULL,NULL,0.2,this));
        return true;
    }
    return true;
}

void Node::Service::ALARM_SYNC_REQUIRED()
{
    MUTEX_INSPECTOR;
    if(head_certs.empty())
        return;
    if(sync_in_progress)
    {
        // Head certificates arrive repeatedly while the first request is in
        // flight.  Starting a second sync interleaves granules from different
        // responses and corrupts the reconstructed root.
        head_certs.clear();
        return;
    }
    auto mf=getMetaFull();
    int64_t best=-1;
    std::vector<std::pair<NODE_id, REF_getter<MsgData::ValidateBlockCERT> > > cand;
    for(auto& z: head_certs)
    {
        auto &c=z.second;
        if(!c.valid() || !c->blockInfo.valid()) continue;
        if(!verify_block_cert(c, mf.get())) continue;      // проверяем по своему стейку
        auto e=(int64_t)c->blockInfo->heart_beat->new_epoch;
        if(e>best) { best=e; cand.clear(); cand.push_back({z.first,c}); }
        else if(e==best) cand.push_back({z.first,c});
    }
    head_certs.clear();
    if(best<0)
        return;
    // With prev_block unset epoch_current() is 0, so a node that missed the
    // very first block would see head epoch 0 == ours 0 and never sync.  Only
    // apply the "head not ahead" shortcut when we already have a previous
    // certificate to base the comparison on.
    if(prev_block.valid() && best <= (int64_t)epoch_current())
        return;
    auto chosen=cand[rand()%cand.size()];
    auto pick=chosen.second;
    auto pick_src=chosen.first;
    logNode("ALARM_SYNC_REQUIRED: head epoch=%lld > ours=%lld", (long long)best, (long long)epoch_current());
    // Серт уже есть, поэтому блок не запрашиваем: сразу синк гранул.
    sync_target = pick;
    // Prefer the node that actually delivered the head certificate: it is live.
    // The signer set of the certificate may contain nodes stopped earlier.
    auto ip=mf->getIP(pick_src);
    if(!ip)
    {
        std::vector<NODE_id> nn;
        for(auto& z:pick->node_validators) nn.push_back(z.first);
        if(nn.empty()) return;
        ip=mf->getIP(nn[rand()%nn.size()]);
    }
    if(!ip) return;
    const int64_t since = (prev_block.valid() && !sync_full)
        ? prev_block->blockInfo->heart_beat->block_timestamp.v : 0;
    if(sync_full)
        sync_fresh_root=true;
    REF_getter<bcEvent::syncGetGranulesREQ> rq =
        new bcEvent::syncGetGranulesREQ(since, this_node_name, getNow().v, ListenerBase::serviceId);
    rq->sign(my_sk_ed);
    sendEvent(*ip, ServiceEnum::Node, rq.get());
    sync_in_progress = true;
    // Arm the watchdog: the selected sync source may still be unresponsive.
    sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_SYNC_WATCHDOG,NULL,NULL,SYNC_WATCHDOG_SEC,this));
}
