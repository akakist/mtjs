#include "md/md_SlashEvidence.h"
#include "nodeService.h"
#include "tools_mt.h"


bool Node::Service::BlockStartCERT(const MsgData::BlockStartCERT *r, const NODE_id &src_node, const route_t &route)
{
    if(!verify_blockStartCERT(r))    
    {
        logNode("if(!verify_blockStartCERT(r))!!!!!!!!!!!!!!!!!!!!!!!!!!!");
        return true;
    }
    data_cache_add(r->getHash(),r);
    // auto mf=getMetaFull();
    // auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    
    // if(!bt.blockStartCERT.valid())
    // {
    //     bt.blockStartCERT=r;
    // }
    // /// Если серт обновился, нод прибавилось, с тем же самым hb, то заменяем
    // if(bt.blockStartCERT->hb_hash==r->hb_hash)
    // {
    //     bt.blockStartCERT=r;
    //     DBG(logNode("set blockStartCERT %s",r->hb_hash.str().c_str()));
    // }
    return true;
}

bool Node::Service::GetTxRSP(const MsgData::GetTxRSP *r, const NODE_id &src_node, const route_t &route)
{
    XTRY;
    MUTEX_INSPECTOR;


    for (auto &z : r->trs)
    {
        THASH_id h = z->getHash();
        if (transaction_pool.count(h)) continue;   // уже проверена при приёме
        // tx от пира проходят ту же проверку, что и от клиента
        if (auto err = check_tx_admission(z))
        {
            logNode("GetTxRSP: drop tx %s from %s: %s", base16::encode(h.container).c_str(),
                    src_node.container.c_str(), err->c_str());
            continue;
        }
        transaction_pool.insert({h, z});
    }
    
    XPASS;
    return true;
}

