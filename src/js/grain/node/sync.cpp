#include "blake2bHasher.h"
#include "commonError.h"
#include "NODE_id.h"
#include "REF.h"
#include "ioBuffer.h"
#include "bcEvent.h"
#include "listenerBase.h"
#include "mutexInspector.h"
#include "nodeService.h"
#include <cstdlib>
#include <cstddef>
#include "tools_mt.h"
std::pair<std::string,std::string> splice(const std::string& id)
{
    switch(id.size())
    {
    case 0:
        return {"",""};
    case 1:
        return {"",id};
    case 2:
        return {id.substr(0,1),id.substr(1,1)};
    case 3:
        return {id.substr(0,2),id.substr(2,1)};
    case 4:
        return {id.substr(0,3),id.substr(3,1)};
    case 32:
        return {id.substr(0,4),id.substr(4,28)};
    default:
        throw CommonError("defauil switch(id.size())");
    }
}

void Node::Service::collect_granules_since_blocktimestamp(Cellable *c, IDatabase *db, TIME_mks block_timestamp, std::vector<std::pair<std::string,std::string>>&dbdump, int64_t& cnt, const route_t &route)
{
    
    auto eligible = [&](const Cellable* x) {
        // since=0 -> полный синк: включаем и генезисные ячейки (timestamp 0),
        // иначе они не попадут в пересборку и root не сойдётся.
        if (block_timestamp.v == 0) return x->last_block_timestamp.v >= 0;
        return x->last_block_timestamp > block_timestamp;
    };
    if(c->m_id.size()==28 && eligible(c))
    {
        dbdump.push_back({c->getDbId(),c->getBuffer_mx()});
        cnt++;
    }
    for(auto& x:c->children_hashes)
    {
        auto cc=cells::getLeafNoCreate(c,db,x.first,true);
        if(!cc.valid())
        {
            // лист отсутствует локально либо хеш не сошёлся с родителем —
            // раньше это был разыменованный NULL. Отдаём неполное дерево,
            // клиент поймает это по несовпадению root hash.
            logNode("[collect_granules] getLeafNoCreate NULL for %s (stale local root)",base16::encode(x.first).c_str());
            continue;
        }
        if(eligible(cc.get()))
            collect_granules_since_blocktimestamp(cc.get(),db,block_timestamp,dbdump,cnt,route);
    }
    if(dbdump.size() > 10)
    {
        passEvent(new bcEvent::syncGetGranulesRSP(prev_root_hash_Z(), this_node_name,dbdump,cnt++,false,"",poppedFrontRoute(route)));
        dbdump.clear();
    }
}
bool Node::Service::syncGetGranulesREQ(const bcEvent::syncGetGranulesREQ*e)
{
    std::vector<std::pair<std::string,std::string>> ret;
    std::string rg;
    int err=db_state->getGranule("",& rg);
    if(err)
    {
        logNode("root granule not found");
        return true;
    }
    auto root_hash=blake2b_hash(rg);
    auto n=cells::getNodeNoCreateConst(root.get(),db_state.get(),e->src_node);
    if(!n.valid())
    {
        logNode("[syncGetGranulesREQ] node %s not found", e->src_node.container.c_str());
        return true;
    }
    if(!e->verify(n->get_ed_pk()))
    {
        logNode("if(!e->verify(n->get_ed_pk()))");
        return true;
    }

    // ── anti-replay ───────────────────────────────────────────────────────────
    // Подпись уже проверена. current_time — свой, монотонный, счётчик запросов
    // (iUtils->getNow().v, микросекунды). Повтор того же REQ отклоняется по
    // монотонности, вне окна — по свежести, а размер запрашиваемой дельты
    // ограничен, чтобы реплей/мусорный since не заставлял отдавать весь чейн.
    const int64_t now=getNow().v;
    static constexpr int64_t SYNC_REQ_TTL_MKS   = 30LL*1000*1000;   // 30 s

    if(e->current_time<=0 || e->current_time>now+SYNC_REQ_TTL_MKS/2)
    {
        logNode("[syncGetGranulesREQ] bad current_time now=%lld req=%lld",
                (long long)now,(long long)e->current_time);
        return true;
    }
    if(now-e->current_time>SYNC_REQ_TTL_MKS)
    {
        logNode("[syncGetGranulesREQ] expired request age=%lld mks",(long long)(now-e->current_time));
        return true;
    }
    {
        auto it=last_sync_req_time.find(e->src_node);
        if(it!=last_sync_req_time.end() && e->current_time<=it->second)
        {
            logNode("[syncGetGranulesREQ] replay from %s: %lld <= %lld",
                    e->src_node.container.c_str(),(long long)e->current_time,(long long)it->second);
            return true;
        }
        last_sync_req_time[e->src_node]=e->current_time;
    }
    if(e->since_block_timestamp>e->current_time)
    {
        logNode("[syncGetGranulesREQ] since_block_timestamp in the future");
        return true;
    }
    // Анти-реплей уже обеспечен: TTL запроса (30 s) + монотонный current_time на узел.
    // Ограничение "delta" здесь только мешало догонять после долгого простоя:
    // узел, отставший больше чем на час, получал отказ вечно.
    // Размер ответа и так ограничен пачками (см. collect_granules_since_blocktimestamp).

    int64_t cnt=0;
    // The in-memory root may already contain an uncommitted block (processed
    // offer / applied diffs).  Serving that dirty tree together with the
    // committed root hash makes the receiver reconstruct a different root.
    // Read the committed root from RocksDB for the sync response.
    REF_getter<Cellable> committed_root=getRoot(db_state.get(), prev_block);
    collect_granules_since_blocktimestamp(committed_root.get(),db_state.get(),TIME_mks{e->since_block_timestamp},ret,cnt,e->route);

    // prev_block отдаём вместе с финальной пачкой: без него клиент не может
    // обновить prev_root_hash_Z()/epoch_current()/current_leader().
    std::string prev_block_buf;
    if(prev_block.valid())
        prev_block_buf=prev_block->getBuffer();

    passEvent(new bcEvent::syncGetGranulesRSP(root_hash, this_node_name, ret,cnt, true, prev_block_buf, poppedFrontRoute(e->route)));
    return true;
}
#include "proceed_merkle_on_transaction_pool_hashers.h"
bool Node::Service::syncGetGranulesRSP(const bcEvent::syncGetGranulesRSP* m)
{
    logNode("syncGetGranulesRSP");
    const int64_t old_epoch=epoch_current();
    sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_SYNC_WATCHDOG,NULL,NULL,SYNC_WATCHDOG_SEC,this));
    // root->replaceLeafNoCreate()
    // getByPathNoCreate()

    // auto newroot=getRoot(db_state.get(),prev_block);
    if (sync_fresh_root)
    {
        // Полная пересборка: удалённые у сервера листья не должны унаследоваться.
        // Пустой root — как при первом запуске (getRoot с пустой БД).
        root = new Cellable(NULL, "");
        sync_fresh_root = false;
        logNode("sync: full rebuild from empty root");
    }
    for(auto& z: m->v)
    {
        if(z.first.size()!=32) throw CommonError("if(z.first.size()!=32)");
        THASH_id h;
        h.container=z.first;
        auto leaf=cells::replaceLeaf(root.get(),db_state.get(), h, NULL,z.second,false);
        // if (leaf.valid()) leaf->setDirty(NULL,leaf->parent->last_block_timestamp);
        logNode("sync: %s",base16::encode(z.first).c_str());
    }
    
    if(!m->done)
        return true;
    else
    {
        // Догон обязан применить то же правило компакции, что и сеть:
        // иначе физически удалённые у сервера тумбстоуны останутся у клиента.
        std::vector<std::string> pruned;
        {
            auto st = cells::getStateNoCreateConst(root.get(), db_state.get());
            if (st.valid() && st->compact_before_ts > sync_old_cutoff) {
                int64_t unlimited = INT64_MAX;
                prune_tombstones(root.get(), db_state.get(), st->compact_before_ts,
                                 unlimited, pruned,
                                 st->compact_before_ts, nullptr);
                logNode("sync: prune by compact_before_ts=%lld removed=%d",
                        (long long)st->compact_before_ts.v, (int)pruned.size());
                sync_old_cutoff = st->compact_before_ts;
            }
        }

        _db_to_save db;
        auto roothash=proceed_merkle_on_transaction_pool_hashers(root.get(),db);
        if(m->root_hash!=roothash)
        {
            // Слияние по дельте не сошлось: у клиента нет части старых ячеек,
            // а сервер по фильтру >since их уже не отдаст. Возвращаемся к
            // закоммиченному состоянию и просим следующий sync с since=0.
            logNode("sync: root hash not matched %s %s -> retry full sync",
                    m->root_hash.str().c_str(),roothash.str().c_str());
            // The delta was not enough (old cells were compacted or the local
            // tree is incomplete).  Return to the committed root, but remember
            // that the next request must be a full sync (since=0).
            sync_in_progress=false;
            sync_full=true;
            sync_fresh_root=false;
            round_local.clear();
            block_meta.clear();
            root=getRoot(db_state.get(),prev_block);
            return true;
        }

        // ── prev_block ────────────────────────────────────────────────────────
        // Без него prev_root_hash_Z()/epoch_current()/current_leader() остаются
        // от старого блока: нода не узнаёт нового лидера и снова просит синк.
        REF_getter<MsgData::ValidateBlockCERT> new_pb=nullptr;
        if(m->prev_block.size())
        {
            new_pb=new MsgData::ValidateBlockCERT;
            inBuffer in(m->prev_block);
            new_pb->unpack2(in);
            if(!verify_block_all(new_pb))
            {
                logNode("sync: prev_block verify failed");
                return true;   // синк не завершаем
            }
            if(new_pb->blockInfo->new_root_hash1!=m->root_hash)
            {
                logNode("sync: prev_block root %s != rsp root %s",
                        new_pb->blockInfo->new_root_hash1.str().c_str(),
                        m->root_hash.str().c_str());
                return true;
            }
        }
        else
        {
            logNode("sync: WARNING RSP without prev_block — epoch/leader останутся от старого блока");
        }

        if(new_pb.valid())
            db.add("...last_block...",m->prev_block);   // иначе после рестарта поднимется старый блок

        db_state->write_granules_batch(db);
        for (auto& id : pruned) {
            if (db.cells.count(id)) continue;   // пересоздана в этой же дельте
            db_state->eraseGranule(id);        // локальная чистка БД
        }

        if(new_pb.valid())
        {
            prev_block=new_pb;
            data_cache_add(prev_block->getHash(),prev_block);
            // After catching up, probe the current unfinalized round
            // immediately instead of waiting for the next commit timeout.
            last_block_commit_time=TIME_mks{};
            hb_lock_clear("sync");
            round_local.clear();
            hb_blocks.clear();
            leader_hb_hash=THASH_id();
            cleanup_slot_cache(old_epoch, epoch_current());
            block_meta.clear();
            // clear_round_journal();
            logNode("sync: done epoch=%lld root=%s",
                    (long long)prev_block->blockInfo->heart_beat->new_epoch,
                    prev_root_hash_Z().str().c_str());
            process_pending_offers();
        }
        else if(sync_target.valid() && sync_target->blockInfo.valid()
                && sync_target->blockInfo->new_root_hash1 == roothash)
        {
            // Синк по head-серту: корень сошёлся -> фиксируем этот блок.
            prev_block = sync_target;
            data_cache_add(prev_block->getHash(),prev_block);
            hb_lock_clear("sync");
            sync_target = nullptr;
            round_local.clear();
            hb_blocks.clear();
            leader_hb_hash=THASH_id();
            cleanup_slot_cache(old_epoch, epoch_current());
            block_meta.clear();
            logNode("sync: done, prev_block adopted from head cert epoch=%lld",
                    (long long)prev_block->blockInfo->heart_beat->new_epoch);
            process_pending_offers();
        }
        else
        {
            logNode("sync: done (prev_block not updated)");
        }
        sendEvent(ServiceEnum::Timer, new timerEvent::StopAlarm(timers::ALARM_SYNC_WATCHDOG,NULL,this));
        sync_full=false;
        sync_in_progress=false;   // последним: до этого момента состояние неконсистентно
    }

    return true;
}
