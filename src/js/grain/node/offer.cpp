#include "nodeService.h"
#include "tools_mt.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"

bool Node::Service::PushOfferCERT(const MsgData::PushOfferCERT* r, const NODE_id & src_node, const route_t& route)
{
    if(epoch_current() < catchup_skip_until()) return true;   // отладка догона
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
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
        logNode("PushOfferCERT: batch cleared, state verified");
        if(!bt.pushOfferREQ.valid())
            throw CommonError("if(!bt.pushOfferREQ.valid())");
        if(!bt.pushOfferCERT.valid())    
            throw CommonError("if(!bt.pushOfferCERT.valid())");
        if(bt.pushOfferREQ->getHash()!=bt.pushOfferCERT->offer_hash)
            throw CommonError("if(bt.pushOfferREQ->getHash()!=bt.pushOfferCERT->offer_hash)");
        // if(!bt.hb.valid()) 
        //     throw CommonError("if(!bt.hb.valid()) ");
        auto d=data_cache_get(r->offer_hash);
        if(!d.valid())
            throw CommonError("if(!d.valid())");
        auto dd=dynamic_cast<MsgData::PushOfferREQ*>(d.get());
        if(!dd) throw CommonError("auto dd=dynamic_cast<MsgData::PushOfferREQ*>(d.get());");
        auto h=data_cache_get(dd->blockStartCERT->hb_hash);
        if(!h.valid()) throw CommonError("auto h=data_cache_get(dd->blockStartCERT->hb_hash);");
        auto hb=dynamic_cast<MsgData::HeartBeatREQ*>(h.get());


        //∂r->offer_hash;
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
        i128 stake=i128(0);
        {
            std::vector<blst_cpp::PublicKey> pks;
            // logNode("COMMITTEE size %d, full_stake=%s", (int)mf->committee_vne.size(), mf->full_stake_committe.str().c_str());
            // for(auto& z: mf->committee_vne)
            //     logNode("  COMMITTEE node %s stake=%s", z.name.container.c_str(), z.stake_A.str().c_str());
            // logNode("CERT nodes: %d, full_stake_committe=%s", (int)c->nodes.size(), mf->full_stake_committe.str().c_str());
            for(auto& n: c->nodes)
            {
                // bool ink=mf->isMemberCommitte(n);
                // logNode("  CERT node %s in_committe=%d prev_stake=%s", n.container.c_str(), (int)ink, mf->getPrevStake(n).str().c_str());
                auto p=mf->getBlsPk(n);
                if(!p)
                {

                    logNode("if(!p) 2");
                    return false;

                }
                pks.push_back(*p);

                if(mf->isMemberCommitte(n))
                {
                    stake+=mf->getPrevStake(n);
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
        auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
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

bool Node::Service::PushOfferREQ(const MsgData::PushOfferREQ *r, const NODE_id &src_node, const route_t &route)
{
    MUTEX_INSPECTOR;
    auto h=r->getHash();
    data_cache_add(h,r);
    if(!verify_blockStartCERT(r->blockStartCERT))
    {
        logNode("if(!verify(r->blockStartCERT))");
        return false;

    }
    auto h1=data_cache_get(r->blockStartCERT->hb_hash);
    if(!h1.valid())
        throw CommonError("if(!h1.valid())");
    auto *hb=dynamic_cast<MsgData::HeartBeatREQ*> (h1.get());
    if(!hb)
        throw CommonError("if(!hb)");
    
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];

    // bt.hb=hb;
    // for(auto& z:r-)

    if(!bt.pushOffer_replied)
    {
        REF_getter<MsgData::PushOfferRSP> z=new MsgData::PushOfferRSP;
        z->offer_hash=h;
        z->sig.sign(my_sk_bls,h.container);
        pass_NodeMsgRSP(z.get(),poppedFrontRoute(route));
        bt.pushOffer_replied=true;
        bt.pushOfferREQ=r;
    }
    data_cache_add(r->getHash(),r);
    return true;
}

bool Node::Service::PushOfferRSP(const MsgData::PushOfferRSP* r, const NODE_id & src_node, const route_t& route)
{
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    if(!bt.pushOfferCERT.valid())
        throw CommonError("if(!bt.pushOfferCERT.valid()) $234");
    
    if(r->offer_hash != bt.pushOfferCERT->offer_hash)
    {
        logNode("if(r->offer_hash != bt.pushOfferCERT->offer_hash)");
        return true;
    }
    auto p=mf->getBlsPk(src_node);
    if(!p)
    {
        logNode("if(!p) %s",src_node.container.c_str());
        return true;
    }
    

    if(!r->sig.verify(*p,r->offer_hash.container))
    {
        logNode("if(r->sig.verify(*p,r->offer_hash.container))");
        return true;
    }
    if(!bt.pushOfferCERT->nodes.count(src_node))
    {
        bt.pushOfferCERT->nodes.insert(src_node);
        bt.pushOfferCERT->agg_sig.add(r->sig);
    }
    sendEvent(ServiceEnum::Timer,new timerEvent::ResetAlarm(timers::ALARM_OFFER_END,NULL,NULL,0.05,this));
    return true;
}
void Node::Service::process_offer(const REF_getter<MsgData::PushOfferREQ> & offer,const REF_getter<MsgData::HeartBeatREQ> & hb)
{
    MUTEX_INSPECTOR;

    DBG(logNode("void Node::Service::process_offer"));
    // Батч — общий на ноду и может содержать остатки прошлой попытки/раунда.
    // Исполнение должно начинаться с чистого батча, иначе new_root зависит
    // от истории ноды, а не от (prev_root, offer).
    // Батч чистится в PushOfferCERT — на границе получения серта оффера.
    auto prev_root_hash=prev_root_hash_Z();
    b_params b;
    b.meta=getMetaFull();
    
    bool err = false;

    // Лидер детерминирован слотом: блок должен прийти от current_leader().
    // cli.node_leader (кэш из GetTxREQ) больше не источник истины — иначе нода,
    // пропустившая GetTxREQ (например, после синка), выпадает из раунда.
    // Достройку блока новым лидером это допускает: src_node — текущий лидер,
    // а hb->node_leader может быть предыдущим (кто изначально предложил).
    if (!err)
    {

        MUTEX_INSPECTOR;
        // auto new_root_hash =
        // auto d=data_cache_get(offer);
        // if(!d.valid())
        // {
        //     logNode("cannot find offer");
        //     return;
        // }
        // auto validateBlockREQ = dynamic_cast<MsgData::PushOfferREQ*>(d.get());
        // if(!validateBlockREQ)
        // {
        //     logNode("if(!t.validateBlockREQ.valid())");
        //     return;
        // }
        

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
        {
            // auto d2=data_cache_get(offer);
            // if(!d2.valid())
            // {
            //     logNode("if(!offer.valid())");
            //     return;
            // }
            // auto offr=dynamic_cast<MsgData::PushOfferREQ*>(d2.get());
            // if(!offr)
            // {
            //     logNode("if(!offr)");
            //     return;
            // }
            // b.pushOfferREQ=offr;
        }
        b.hb=hb;
        // {
        //     auto d3=data_cache_get(b.pushOfferREQ->blockStartCERT->hb_hash);
        //     if(!d3.valid())
        //     {
        //         logNode("if(!d3.valid())");
        //         return;
        //     }
        //     b.hb=dynamic_cast<MsgData::HeartBeatREQ*> (d3.get());
        //     if(!b.hb.valid())
        //     {
        //         logNode("if(!b.hb.valid())");
        //         return;
        //     }
        // }
        
        // b.hb=l_blocks[prev_root_hash_Z()].block_status;
        // Корень ДО этого субблока: для sb_0 — база раунда (hb->prev_root_hash_1),
        // для остальных — корень, накопленный предыдущими субблоками.
        // proceed_merkle до execute_block безвреден: на чистом дереве даёт текущий корень,
        // его дамп потом перезапишется внутри execute_block.
        // const THASH_id prev_root = (subblock == 0)
        //     ? b.blockStatusREQ->hb->prev_root_hash_1
        //     : proceed_merkle_on_transaction_pool_hashers(root, db_to_save_Z);
        // База должна совпадать с заявленной в hb/prev_root, иначе это чужое
        // состояние (двойное исполнение, остатки прошлого раунда) — исполнять нельзя.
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
                logNode("[DIAG] root mismatch -> reload from granule");
                root = getRoot(db_state.get(), prev_block);
                _db_to_save chk2;
                pre = proceed_merkle_on_transaction_pool_hashers(root, chk2);
                logNode("[DIAG] after reload: folded=%s expected=%s", pre.str().c_str(), expected.str().c_str());
                if(pre != expected)
                {
                    logNode("[DIAG] root still mismatch -> skip execution");
                    return;
                }
            }
            // меркл-узлы проверки остались в chk/chk2 и уже выброшены
        }
        // Серт оффера — источник наград и часть BlockInfo. Без него не исполняем:
        // иначе награды станут зависеть от локального состояния.
        {
            auto &btc=l_blocks[{prev_root_hash_Z(), b.meta->round}];
            b.offer_cert=btc.pushOfferCERT;
            if(!b.offer_cert.valid())
            {
                logNode("process_offer: no offer_cert -> skip execution");
                db_to_save_Z.cells.clear();
                return;
            }
            DBG(logNode("process_offer: offer_cert %s nodes=%zu",
                    b.offer_cert->getHash().str().c_str(), (size_t)b.offer_cert->nodes.size()));
        }
        auto new_root_hash = execute_block(b, b.hb,offer.get());
                
        std::map<std::string, std::string> diffs;
        for(auto& z:db_to_save_Z.cells)
        {
            if(z.first.size()==32)
            {
                diffs[z.first]=z.second;
            }
        }
        std::vector<THASH_id> tx_hashes;
        for(auto & z:offer->transaction_bodies)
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
        REF_getter<MsgData::BlockInfo> blockInfo = new MsgData::BlockInfo(new_root_hash,b.att_data->getHash(), offer->getHash(),prev_root_hash_Z(),b.hb,b.offer_cert->getHash());
        DBG(logNode("process_offer: blockInfo %s",blockInfo->dump().c_str()));
        DBG(logNode("process_offer: blockInfo %s",blockInfo->getHash().str().c_str()));

        REF_getter<MsgData::ValidateBlockRSP> rsp = new MsgData::ValidateBlockRSP();

        rsp->blockInfo = blockInfo;
        // if (getenv("MTJS_TREE_DUMP")) {
        //     std::string dbg;
        //     for (auto& z : diffs)
        //         dbg += base16::encode(z.first).substr(0,12) + ":" +
        //                base16::encode(blake2b_hash(z.second).container).substr(0,12) + " ";
        //     logNode("[DIAG leader diff] n=%zu %s", diffs.size(), dbg.c_str());
        // }
        // rsp->att_data = t.att_data;

        data_cache_add(b.att_data->getHash(),b.att_data.get());

        rsp->node_validator = this_node_name;
        rsp->sign(my_sk_bls);


        broadcast_MsgEvent_via_broadcaster(rsp.get(),b.meta->tree_all_nodes);
        // pass_NodeMsgRSP(rsp.get(), route);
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