void Node::Service::ALARM_BLOCK_START_END()
{
        MUTEX_INSPECTOR;
        auto mf=getMetaFull();
        auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
        if(bt.quorum_block_start)
            return;
        i128 stake=i128(0);
        THASH_id winner;
        if(!bt.blockStartCERT.valid())
        {
            logNode("if(!bt.blockStartCERT.valid())@@@@@@@@@@@@@@@@@@@@@@@@@@@@@");
            return;
        }
        // Проверять агрегат нельзя, пока подписей нет: BLST бросает
        // "empty aggregate signature". Опрос из таймера приходит раньше RSP.
        if(bt.blockStartCERT->nodes.empty())
            return;
        
        // for(auto& h: bt.blockStartCERT)
        {
            MUTEX_INSPECTOR;
            std::vector<blst_cpp::PublicKey> pks;
            for(auto& n: bt.blockStartCERT->nodes)
            {
                auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), n.first);
                if(!nd.valid())
                    { logNode("cert: unknown pk %s -> skip", n.first.container.c_str()); return; }
                if(n.second >= nd->bls_keys_count())
                    { logNode("cert: bad keyId=%u for %s -> skip", (unsigned)n.second, n.first.container.c_str()); return; }
                pks.push_back(nd->get_bls_key(n.second));
                stake+=mf->getPrevStake(n.first);
            }
            if(!bt.blockStartCERT->sig.verify(pks,bt.blockStartCERT->hb_hash.container))
                { logNode("cert: aggregate verify failed -> skip"); return; }
        }
        // Кворум без подписантов невозможен: на эпохе 0 full_stake_all ещё
        // не сформирован, и деление даёт мусор. Пустой серт нельзя ни хешировать,
        // ни рассылать — sig.serialize() на пустом агрегате бросает.
        bool quorum_all=(bt.blockStartCERT->nodes.size()>0)
                      && (stake*100/mf->full_stake_all > QUORUM);
        if(quorum_all)
        {
            MUTEX_INSPECTOR;
            DBG(logNode("if(quorum_all)"));
            bt.quorum_block_start=true;

            
            broadcast_MsgEvent_via_broadcaster(bt.blockStartCERT.get(),mf->tree_all_nodes);

            
            REF_getter<MsgData::TxCollection> txcoll=new MsgData::TxCollection;
            txcoll->txs=collectTx();
            broadcast_MsgEvent_via_broadcaster(txcoll.get(),mf->tree_committe);
            data_cache_add(txcoll->getHash(),txcoll.get());

            REF_getter<MsgData::PushOfferREQ> offer=new MsgData::PushOfferREQ;
            offer->blockStartCERT_hash=bt.blockStartCERT->getHash();   // ссылка; сам серт разослан всем
            offer->txs_hash=txcoll->getHash();
            // SlashEvidence: лидер собирает конфликты из slash_votes, рассылает
            // (один раз — sent_evidence), а в оффер кладёт только хеши.
            // Группировка по keyId: два голоса должны быть одной версии ключа.
            for (auto &nv : slash_votes)
            {
                auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), nv.first);
                if (!nd.valid() || nd->get_slashed_epoch() != 0)
                    continue;
                for (auto &ver : nv.second)
                    for (auto &ev : ver.second)
                        if (ev.second.size() > 1)
                        {
                            REF_getter<MsgData::SlashEvidence> se = new MsgData::SlashEvidence;
                            for (auto &v : ev.second) { se->votes.push_back(v.second); if (se->votes.size() >= 2) break; }
                            if (se->votes.size() != 2) continue;
                            auto eh=se->getHash();
                            if (!sent_evidence.count(eh))
                            {
                                data_cache_add(eh, se.get());
                                broadcast_MsgEvent_via_broadcaster(se.get(), mf->tree_all_nodes);
                                sent_evidence.insert(eh);
                            }
                            offer->slash_evidence.push_back(eh);
                        }
            }
            broadcast_MsgEvent_via_broadcaster(offer.get(),mf->tree_all_nodes);
            data_cache_add(offer->getHash(),offer.get());
            
            if(bt.pushOfferCERT.valid())
                throw CommonError("if(bt.pushOfferCERT.valid())");
            bt.pushOfferCERT = new MsgData::PushOfferCERT;
            bt.pushOfferCERT->offer_hash=offer->getHash();

            // Раньше здесь был фильтр tx_sent (наследие субблоков): он не давал
            // положить tx в оффер повторно. Теперь «один оффер = один блок»:
            // неудачный раунд выбрасывается целиком, а его tx должны попасть в
            // следующий оффер, иначе они «сгорают» до коммита.
            // offer->txs_hash=THASH_id();
            
            // Тела транзакций рассылаем отдельным объектом и только комитету:
            // оффер со временем будет нести лишь txs_hash.
            {
            MUTEX_INSPECTOR;
            
                logNode("TxCollection broadcast: txs=%zu hash=%s",
                        txcoll->txs.size(), txcoll->getHash().str().c_str());
            }
            
            

        }



}
void Node::Service::TIMER_BLOCK_START()
{
    MUTEX_INSPECTOR;

        auto mf=getMetaFull();
        if(getenv("MTJS_TRACE_EVENTS"))
            logNode("[TRACE] TIMER_BLOCK_START round=%d leader=%s me=%s is_leader=%d epoch=%lld",
                    mf->round, mf->leader().name.container.c_str(), this_node_name.container.c_str(),
                    (int)(mf->leader().name==this_node_name), (long long)epoch_current());
        if(mf->leader().name==this_node_name)
        {
    MUTEX_INSPECTOR;
            auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
            if(!bt.quorum_block_start)
            {
                if(!bt.hb_0.valid())
                {
    MUTEX_INSPECTOR;
                    THASH_id bh;
                    if(prev_block.valid())
                        bh=prev_block->getHash();
                    bt.hb_0=new MsgData::HeartBeatREQ(prev_root_hash_Z(),epoch_current(),iUtils->getNow(),mf->round,this_node_name, bh);
                }
                auto hb_hash=bt.hb_0->getHash();
                if(!hb_blocks[hb_hash].head_cert_sent && prev_block.valid())
                {
    MUTEX_INSPECTOR;
                    broadcast_MsgEvent_via_broadcaster(prev_block.get(),mf->tree_all_nodes);
                    hb_blocks[hb_hash].head_cert_sent=true;
                }
                // Рассылаем REQ не чаще, чем раз в 200 мс: тик 50 мс нужен
                // для сборки оффера, а не для шторма сообщений.
                // static std::map<std::string,int64_t> last_req;
                // auto k=this_node_name.container+"/"+prev_root_hash_Z().str()+"/"+std::to_string(mf->round);
                // auto now=iUtils->getNow().v;
                // bool send_req=true;
                // {
                //     auto it=last_req.find(k);
                //     if(it!=last_req.end() && now-it->second < 200000) send_req=false;
                //     else last_req[k]=now;
                // }
                // if(send_req)
                {
                    REF_getter<MsgData::BlockStartREQ> rq=new MsgData::BlockStartREQ();
                    rq->hb=bt.hb_0;
                    broadcast_MsgEvent_via_broadcaster(rq.get(), mf->tree_all_nodes);
                }
                if(!bt.blockStartCERT.valid())
                {
                    bt.blockStartCERT=new MsgData::BlockStartCERT;
                    bt.blockStartCERT->hb_hash=bt.hb_0->getHash();
                }
                // Каждая нода отвечает RSP ровно один раз за раунд, поэтому
                // после последнего RSP аларм уже не придёт. Опрашиваем сами.
                // Есть tx — собираем оффер сразу. Нет tx — ждём половины раунда,
                // чтобы цепочка не замирала: пустой блок всё равно обновляет
                // эпоху в состоянии, так что корень меняется.
                bool have_tx = transaction_pool.size() > 0;
                bool deadline = false;
                if(prev_block.valid())
                {
                    auto age=(iUtils->getNow() - prev_block->blockInfo->heart_beat->block_timestamp).v;
                    deadline = (age % ROUND_DURATION) >= ROUND_DURATION/2;
                }
                if(have_tx || deadline)
                    ALARM_BLOCK_START_END();
            }
        }
        return;

}
bool Node::Service::BlockStartRSP(const MsgData::BlockStartRSP* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    auto mf=getMetaFull();
    if(getenv("MTJS_TRACE_EVENTS"))
        logNode("[TRACE] BlockStartRSP from=%s hb=%s", src_node.container.c_str(), r->hb_hash.str().c_str());
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), src_node);
    if(!nd.valid() || r->key_id >= nd->bls_keys_count())
    {
        logNode("BlockStartRSP: bad node/keyId (%s,%u) -> skip",
                src_node.container.c_str(), (unsigned)r->key_id);
        return true;
    }
    if(!r->sig.verify(nd->get_bls_key(r->key_id),r->hb_hash.container))
    {
        logNode("sig verify failed from %s",src_node.container.c_str());
        return true;
    }
    // if(r->hb_hash.container!=bt.hb->getHash().container)
    // {
    //     logNode("if(!r->hb->equals(bt.hb))");
    //     return true;
    // }
    if(!bt.blockStartCERT.valid())
        { logNode("BlockStartRSP: no blockStartCERT -> skip"); return true; }
    auto &z =bt.blockStartCERT;
    if(r->hb_hash!=z->hb_hash)
    {
        logNode("BlockStartRSP: hb_hash mismatch (%s != %s) -> skip",
                r->hb_hash.str().c_str(), z->hb_hash.str().c_str());
        return true;
    }
    if(!z->nodes.count(src_node))
    {
        DBG(logNode("blockStartCERT: add sig from %s",src_node.container.c_str()));
        z->nodes.insert({src_node, r->key_id});
        z->sig.add(r->sig);
    }
    // Аларм больше не нужен: сборку оффера дёргает TIMER_BLOCK_START.
    return true;
}

