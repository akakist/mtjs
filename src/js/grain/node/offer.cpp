#include "nodeService.h"
#include "tools_mt.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"
#include "md/md_SlashEvidence.h"

bool Node::Service::PushOfferCERT(const MsgData::PushOfferCERT* r, const NODE_id & src_node, const route_t& route)
{
    // Серт оффера — иммутабельный подписанный объект: кладём в кеш по хешу,
    // чтобы его можно было достать по ссылке (догон, повторная проверка).
    data_cache_add(r->getHash(), r);
    if(epoch_current() < catchup_skip_until()) return true;   // отладка догона
    auto mf=getMetaFull();
    auto &bt=l_blocks[prev_root_hash_Z()];
    if(!verify_pushOfferCERT(r,mf.get()))
    {
        logNode("if(!verify_pushOfferCERT(r,mf.get()))");
        return true;
    }

    if(!bt.pushOfferCERT.valid())
    {
        bt.pushOfferCERT=r;
        DBG(logNode("bt.pushOfferCERT=r;"));
    }
    // Дубль/ре-бродкаст серта не должен исполнять блок повторно.
    if(!bt.processed && mf->isMemberCommitte(this_node_name))
    {
        bt.processed=true;
        // Новый блок начинается здесь: сбрасываем накопленный батч,
        // чтобы исполнение стартовало с чистого листа.
        db_to_save_Z.clear();
        // Состояние должно быть на prev_root из БД. Сверяем свёртку и, если
        // расходится, перезагружаем корневую гранулу. Исполняем только на чистом
        // и проверенном состоянии.
        {
            auto expected=prev_root_hash_Z();
            _db_to_save chk;
            auto cur=proceed_merkle_on_transaction_pool_hashers(root, chk);
            if(expected.container.size() && cur!=expected)
            {
                logNode("PushOfferCERT: state mismatch folded=%s expected=%s -> reload",
                        cur.str().c_str(), expected.str().c_str());
                root=getRoot(db_state.get(), prev_block);
                _db_to_save chk2;
                cur=proceed_merkle_on_transaction_pool_hashers(root, chk2);
                if(cur!=expected)
                {
                    logNode("PushOfferCERT: state still mismatch -> skip execution");
                    return true;
                }
            }
        }
        DBG(logNode("PushOfferCERT: batch cleared, state verified"));
        // Нет нужных данных -> валидировать нечего: пропускаем, не падаем.
        if(!bt.pushOfferREQ.valid() || !bt.pushOfferCERT.valid())
        {
            logNode("PushOfferCERT: no pushOfferREQ/CERT in bt -> skip");
            return true;
        }
        if(bt.pushOfferREQ->getHash()!=bt.pushOfferCERT->offer_hash)
        {
            logNode("PushOfferCERT: cert offer_hash mismatch (%s != %s) -> skip",
                    bt.pushOfferREQ->getHash().str().c_str(),
                    bt.pushOfferCERT->offer_hash.str().c_str());
            return true;
        }
        auto d=data_cache_get(r->offer_hash);
        if(!d.valid())
        {
            logNode("PushOfferCERT: offer %s not in cache -> skip", r->offer_hash.str().c_str());
            return true;
        }
        auto dd=dynamic_cast<MsgData::PushOfferREQ*>(d.get());
        if(!dd)
        {
            logNode("PushOfferCERT: cached %s is not PushOfferREQ -> skip", r->offer_hash.str().c_str());
            return true;
        }
        auto certv=data_cache_get(dd->blockStartCERT_hash);
        auto *cert=dynamic_cast<MsgData::BlockStartCERT*>(certv.get());
        if(!cert)
        {
            logNode("PushOfferCERT: no BlockStartCERT %s in cache -> skip", dd->blockStartCERT_hash.str().c_str());
            return true;
        }
        auto h=data_cache_get(cert->hb_hash);
        if(!h.valid())
        {
            logNode("PushOfferCERT: no hb %s in cache -> skip", cert->hb_hash.str().c_str());
            return true;
        }
        auto hb=dynamic_cast<MsgData::HeartBeatREQ*>(h.get());
        if(!hb)
        {
            logNode("PushOfferCERT: cached %s is not HeartBeatREQ -> skip", cert->hb_hash.str().c_str());
            return true;
        }
       process_offer(bt.pushOfferREQ,hb);
    }
    else if(bt.processed)
    {
        logNode("[DIAG] PushOfferCERT: already processed, skip execution");
    }
    return true;    
}
bool Node::Service::verify_pushOfferCERT(const REF_getter<MsgData::PushOfferCERT> &c, BlockMetaFull* mf)
{
        if(c->nodes.size()==0)
            return false;
        i128 stake=i128(0);
        {
            std::vector<blst_cpp::PublicKey> pks;
            for(auto& n: c->nodes)
            {
                auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), n.first);
                if(!nd.valid())
                {
                    logNode("if(!nd.valid()) 2");
                    return false;
                }
                if(n.second >= nd->bls_keys_count())
                {
                    logNode("verify_pushOfferCERT: bad keyId=%u for %s -> reject",
                            (unsigned)n.second, n.first.container.c_str());
                    return false;
                }
                pks.push_back(nd->get_bls_key(n.second));

                if(mf->isMemberCommitte(n.first))
                {
                    stake+=mf->getPrevStake(n.first);
                }
            }
            if(!c->agg_sig.verify(pks,c->offer_hash.container))
            {
                logNode("if(!h.second->sig.verify(pks,h.first.container))");
                return false;
            }
        }
        bool quorum_committe=stake*100/mf->full_stake_committe > QUORUM;
        if(quorum_committe)
        {
            DBG(logNode("verify_pushOfferCERT: OK"));
            return true;
        }
        else
        {
            logNode("verify_pushOfferCERT: !quorum_committe");
            return false;

        }

}
void Node::Service::ALARM_OFFER_END()
{
        auto mf=getMetaFull();
        auto &bt=l_blocks[prev_root_hash_Z()];
        if(bt.pushOfferCERT_sent)
            return;
        i128 stake=i128(0);
        if(!bt.pushOfferCERT.valid())
        {
            logNode("if(!bt.pushOfferCERT.valid())@@@@@@@@@@@@@@@@@@@@@@@@@@@@@");
            return;

        }
        if(!verify_pushOfferCERT(bt.pushOfferCERT,mf.get()))
        {
            logNode("if(!verify_pushOfferCERT(bt.pushOfferCERT,mf.get()))");
            return;
        }
        {
            DBG(logNode("if(quorum_committe)"));
            broadcast_MsgEvent_via_broadcaster(bt.pushOfferCERT.get(), mf->tree_all_nodes);
            bt.pushOfferCERT_sent=true;

        }


    
}

