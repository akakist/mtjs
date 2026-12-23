#include "nodeService.h"
#include "tools_mt.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"
#include "md/md_SlashEvidence.h"


bool Node::Service::TxCollectionREQ(const MsgData::TxCollection *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    // Кладём без проверки: тело нужно будет при исполнении, а адресация
    // по хешу содержимого гарантирует, что подменить его нельзя.
    auto h=r->getHash();
    data_cache_add(h,r);
    auto mf=getMetaFull();
    const int64_t ep=epoch_current();
    auto offer=slot_offer(ep);
    if(offer.valid() && offer->txs_hash==h
       && mf->isMemberCommitte(this_node_name))
    {
        process_offer(offer, offer->hb);
    }
    process_pending_offers();
    return true;
}

bool Node::Service::PushOfferREQ(const MsgData::PushOfferREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    auto h=r->getHash();
    if(!verify_leader_signed_offer(r))
    {
        logNode("PushOfferREQ: bad leader signature hb=%s",
                r->hb.valid() ? r->hb->getHash().str().c_str() : "(null)");
        return true;
    }
    if(!r->hb.valid())
    {
        logNode("PushOfferREQ: no hb in signed offer");
        return true;
    }
    if(r->hb->prev_root_hash_1 != prev_root_hash_Z()
       || r->hb->new_epoch != epoch_current())
    {
        if(r->hb->new_epoch >= epoch_current())
        {
            pending_offers[r->getHash()]=REF_getter<MsgData::PushOfferREQ>(r);
            logNode("PushOfferREQ: future/base-mismatch hb epoch=%lld base=%s -> pending",
                    (long long)r->hb->new_epoch, r->hb->prev_root_hash_1.str().c_str());
        }
        else
        {
            logNode("PushOfferREQ: stale hb epoch=%lld base=%s -> drop",
                    (long long)r->hb->new_epoch, r->hb->prev_root_hash_1.str().c_str());
        }
        return true;
    }

    auto mf=getMetaFull();
    // One height has one execution offer.  A second, different signed offer is
    // rejected, not stored as an alternative execution candidate.  The first
    // offer also freezes the HB for this height.
    const bool active=activate_offer_for_execution(r);

    // No offer certificate and no PushOfferRSP in v2: the signed offer itself
    // triggers execution on committee members.  Followers that lack the tx
    // collection wait for TxCollectionREQ (which calls process_offer too).
    if(!active)
        return true;
    if(mf->isMemberCommitte(this_node_name))
    {
        if(r->txs_hash.container.empty())
        {
            logNode("PushOfferREQ: empty txs_hash -> wait for TxCollection");
            return true;
        }
        if(!data_cache_get(r->txs_hash).valid())
        {
            // Network may deliver the offer before its TxCollection.  Keep
            // bt.pushOfferREQ; TxCollectionREQ will call process_offer when
            // the collection arrives.
            logNode("PushOfferREQ: tx collection %s not cached yet -> wait",
                    r->txs_hash.str().c_str());
            return true;
        }
        process_offer(r, r->hb);
        // else
        //     logNode("PushOfferREQ: tx collection %s not cached yet -> wait",
        //             r->txs_hash.str().c_str());
    }
    return true;
}

bool Node::Service::activate_offer_for_execution(const REF_getter<MsgData::PushOfferREQ>& offer)
{
    MUTEX_INSPECTOR;
    if(!offer.valid() || !offer->hb.valid())
        return false;
    const int64_t ep=offer->hb->new_epoch;
    auto existing=slot_offer(ep);
    if(existing.valid())
    {
        if(existing->getHash()!=offer->getHash())
        {
            logNode("PushOffer conflict: active=%s incoming=%s -> reject",
                    existing->getHash().str().c_str(),
                    offer->getHash().str().c_str());
            return false;
        }
        auto hb=slot_hb(ep);
        if(!hb.valid())
            slot_put(ep,"hb",offer->hb);
        return true;
    }
    auto hb=slot_hb(ep);
    if(hb.valid() && hb->getHash()!=offer->hb->getHash())
    {
        logNode("PushOffer: hb mismatch for height %lld: cached=%s offer=%s -> reject",
                (long long)ep, hb->getHash().str().c_str(),
                offer->hb->getHash().str().c_str());
        return false;
    }
    if(!hb.valid())
        slot_put(ep,"hb",offer->hb);
    slot_put(ep,"offer",offer);
    return true;
}