bool Node::Service::BlockStartREQ(const MsgData::BlockStartREQ* r, const NODE_id & src_node, const route_t& route)
{
    MUTEX_INSPECTOR;
    {   // отладка догона: только если скип реально задан (иначе 0 <= 0 съест генезис)
        auto sk=catchup_skip_until();
        if(sk>0 && r->hb.valid() && r->hb->new_epoch <= sk) return true;
    }
    auto mf=getMetaFull();
    auto &bt=l_blocks[{prev_root_hash_Z(),mf->round}];
    // Увидели более высокую эпоху — значит мы отстали. Просим у отправителя
    // его последний ValidateBlockCERT: проверка и запуск sync произойдут в
    // обработчике GetPrevBlockRSP.
    if(r->hb->new_epoch > epoch_current())
    {
    MUTEX_INSPECTOR;
        /// ничего не подписываем, поскольку высота не та        
        return true;
    }
    if(src_node!=mf->leader().name)
    {
        DBG(logNode("[TRACE] BlockStartREQ rejected: sender is not my leader"));
        return true;
    }

    if(!can_validate(r->hb))
    {
    MUTEX_INSPECTOR;
        DBG(logNode("[TRACE] BlockStartREQ rejected: base/epoch mismatch (hb_prev=%s my=%s hb_epoch=%lld my=%lld)",
                          r->hb->prev_root_hash_1.str().c_str(), prev_root_hash_Z().str().c_str(),
                          (long long)r->hb->new_epoch, (long long)epoch_current()));
        return true;
    }
    if(r->hb->leader!=mf->leader().name)
    {
        DBG(logNode("[TRACE] BlockStartREQ rejected: hb leader mismatch"));
        return true;
    }

    data_cache_add(r->hb->getHash(),r->hb.get());
    
    auto &hbs=hb_blocks[r->hb->getHash()];
    if(!hbs.replied_blockstart)
    {
    MUTEX_INSPECTOR;
        auto kid=my_bls_key_id();
        if(!kid)
        {
            logNode("BlockStartREQ: my bls key not found in node state -> skip RSP");
        }
        else
        {
            REF_getter<MsgData::BlockStartRSP> rs=new MsgData::BlockStartRSP;
            rs->hb_hash=r->hb->getHash();
            rs->key_id=*kid;
            rs->sig.sign(my_sk_bls,rs->hb_hash.container);

            pass_NodeMsgRSP(rs.get(),poppedFrontRoute(route));
            hbs.replied_blockstart=true;
        }
    }



    REF_getter<MsgData::GetTxRSP> tt=new MsgData::GetTxRSP();
    for(auto& z: transaction_pool)
    {
    MUTEX_INSPECTOR;
        // if(!bt.sent_tx.count(z.first))
        {
            tt->trs.push_back(z.second);
            // bt.sent_tx.insert(z.first);
        }

    }
    if(tt->trs.size())
    {
        pass_NodeMsgRSP(tt.get(),route);
    }
     
    return true;    
}