bool Node::Service::TxCollectionREQ(const MsgData::TxCollection *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    // Кладём без проверки: тело нужно будет при исполнении, а адресация
    // по хешу содержимого гарантирует, что подменить его нельзя.
    auto h=r->getHash();
    data_cache_add(h,r);
    auto mf=getMetaFull();
    auto &bt=l_blocks[prev_root_hash_Z()];
    if(bt.pushOfferREQ.valid() && bt.pushOfferREQ->txs_hash==h
       && mf->isMemberCommitte(this_node_name))
    {
        process_offer(bt.pushOfferREQ, bt.pushOfferREQ->hb);
    }
    process_pending_offers();
    return true;
}

bool Node::Service::PushOfferREQ(const MsgData::PushOfferREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    auto h=r->getHash();
    data_cache_add(h,r);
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
    data_cache_add(r->hb->getHash(), r->hb.get());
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
    auto &bt=l_blocks[prev_root_hash_Z()];
    bt.pushOfferREQ=r;
    bt.hb_0=r->hb;

    // No offer certificate and no PushOfferRSP in v2: the signed offer itself
    // triggers execution on committee members.  Followers that lack the tx
    // collection wait for TxCollectionREQ (which calls process_offer too).
    if(mf->isMemberCommitte(this_node_name))
    {
        if(r->txs_hash.container.empty())
            throw CommonError("if(r->txs_hash.container.empty())");
        if(!data_cache_get(r->txs_hash).valid())
            throw CommonError("if(!data_cache_get(r->txs_hash).valid())");
        // if(r->txs_hash.container.empty())
            process_offer(r, r->hb);
        // else
        //     logNode("PushOfferREQ: tx collection %s not cached yet -> wait",
        //             r->txs_hash.str().c_str());
    }
    return true;
}

bool Node::Service::PushOfferRSP(const MsgData::PushOfferRSP* r, const NODE_id & src_node, const route_t& route)
{
    auto mf=getMetaFull();
    auto &bt=l_blocks[prev_root_hash_Z()];
    if(!bt.pushOfferCERT.valid())
        { logNode("process_offer: no pushOfferCERT -> skip"); return true; }
    
    if(r->offer_hash != bt.pushOfferCERT->offer_hash)
    {
        logNode("if(r->offer_hash != bt.pushOfferCERT->offer_hash)");
        return true;
    }
    auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), src_node);
    if(!nd.valid() || r->key_id >= nd->bls_keys_count())
    {
        logNode("PushOfferRSP: bad node/keyId (%s,%u) -> skip",
                src_node.container.c_str(), (unsigned)r->key_id);
        return true;
    }
    

    if(!r->sig.verify(nd->get_bls_key(r->key_id),r->offer_hash.container))
    {
        logNode("if(r->sig.verify(*p,r->offer_hash.container))");
        return true;
    }
    if(!bt.pushOfferCERT->nodes.count(src_node))
    {
        bt.pushOfferCERT->nodes.insert({src_node, r->key_id});
        bt.pushOfferCERT->agg_sig.add(r->sig);
    }
    sendEvent(ServiceEnum::Timer,new timerEvent::ResetAlarm(timers::ALARM_OFFER_END,NULL,NULL,0.05,this));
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

    auto &btc=l_blocks[prev_root_hash_Z()];
    if(btc.processed)
    {
        logNode("process_offer: already executed this round -> skip");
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
        btc.processed=true;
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
        auto &bt=l_blocks[prev_root_hash_Z()];
        bt.pushOfferREQ=offer;
        bt.hb_0=hb;
        if(mf->isMemberCommitte(this_node_name))
            process_offer(offer,hb);
        if(bt.processed || !mf->isMemberCommitte(this_node_name))
            it=pending_offers.erase(it);
        else
            ++it;
    }
}