void Node::Service::process_offer(const REF_getter<MsgData::PushOfferREQ> & offer,const REF_getter<MsgData::HeartBeatREQ> & hb)
{
    MUTEX_INSPECTOR;
    if(!verify_leader_signed_offer(offer.get()))
    {
        logNode("process_offer: bad leader signature");
        return;
    }
    if(!hb.valid() || !offer->hb.valid()
       || hb->getHash() != offer->hb->getHash())
    {
        logNode("process_offer: hb mismatch");
        return;
    }
    if(hb->prev_root_hash_1 != prev_root_hash_Z()
       || hb->new_epoch != epoch_current())
    {
        logNode("process_offer: stale/future hb epoch=%lld base=%s -> skip",
                (long long)hb->new_epoch, hb->prev_root_hash_1.str().c_str());
        return;
    }
    {
        auto active=slot_offer(hb->new_epoch);
        if(active.valid() && active->getHash()!=offer->getHash())
        {
            logNode("process_offer: offer %s is not active (%s) -> skip",
                    offer->getHash().str().c_str(), active->getHash().str().c_str());
            return;
        }
    }
    // logNode("process_offer");
    // Тела берём из коллекции по ссылке. Нет коллекции -> исполнять нечего.
    REF_getter<MsgData::TxCollection> col;
    if(offer->txs_hash.container.size())
    {
        auto cv=data_cache_get(offer->txs_hash);
        auto *cp=dynamic_cast<MsgData::TxCollection*>(cv.get());
        if(!cp)
        {
            logNode("process_offer: no TxCollection %s -> skip execution",
                    offer->txs_hash.str().c_str());
            return;
        }
        col=cp;
    }
    else
    {
        col=new MsgData::TxCollection;   // пустой блок
    }

    // SlashEvidence едет по хешу в оффере. Нет объекта — исполнить блок
    // нельзя (иначе у одних нод слеш применится, у других нет): skip execution.
    for(auto &h: offer->slash_evidence)
    {
        auto ev=DC_GET(SlashEvidence, h);
        if(!ev.valid())
        {
            logNode("process_offer: no SlashEvidence %s -> skip execution", h.str().c_str());
            return;
        }
    }

    DBG(logNode("void Node::Service::process_offer"));
    // Батч — общий на ноду и может содержать остатки прошлой попытки/раунда.
    // Исполнение должно начинаться с чистого батча, иначе new_root зависит
    // от истории ноды, а не от (prev_root, offer).
    // Батч чистится в PushOfferCERT — на границе получения серта оффера.
    auto prev_root_hash=prev_root_hash_Z();
    b_params b;
    b.meta=getMetaFull();
    b.pushOfferREQ=offer;

    const int64_t ep=offer->hb->new_epoch;
    auto &rl=local_round(ep);
    if(rl.processed || rl.diff_applied)
    {
        logNode("process_offer: already executed/applied this round -> skip");
        return;
    }
    
    bool err = false;

    // Лидер детерминирован слотом: блок должен прийти от current_leader().
    // cli.node_leader (кэш из GetTxREQ) больше не источник истины — иначе нода,
    // пропустившая GetTxREQ (например, после синка), выпадает из раунда.
    // Достройку блока новым лидером это допускает: src_node — текущий лидер,
    // а hb->node_leader может быть предыдущим (кто изначально предложил).
    if (!err)
    {

        MUTEX_INSPECTOR;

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
        b.hb=hb;
        
        {
            // Дешёвая проверка базы: свернуть дерево и сравнить с prev_root.
            // Совпало — в БД не ходим. Не совпало — подтягиваем корневую гранулу
            // (""): getRoot сам сверит её хеш с new_root_hash1 из prev_block и
            // вернёт пустой корень, если гранула не та.
            auto expected = prev_root_hash_Z();
            // проверка базы — на локальном буфере, батч блока не трогаем
            _db_to_save chk;
            auto pre = proceed_merkle_on_transaction_pool_hashers(root, chk);
            DBG(logNode("[DIAG] process_offer PRE: folded=%s expected=%s", pre.str().c_str(), expected.str().c_str()));
            if(expected.container.size() && pre != expected)
            {
                DBG(logNode("[DIAG] root mismatch -> reload from granule"));
                root = getRoot(db_state.get(), prev_block);
                _db_to_save chk2;
                pre = proceed_merkle_on_transaction_pool_hashers(root, chk2);
                // logNode("[DIAG] after reload: folded=%s expected=%s", pre.str().c_str(), expected.str().c_str());
                if(pre != expected)
                {
                    logNode("[DIAG] root still mismatch -> skip execution");
                    return;
                }
            }
            // меркл-узлы проверки остались в chk/chk2 и уже выброшены
        }
        // No offer certificate in v2: rewards fall back to the committee in
        // calc_fee_rewards_nodes; BlockInfo.offer_cert_hash stays empty.
        db_to_save_Z.clear();
        local_deletes.clear();
        rl.processed=true;
        // keyId голоса — по базовому состоянию до исполнения блока.
        auto base_key_id = my_bls_key_id();
        auto new_root_hash = execute_block(b, b.hb,col.get());
                
        std::map<std::string, std::string> diffs;
        for(auto& z:db_to_save_Z.cells)
        {
            if(z.first.size()==32)
            {
                diffs[z.first]=z.second;
            }
        }
        std::vector<THASH_id> tx_hashes;
        for(auto & z:col->txs)
            tx_hashes.push_back(z->getHash());

        {
            std::string all;
            for (auto& z : diffs) all += z.first;
            DBG(logNode("[DIAG] process_offer: diffs=%zu hash=%s", diffs.size(), blake2b_hash(all).str().c_str()));
        }
        b.att_data->tx_hashes = tx_hashes;
        b.att_data->diffs = diffs;
        b.att_data->deletes = local_deletes;
        data_cache_add(b.att_data->getHash(),b.att_data.get());

        // cacheBlockPayloads(t.att_data);
        if(this_node_name.container=="n0")
            logNode("leader %s",b.meta->leader().name.container.c_str());
        // Аттач рассылают ВСЕ валидаторы, а не только лидер: потеря одного
        // сообщения не должна блокировать применение блока у остальных.
        // Исполнение детерминировано, поэтому аттачи у всех одинаковые.
        // Дедуп per-node: в одном процессе могут жить несколько нод (тестовый харнесс),
        // поэтому ключ — (нода, хеш аттача).
        static std::set<std::pair<std::string,THASH_id>> att_broadcast_done;
        if(att_broadcast_done.insert({this_node_name.container, b.att_data->getHash()}).second)
        {
            REF_getter<MsgData::BlockDiffValidateREQ> rq=new MsgData::BlockDiffValidateREQ;
            rq->att_data=b.att_data;
            DBG(logNode("broadcast_MsgEvent_via_broadcaster: att_data %s",rq->att_data->getHash().str().c_str()));
            broadcast_MsgEvent_via_broadcaster(rq.get(),b.meta->tree_all_nodes);
        }
        else
        {
            logNode("[DIAG] att %s already broadcast, skip", b.att_data->getHash().str().c_str());
        }

        DBG(logNode("in blockinfo atthash %s",b.att_data->getHash().str().c_str());)
        REF_getter<MsgData::BlockInfo> blockInfo = new MsgData::BlockInfo(new_root_hash,b.att_data->getHash(), offer->getHash(),prev_root_hash_Z(),b.hb,THASH_id());
        DBG(logNode("process_offer: blockInfo %s",blockInfo->dump().c_str()));
        DBG(logNode("process_offer: blockInfo %s",blockInfo->getHash().str().c_str()));

        REF_getter<MsgData::ValidateBlockRSP> rsp = new MsgData::ValidateBlockRSP();

        rsp->blockInfo = blockInfo;

        data_cache_add(b.att_data->getHash(),b.att_data.get());

        rsp->node_validator = this_node_name;
        if(!base_key_id)
        {
            logNode("process_offer: my bls key not found in node state -> skip vote for %s",
                    blockInfo->getHash().str().c_str());
        }
        else
        {
            const int64_t ep=b.hb->new_epoch;
            if(block_vote_begin(ep, blockInfo))
            {
                rsp->key_id=*base_key_id;
                rsp->sign(my_sk_bls);
                // Persist locally before the broadcast reaches peers; the
                // broadcast tree may not loop back to us.
                ValidateBlockRSP(rsp.get(), this_node_name, route_t());
                broadcast_MsgEvent_via_broadcaster(rsp.get(),b.meta->tree_all_nodes);
            }
            else
            {
                logNode("process_offer: durable vote fence refused block vote epoch=%lld",
                        (long long)ep);
            }
        }
        // pass_NodeMsgRSP(rsp.get(), route);
    }
#ifdef MEMLEAK_CHECK
    // int get_global_refcount()

    // logNode("!!!!!!!!!!!!!! global REF count %d", get_global_refcount());
    // std::vector<std::string> v;
    // root->print_calcers(v);
    // for (auto &z : v)
    // {
    //     printf("calcer %s\n", z.c_str());
    // }
#endif
    return;

}


void Node::Service::process_pending_offers()
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    for(auto it=pending_offers.begin(); it!=pending_offers.end(); )
    {
        auto offer=it->second;
        if(!offer.valid() || !offer->hb.valid())
        {
            it=pending_offers.erase(it);
            continue;
        }
        auto hb=offer->hb;
        if(hb->new_epoch < epoch_current())
        {
            it=pending_offers.erase(it);
            continue;
        }
        if(hb->prev_root_hash_1 != prev_root_hash_Z()
           || hb->new_epoch != epoch_current())
        {
            ++it;
            continue;
        }
        if(!offer->txs_hash.container.empty() && !data_cache_get(offer->txs_hash).valid())
        {
            ++it;
            continue;
        }
        const bool active=activate_offer_for_execution(offer);
        if(!active)
        {
            // A conflicting offer is rejected; it never becomes active.
            it=pending_offers.erase(it);
            continue;
        }
        if(mf->isMemberCommitte(this_node_name))
            process_offer(offer,hb);
        if(local_round(hb->new_epoch).processed || !mf->isMemberCommitte(this_node_name))
            it=pending_offers.erase(it);
        else
            ++it;
    }
}