std::vector<REF_getter<MsgData::TX>> Node::Service::collectTx()
{
    MUTEX_INSPECTOR;
    std::map<std::string, std::map<int64_t, std::vector<REF_getter<MsgData::TX>>>> ordered;
    for (auto &z : transaction_pool) {
        auto sk = z.second->getSenderKey();
        if (!sk) {
            logNode("collectTx: skip tx %s (no sender)",
                    base16::encode(z.first.container).c_str());
            continue;
        }
        int64_t nonce = 0;
        auto err = z.second->getNonce(nonce);
        if (err) {
            logNode("collectTransactions: skip tx %s (getNonce: %s)",
                    base16::encode(z.first.container).c_str(), err->c_str());
            continue;
        }
        ordered[sk->first][nonce].push_back(z.second);
    }
    transaction_pool.clear();
    std::vector<REF_getter<MsgData::TX>> out;
    // Ограничиваем блок: тяжёлый блок не успевает в block-expiry -> fail leader -> стол.
    for (auto &x : ordered) {
        for (auto &y : x.second) {
            for (auto &z : y.second) {
                // всё возвращаем в пул (принятые удалит обработчик блока),
                // но в блок берём не больше лимита
                transaction_pool.insert_or_assign(z->getHash(), z);
                if (out.size() < (size_t)MAX_TXS_PER_BLOCK) out.push_back(z);
            }
        }
    }
    DBG(logNode("collectTransactions: collected %zu (from %zu)",
            out.size(), transaction_pool.size());)
    return out;
}


bool Node::Service::verify_blockStartCERT(const REF_getter<MsgData::BlockStartCERT>& blockStartCERT)
{
    MUTEX_INSPECTOR;
    i128 stake=i128(0);
    auto mf=getMetaFull();
    // Пустой набор подписантов невалиден, и BLST на пустом агрегате бросает.
    if(blockStartCERT->nodes.size()==0)
        return false;
    std::vector<blst_cpp::PublicKey> pks;
    for(auto& z: blockStartCERT->nodes)
    {
        auto nd=cells::getNodeNoCreateConst(root.get(), db_state.get(), z.first);
        if(!nd.valid())
        {
            logNode("verify_blockStartCERT: unknown pk %s -> invalid", z.first.container.c_str());
            return false;
        }
        if(z.second >= nd->bls_keys_count())
        {
            logNode("verify_blockStartCERT: bad keyId=%u for %s -> invalid",
                    (unsigned)z.second, z.first.container.c_str());
            return false;
        }
        pks.push_back(nd->get_bls_key(z.second));
        stake+=mf->getPrevStake(z.first);
    }
    if(!blockStartCERT->sig.verify(pks,blockStartCERT->hb_hash.container))
        return false;
    
    if(stake*100/mf->full_stake_all > QUORUM)
        return true;

    return false;
}

