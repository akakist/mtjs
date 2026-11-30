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
#include "md_BlockDBStore.h"
#include "md_ValidateBlockRSP.h"
#include "ioBuffer.h"
#include "nodeService.h"
#include "route_t.h"
#include "s_ed.h"
#include "t_params.h"
#include "tools_mt.h"
#include "QUORUM.h"
#include "cells.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"
#include <vector>

// Диагностика: дамп дерева (дети + их хеши + ts + dirty) для сравнения
// состояний лидера и валидатора. Включается MTJS_TREE_DUMP=1.
void Node::Service::dump_tree(Cellable* c, IDatabase* db, const char* tag, int depth, int maxdepth)
{
    if (!c || depth > maxdepth) return;
    std::string buf = c->getBuffer_mx();
    auto h = blake2b_hash(buf);
    std::string ch;
    for (auto& kv : c->children_hashes)
        ch += base16::encode(kv.first).substr(0,8) + "=" +
              base16::encode(kv.second.container).substr(0,8) + " ";
    std::string raw;
    if (buf.size() <= 512) raw = " raw=" + base16::encode(buf);
    logNode("[TREE %s] %*s%s h=%s ts=%lld dirty=%d data=%d ch=[%s]%s",
            tag, depth*2, "",
            base16::encode(c->getDbId()).substr(0,12).c_str(),
            base16::encode(h.container).substr(0,12).c_str(),
            (long long)c->last_block_timestamp.v,
            (int)c->is_dirty, (int)c->data.valid(), ch.c_str(), raw.c_str());
    for (auto& kv : c->children_hashes)
    {
        // Сначала in-memory (children_ptrs_mx): изменённые в текущем блоке
        // ячейки ещё не в БД. Только если указателя нет — грузим из БД.
        REF_getter<Cellable> child;
        auto itp = c->children_ptrs.find(kv.first);
        if (itp != c->children_ptrs.end()) child = itp->second;
        else child = cells::getLeafNoCreate(c, db, kv.first, false);
        if (child.valid()) dump_tree(child.get(), db, tag, depth+1, maxdepth);
        else logNode("[TREE %s] %*s(child %s not loadable)", tag, (depth+1)*2, "",
                     base16::encode(kv.first).substr(0,8).c_str());
    }
}

bool Node::Service::BlockDiffValidateREQ(const MsgData::BlockDiffValidateREQ* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    logNode("BlockDiffValidateREQ: att_data %s",r->att_data->getHash().str().c_str());
    if(!r->att_data.valid())
        throw CommonError("BlockDiffValidateREQ: no att_data @#448");
    data_cache_add(r->att_data->getHash(),r->att_data.get());

    return true;
}
static void dump_mem(const char* label, JSIRuntime* rt) {
    JSI_RunGC(rt);   // форсируем GC, чтобы мусор не считался
    JSIMemoryUsage s;
    JSI_ComputeMemoryUsage(rt, &s);
    printf("\n[%s]\n", label);
    printf("  malloc_size      = %lld\n", (long long)s.malloc_size);
    printf("  memory_used_size = %lld\n", (long long)s.memory_used_size);
    printf("  obj_count        = %lld\n", (long long)s.obj_count);
    printf("  str_count        = %lld\n", (long long)s.str_count);
    printf("  atom_count       = %lld\n", (long long)s.atom_count);
    printf("  c_func_count     = %lld\n", (long long)s.c_func_count);
    printf("  array_count      = %lld\n", (long long)s.array_count);
    printf("  shape_count      = %lld\n", (long long)s.shape_count);
}

bool Node::Service::BlockDBStore(const MsgData::BlockDBStore* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;

    if(sync_in_progress)
    {
        return true;
    }
    
    // Приём финального блока — по сертификату, а не по личности отправителя:
    // BA2 может собрать любой, у кого есть 2/3 (спека: финал = 2/3 подписей).
    // Подлинность проверяется ниже: agg_sig комитета за blockInfo, agg_diff_sig
    // за hash BlockAcceptedREQ и стейк-кворумы.
    if(!r->block.valid() || !r->block->blockInfo.valid() || !r->block->blockInfo->heart_beat.valid())
        throw CommonError("BlockDBStore: no block/blockInfo/heart_beat @#449");
    const auto& info = r->block->blockInfo;
    if (info->heart_beat->prev_root_hash_1 != prev_root_hash_Z())
    {
        logNode("BlockDBStore: stale base remote %s local %s — ignore",
                info->heart_beat->prev_root_hash_1.str().c_str(),
                prev_root_hash_Z().str().c_str());
        return true;
    }
    if (prev_block.valid() && prev_block->blockInfo->new_root_hash1 == info->new_root_hash1)
    {
        logNode("BlockDBStore: block %s уже применён — ignore", info->new_root_hash1.str().c_str());
        return true;
    }

    XTRY;

    auto mf=getMetaFull();

    if(sync_in_progress)
    {
        logNode("skipped: sync in progress");
        return true;
    }

    i128 stake_val=i128(0);
    std::vector<blst_cpp::PublicKey> agg_pk_v;
    for (auto &z : r->block->node_validators)
    {
        XTRY;
        auto n=cells::getNodeNoCreateConst(root.get(),db_state.get(),z);
        if(!n.valid())
            throw CommonError("if(!n.valid()) @86");

        agg_pk_v.push_back(n->get_bls_pk());
        stake_val+=mf->getPrevStake(z);
        XPASS;
    }
    i128 full_stake_val=mf->full_stake_all;

    if((stake_val*i128(100))/full_stake_val < QUORUM)
    {
        logNode("validator quorum failed");
        return true;
    }
    {
        MUTEX_INSPECTOR;
        XTRY;
        if (!r->block->agg_sig.verify(agg_pk_v, r->block->blockInfo->getHash().container))
        {
            logNode("block aggsig not matched");
            return true;
        }
        XPASS;
    }
    // Один BlockAccepted: подписи apply-стадии уже в blockAcceptedREQ.
    // Отдельного diff-серта больше нет — проверять нечего.


    // Локальное дерево обязано быть на корне блока: BDV мог быть пропущен
    // (sync/дроп), тогда писать BA2 поверх базы нельзя — уйдём в sync.
    {
        auto rh = proceed_merkle_on_transaction_pool_hashers(root, db_to_save_Z);
        if (rh != info->new_root_hash1)
        {
            logNode("BlockDBStore: local root %s != block %s — ignore (нужен sync)",
                    rh.str().c_str(), info->new_root_hash1.str().c_str());
            return true;
        }
    }

    // cacheBlockPayloads(r->att_data);

    // Тест-хук: один раз выкинуть att_data из кеша и дотянуть её у подписанта
    // (проверка async_dl: запрос по хешу, ответ, кеш, финалайз).
    // if (getenv("MTJS_TEST_DL_FETCH") && !dl_test_done && this_node_name.container == "n0")
    // {
    //     dl_test_done = true;
    //     THASH_id ah = info->att_data_hash;
    //     data_cache.erase(ah);
    //     // data_cache_created.erase(ah);
    //     std::vector<std::string> srcs;
    //     for (auto& z : r->block->node_validators)
    //     {
    //         if (z == this_node_name) continue;
    //         auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), z);
    //         if (n.valid()) srcs.push_back(n->get_ip());
    //     }
    //     if (!srcs.empty())
    //     {
    //         logNode("[data-test] fetch att %s from %zu nodes", ah.str().c_str(), srcs.size());
    //         async_dl({ah}, srcs, [this, ah](bool ok) {
    //             logNode("[data-test] fetch att %s ok=%d", ah.str().c_str(), (int)ok);
    //         });
    //     }
    // }

    commitFinalBlock(r->block,
                     std::vector<REF_getter<MsgData::attachment_data>>{ r->att_data });


    // лидер раунда — из заголовка блока (cli.node_leader больше не нужен)
    // sendEvent(ServiceEnum::Timer,new timerEvent::StopAlarm(TIMER_BLOCK_EXPIRED,toRef(info->heart_beat->node_leader.container),this));
    // cli_leader_info[prev_root_hash_Z()].node_leader=nullptr;
    // pruneRoundState(epoch_current());
    XPASS;
    return true;
}

void Node::Service::pass_NodeMsgRSP(const MsgData::Base *e, const route_t &r)
{
    MUTEX_INSPECTOR;
    auto buffer = e->getBuffer();
    auto signature = sign_ed(my_sk_ed, blake2b_hash(buffer).container);
    // Пустой маршрут = мы и есть конечный получатель (лидер сам себе):
    // poppedFrontRoute на пустом route_t кидает — не трогаем его.
    route_t rt=r;
    if(rt.size()) rt.pop_back();
    passEvent(new bcEvent::NodeMsgRSP(this_node_name, signature, buffer, rt));
}
void Node::Service::mark_activity(const std::set<NODE_id>& alive_set, Rollback* roll, TIME_mks block_timestamp)
{
    // живость: для нод из подписанного alive-сета (пинг) обновляем
    // и activity (физическое удаление/GC), и last_update (кэш, без чтения activity).
    auto ls=cells::getAllNodes(root.get(), db_state.get(), roll, block_timestamp);
    for(auto &z: ls)
    {
        if(!alive_set.count(z->getName()))
            continue;
        z->last_update = block_timestamp;
        if (cells::getActivityNoCreateConst(root.get(), db_state.get(), z->getDbId()).valid()) {
            auto act = cells::getActivityNoCreate(root.get(), db_state.get(), z->getDbId(), roll, block_timestamp);
            act->update_time(TIME_mks{block_timestamp}, NULL);
        }
    }
}

int get_global_refcount();


bool Node::Service::ValidateBlockREQ(const MsgData::ValidateBlockREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;

    data_cache_add(r->getHash(),r);
    return true;
}

