#include "s_ed.h"
#include <fcntl.h>
#include <optional>
#include <yyjson.h>
#include <string>
#include "commonError.h"
#include "nodeService.h"
#include "ADDRESS_id.h"
#include "PK_id.h"
#include "yyjson_to_quickjs.h"
#include "QUORUM.h"
#include "normalizeNick.h"
#include "s_key.h"
#include "cells.h"

std::optional<std::string> Node::Service::execute_mint(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;

    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    auto it = v->emitters_bin.find(t.senderAddress);
    if (it == v->emitters_bin.end())
    {
        for(auto& z: v->emitters_bin)
        {
            logNode("emitter: %s",base16::encode(z.addr).c_str());
        }
        logErr2("insufficient_privileges emitter not found");
        return "insufficient_privileges";
    }
    int64_t amount=0;
    auto err=yy_get_int64_t(params,"amount",amount,0,INT64_MAX);   // 0 — допустимая граница (chk-mint t3)
    if(err) return err;


    auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(),t.senderAddress,t.roll,b.hb->block_timestamp);
    if (!u.valid())
    {
        return "mint: sender not found";
    }
    u->balance+=amount;
    cells::getActivityNoCreate(root.get(),db_state.get(),u->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);


 // ▼▼▼ INSERT: bc_state total_supply
    {
        auto st = cells::getStateNoCreate(root.get(), db_state.get(),t.roll,b.hb->block_timestamp);
        if (!st.valid()) return "state create failed";
        {  st->total_supply += i128(amount); }
    }
    // ▲▲▲
    b.emit_cmd(t.tx_id, seqId, "mint",
               EmitObj().s("to", base16::encode(t.senderAddress.addr)).s("amount", std::to_string(amount)).pack());

    return std::nullopt;
}
std::optional<std::string> Node::Service::execute_transfer(yyjson_val *params, b_params &b, t_params &t, int seqId)
{
    MUTEX_INSPECTOR;

    int64_t amount = 0;
    if (auto err = yy_get_int64_t(params, "amount", amount, 1, INT64_MAX)) return err;

    std::string to_hex;
    if (auto err = yy_get_string(params, "to", to_hex)) return err;

    ADDRESS_id to_addr;
    if (auto err = yy_decode_hex(to_hex, "to", to_addr.addr, 0)) return err;
    if (to_addr.addr.size() != t.senderAddress.addr.size())
        return "param to has invalid size";

    auto u = cells::getAddressStateNoCreateConst(root.get(), db_state.get(),t.senderAddress);
    if (!u.valid()) return "sender userstate invalid";
    if (to_addr == t.senderAddress) return "cannot transfer to self";

    auto to = cells::getAddressStateNoCreate(root.get(), db_state.get(),to_addr,t.roll,b.hb->block_timestamp);
    if (!to.valid()) return "execute_transfer: to address not found "+to_addr.str();

    if (amount > t.value) return "amount>t.value";

    t.value -= amount;
    to->balance += amount;
    cells::getActivityNoCreate(root.get(),db_state.get(),to->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);

    b.emit_cmd(t.tx_id, seqId, "transfer",
        EmitObj().s("from", base16::encode(t.senderAddress.addr))
                 .s("to", base16::encode(to_addr.addr))
                 .s("amount", std::to_string(amount)).pack());
    return std::nullopt;
}


std::optional<std::string> Node::Service::execute_node_update(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    NODE_id name;
    auto err=yy_get_string(params,"name",name.container);
    if(err) return err;



    auto nn = cells::getNodeNoCreate(root.get(),db_state.get(), name, t.roll,b.hb->block_timestamp);
    if (!nn.valid())
        return "Node not found";
    if(nn->get_owner()!=t.senderAddress)
    {
        return "only node owner can update node info";
    }
    auto us = cells::getAddressStateNoCreateConst(root.get(), db_state.get(),t.senderAddress);
    if (!us.valid())
        return "if(!us.valid())";

    std::string ip;
    err=yy_get_string(params,"ip",ip);
    if(err) return err;

    // Ключи: те же параметры, что у node_create (pk_bls/pub keys + PoP).
    // Если ключи совпадают с текущими — новую версию не добавляем.
    std::string pk_ed, pk_bls;
    err=yy_get_string(params,"pk_ed",pk_ed); if(err) return err;
    err=yy_get_string(params,"pk_bls",pk_bls); if(err) return err;
    std::string pk_ed_bin, pk_bls_bin;
    err=yy_decode_hex(pk_ed,"pk_ed",pk_ed_bin,32); if(err) return err;
    err=yy_decode_hex(pk_bls,"pk_bls",pk_bls_bin,48); if(err) return err;
    blst_cpp::PublicKey bls;
    try { bls.deserialize(pk_bls_bin); } catch (const std::exception&) { return "pk_bls: invalid"; }
    if (blst_p1_is_inf(bls.raw())) return "pk_bls: infinity";
    if (!blst_p1_in_g1(bls.raw())) return "pk_bls: not in subgroup";

    std::string pop_bls_hex,pop_ed_hex;
    err=yy_get_string(params,"pop_bls",pop_bls_hex); if(err) return err;
    err=yy_get_string(params,"pop_ed",pop_ed_hex); if(err) return err;
    std::string pop_bls_bin,pop_ed_bin;
    err=yy_decode_hex(pop_bls_hex,"pop_bls",pop_bls_bin,96); if(err) return err;
    err=yy_decode_hex(pop_ed_hex,"pop_ed",pop_ed_bin,64); if(err) return err;
    {
        outBuffer pb;
        pb << std::string("PoP|v1|");
        pb << t.senderAddress.addr;
        pb << name.container;
        pb << pk_bls_bin;
        pb << pk_ed_bin;
        THASH_id digest=blake2b_hash(pb.asString()->container);
        blst_cpp::Signature bsig;
        try { bsig.deserialize(pop_bls_bin); } catch (const std::exception&) { return "pop_bls: invalid"; }
        if(!bsig.verify(bls,digest.container)) return "pop_bls: verify failed";
        if(!verify_ed_pk(pk_ed_bin,pop_ed_bin,digest.container)) return "pop_ed: verify failed";
    }
    if (pk_ed_bin != nn->get_ed_pk() || bls.serialize() != nn->get_bls_pk().serialize())
        nn->add_keys(bls, pk_ed_bin);

    {
        nn->set_ip(ip);
        b.emit_cmd(t.tx_id, seqId, "node_change_ip", EmitObj().s("node", name.container).s("ip", ip).pack());

    }

    cells::getActivityNoCreate(root.get(),db_state.get(),nn->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);


    t.gasUsed+=b.fees.gas_node_update;


    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_node_create(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    NODE_id name;
    auto err=yy_get_string(params,"name",name.container);
    if(err) return err;
    for (auto &z : name.container) {
        if (!isalnum(z) && z!='_') return "allowed only isalnum symbols and '_'";
        if (isalpha(z) && isupper(z)) return "allowed only lowercase symbols";
    }
    auto nn = cells::getNodeNoCreateConst(root.get(),db_state.get(),name);
    if (nn.valid()) return "Node already registered with name";

    auto us = cells::getAddressStateNoCreate(root.get(), db_state.get(),t.senderAddress, t.roll,b.hb->block_timestamp);
    if (!us.valid()) return "if(!us.valid())";

    // весь вход разбираем до мутаций (addNode)
    std::string ip,pk_ed,pk_bls;
    int64_t ttl;
    err=yy_get_string(params,"ip",ip); if(err) return err;
    err=yy_get_string(params,"pk_ed",pk_ed); if(err) return err;
    err=yy_get_string(params,"pk_bls",pk_bls); if(err) return err;
    err=yy_get_int64_t(params,"ttl",ttl,0,MAX_GRANULE_TTL); if(err) return err;

    std::string pk_ed_bin, pk_bls_bin;
    err=yy_decode_hex(pk_ed,"pk_ed",pk_ed_bin,0); if(err) return err;
    err=yy_decode_hex(pk_bls,"pk_bls",pk_bls_bin,48); if(err) return err;
    blst_cpp::PublicKey bls;
    try { bls.deserialize(pk_bls_bin); }   // точка не на кривой
    catch (const std::exception&) { return "pk_bls: invalid"; }
    if (blst_p1_is_inf(bls.raw())) return "pk_bls: infinity";
    if (!blst_p1_in_g1(bls.raw())) return "pk_bls: not in subgroup";

    // PoP: подпись ключами ноды (bls_sk и ed_sk) над "PoP|v1||owner|name|bls_pk|ed_pk".
    // Транзакция подписана ключом владельца — это авторизация, а не владение ключами ноды.
    std::string pop_bls_hex,pop_ed_hex;
    err=yy_get_string(params,"pop_bls",pop_bls_hex); if(err) return err;
    err=yy_get_string(params,"pop_ed",pop_ed_hex); if(err) return err;
    std::string pop_bls_bin,pop_ed_bin;
    err=yy_decode_hex(pop_bls_hex,"pop_bls",pop_bls_bin,96); if(err) return err;
    err=yy_decode_hex(pop_ed_hex,"pop_ed",pop_ed_bin,64); if(err) return err;
    {
        outBuffer pb;
        pb << std::string("PoP|v1|");
        pb << t.senderAddress.addr;
        pb << name.container;
        pb << pk_bls_bin;
        pb << pk_ed_bin;
        THASH_id digest=blake2b_hash(pb.asString()->container);
        blst_cpp::Signature bsig;
        try { bsig.deserialize(pop_bls_bin); } catch(const std::exception&) { return "pop_bls: invalid"; }
        if(!bsig.verify(bls,digest.container)) return "pop_bls: verify failed";
        if(pk_ed_bin.size()!=32) return "pk_ed: invalid";
        if(!verify_ed_pk(pk_ed_bin,pop_ed_bin,digest.container)) return "pop_ed: verify failed";
    }

    auto n = cells::addNode(root.get(),db_state.get(),name, t.roll, t.b->hb->block_timestamp);
    if(!n.valid()) return "addNode failed";

    n->init(name, t.senderAddress, bls, pk_ed_bin, ip);

    // ▼▼▼ INSERT: обратный индекс owner -> owned_nodes
    us->owned_nodes.insert(name);
    cells::getActivityNoCreate(root.get(),db_state.get(),us->getDbId(), t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp,t.roll);
    

    // ▲▲▲

    cells::getActivityOrCreate(root.get(),db_state.get(),n->getDbId(),{},TTL_sec{ttl},t.roll, t.b->hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);
    t.gasUsed+=b.fees.gas_node_create;

    b.emit_cmd(t.tx_id, seqId, "node_create", EmitObj().s("node", name.container).s("ip", ip).pack());
    return std::nullopt;
}


std::optional<std::string> Node::Service::execute_node_stake(yyjson_val *params, b_params & b,t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());

    int64_t amount=0;
    auto err=yy_get_int64_t(params,"amount",amount,1,INT64_MAX);
    if(err) return err;

    NODE_id node;
    err=yy_get_string(params,"node",node.container);
    if(err) return err;

    auto us =cells::getAddressStateNoCreate(root.get(), db_state.get(),t.senderAddress,t.roll,t.b->hb->block_timestamp);
    if (!us.valid()) return "if(!us.valid())";

    auto n=cells::getNodeNoCreate(root.get(),db_state.get(),node,t.roll,t.b->hb->block_timestamp);
    if(!n.valid()) return "node not found";
    if(t.value<amount) return "Insufficient funds";
    t.value-=amount;
    n->add_stake(t.senderAddress, amount);

    // ▼▼▼ INSERT: обратный индекс staker -> staked_in
    us->staked_in.insert(node);
    cells::getActivityNoCreate(root.get(),db_state.get(),us->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);
    // ▲▲▲

    t.gasUsed += b.fees.gas_node_stake;
    {
        auto st = cells::getStateNoCreate(root.get(), db_state.get(),t.roll,t.b->hb->block_timestamp);
        if (!st.valid()) return "if (!st.valid())";
        st->total_stake += i128(amount);
    }

    b.emit_cmd(t.tx_id, seqId, "node_stake",
               EmitObj().s("node", node.container).s("stake", std::to_string(amount))
                        .s("from", base16::encode(t.senderAddress.addr)).pack());
    cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);

    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_unstake_node(yyjson_val *params, b_params & b,t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    int64_t amount=0;
    auto err=yy_get_int64_t(params,"amount",amount,1,INT64_MAX);
    if(err) return err;
    NODE_id node;
    err=yy_get_string(params,"node",node.container);
    if(err) return err;

    auto n = cells::getNodeNoCreate(root.get(),db_state.get(),node, t.roll,b.hb->block_timestamp);
    if (!n.valid()) return "nodes not registered";
    auto stake=n->get_user_stake(t.senderAddress);
    if (stake == 0) return "no_stake_found";
    if (stake < amount) return "insufficient stake in node";

    auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(),t.senderAddress, t.roll,b.hb->block_timestamp);
    if (!u.valid()) return "if(!u.valid())";
    if (amount > INT64_MAX - t.value) return "unstake: value overflow";
    t.value+=amount;
    n->sub_stake(t.senderAddress, amount);

    // ▼▼▼ INSERT: если весь stake выведен — staked_in.erase
    if (n->get_user_stake(t.senderAddress) == 0) {
        u->staked_in.erase(node);
    }
    auto actu=cells::getActivityNoCreate(root.get(),db_state.get(),u->getDbId(), t.roll,b.hb->block_timestamp);
    actu->update_time(t.b->hb->block_timestamp,t.roll);
    auto actn=cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(), t.roll,b.hb->block_timestamp);
    actn->update_time(t.b->hb->block_timestamp,t.roll);


    cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(), t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);
    cells::getActivityNoCreate(root.get(),db_state.get(),u->getDbId(), t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);
    {
        auto st = cells::getStateNoCreate(root.get(), db_state.get(), t.roll,b.hb->block_timestamp);
        if (!st.valid()) return "state create failed";
        st->total_stake -= i128(amount);
    }

    b.emit_cmd(t.tx_id, seqId, "node_unstake",
               EmitObj().s("node", node.container)
                        .s("from", base16::encode(t.senderAddress.addr))
                        .s("amount", std::to_string(amount)).pack());
    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_node_enable(yyjson_val *params, b_params & b,t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    NODE_id node;
    auto err=yy_get_string(params,"node",node.container);
    if(err)return err;

    auto n = cells::getNodeNoCreate(root.get(),db_state.get(),node,t.roll,b.hb->block_timestamp);
    if (!n.valid())
    {
        return "node not found";
    }
    if (n->get_owner() != t.senderAddress)
    {
        return "only node owner can enable node owner "+base16::encode(n->get_owner().addr)+" " + base16::encode(t.senderAddress.addr);
    }
    if(n->isEnabled())
        return "node already enabled";

    n->setEnabled(1);
    cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(), t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);

    t.gasUsed+=b.fees.gas_node_enable;

    b.emit_cmd(t.tx_id, seqId, "node_enable", EmitObj().s("node", node.container).pack());


    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_node_disable(yyjson_val *params, b_params & b,t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    NODE_id node;
    auto err=yy_get_string(params,"node",node.container);
    if(err)return err;

    auto n = cells::getNodeNoCreate(root.get(),db_state.get(),node,t.roll,b.hb->block_timestamp);
    if (!n.valid())
    {
        return "node not found";
    }
    if (n->get_owner() != t.senderAddress)
    {
        return "only node owner can enable node owner "+base16::encode(n->get_owner().addr)+" " + base16::encode(t.senderAddress.addr);
    }
    if(!n->isEnabled())
        return "node already disabled";

    n->setEnabled(0);
    cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);
    

    t.gasUsed+=b.fees.gas_node_disable;

    b.emit_cmd(t.tx_id, seqId, "node_disable", EmitObj().s("node", node.container).pack());



    return std::nullopt;
}



std::optional<std::string> Node::Service::execute_contract_deploy(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    std::string name;
    auto err = yy_get_string(params, "name", name);
    if (err) return err;
    for (auto &z : name)
    {
        if (!isalnum(z) && z != '_')
            return "allowed only isalnum symbols and '_'";
        if (isalpha(z) && isupper(z))
            return "allowed only lowercase symbols";
    }
    CONTRACT_id cn;
    cn.container = name;
    auto nn = cells::getContractNoCreateConst(root.get(), db_state.get(), cn);
    if (nn.valid())
        return "Contract already registered with name";

    auto us = cells::getAddressStateNoCreate(root.get(), db_state.get(), t.senderAddress,t.roll,b.hb->block_timestamp);
    if (!us.valid())
        return "if(!us.valid())";

    // ttl обязателен
    int64_t ttl = 0;
    // диапазон проверяется ниже (тексты ошибок проверяет chk-ttl)
    if (auto e = yy_get_int64_t(params, "ttl", ttl, INT64_MIN, INT64_MAX)) return e;
    if (ttl <= 0) return "contract_deploy: ttl must be > 0";
    if (ttl > MAX_GRANULE_TTL) return "contract_deploy: ttl > MAX_TTL";

    std::string src;
    err = yy_get_string(params, "src", src);
    if (err) return err;
    // исходник должен загружаться (компиляция + верхний уровень под бюджетом тиков):
    // иначе каждый вызов контракта сжигал бы бюджет на каждой ноде бесплатно
    if (auto e = contractHost->check_source(cn, src)) return e;

    auto n = cells::getContractOrCreate(root.get(), db_state.get(), cn, t.roll,t.b->hb->block_timestamp);

    {
        n->src = src;
        n->owners.clear();
        n->owners.insert(t.senderAddress);   // создатель — owner
    }

    auto ab = cells::getContractBalanceOrCreate(root.get(), db_state.get(), cn, t.roll,t.b->hb->block_timestamp);
    if (!ab.valid())
        throw CommonError("if(!ab.valid())");

    // ▼▼▼ корневая гранула контракта (dataId="")
    CONTRACT_DATA_id rootKey;
    rootKey.container = "";
    auto rootGranule = cells::getContractDataOrCreate(root.get(), db_state.get(), cn, rootKey,
                                                       TTL_sec{ttl}, t.roll, t.b->hb->block_timestamp);
    if (!rootGranule.valid())
        return "contract_deploy: root granule create failed";
    rootGranule->container = "";   // пустой value

    // activity для корневой гранулы (delete_list = root_granule)
    auto rootAct = cells::getActivityOrCreate(root.get(), db_state.get(), rootGranule->getDbId(),
                                              {}, TTL_sec{ttl}, t.roll, t.b->hb->block_timestamp);
    if (rootAct.valid()) {
        rootAct->dbid = { base16::encode(rootGranule->getDbId()) };
        rootAct->update_time(t.b->hb->block_timestamp, t.roll);
    }
    // ▲▲▲

    // activity контракта (delete_list = contract + balance + root_granule)
    auto act = cells::getActivityOrCreate(root.get(), db_state.get(), n->getDbId(), {}, TTL_sec{ttl}, t.roll, t.b->hb->block_timestamp);
    if (act.valid()) {
        act->dbid = {
            n->getDbId(),           // contract
            ab->getDbId(),          // balance
            rootGranule->getDbId(), // root granule
        };
        act->update_time(t.b->hb->block_timestamp, t.roll);
    }

    // газ: gas_contract_deploy + ceil(ttl/ttl_seconds_per_gas)
    int64_t ttl_gas = b.fees.gas_contract_deploy
                    + (ttl + b.fees.ttl_seconds_per_gas - 1) / b.fees.ttl_seconds_per_gas;
    t.gasUsed += ttl_gas;

    // bc_state contract_count++
    {
        auto st = cells::getStateNoCreate(root.get(), db_state.get(),t.roll,b.hb->block_timestamp);
        if (!st.valid()) return "state create failed";
        st->contract_count++;
    }

    us->contracts.insert(cn);
    cells::getActivityNoCreate(root.get(), db_state.get(), us->getDbId(),t.roll,t.b->hb->block_timestamp)->update_time(t.b->hb->block_timestamp, t.roll);

    b.emit_cmd(t.tx_id, seqId, "contract_deploy",
        EmitObj().s("name", name).s("owner", base16::encode(t.senderAddress.addr))
                 .s("ttl", std::to_string((long long)ttl)).pack());

    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_contract_update(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    CONTRACT_id cn;
    auto err=yy_get_string(params,"name",cn.container);
    if(err)
        return err;

    auto n = cells::getContractNoCreate(root.get(),db_state.get(),cn, t.roll,b.hb->block_timestamp);
    if (!n.valid())
        return "contract not exists";

    if (!n->isOwner(t.senderAddress))
        return "sender is not contract owner";

    auto us = cells::getAddressStateNoCreateConst(root.get(), db_state.get(),t.senderAddress);
    if (!us.valid())
        return "if(!us.valid())";

    std::string src;
    err=yy_get_string(params,"src",src);
    if(err) return err;
    // та же проверка, что в contract_deploy
    if (auto e = contractHost->check_source(cn, src)) return e;

    {
        
        n->src=src;
    }
    cells::getActivityNoCreate(root.get(),db_state.get(),us->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp,t.roll);
    cells::getActivityNoCreate(root.get(),db_state.get(),n->getDbId(),t.roll,b.hb->block_timestamp)->update_time(t.b->hb->block_timestamp,t.roll);


    b.emit_cmd(t.tx_id, seqId, "contract_update", EmitObj().s("name", cn.container).s("owner", base16::encode(t.senderAddress.addr)).pack());

    contractHost->contract_cache.erase(cn);
    return std::nullopt;
}


std::optional<std::string> Node::Service::execute_vote(yyjson_val *params, b_params &b, t_params &t,
        int seqId)
{
    MUTEX_INSPECTOR;
    auto v = cells::getValuesNoCreateConst(root.get(),db_state.get());
    auto votes = cells::getVotesNoCreate(root.get(),db_state.get(),t.roll,b.hb->block_timestamp);

    NODE_id node;
    auto err = yy_get_string(params, "node", node.container);
    if (err) return err;

    std::string param;
    err = yy_get_string(params, "param", param);
    if (err) return err;

    std::string value;
    err = yy_get_string(params, "value", value);
    if (err) return err;
    // строка остаётся ключом голоса (vhash), в значения пишется число
    int64_t value_i = 0;
    err = yy_parse_int64(yyjson_obj_get(params, "value"), "value", value_i, 0, INT64_MAX);
    if (err) return err;

    bool has_ttl = false;
    int64_t ttl = 0;
    {
        auto tv = yyjson_obj_get(params, "ttl");
        if (tv) {
            if (auto e = yy_parse_int64(tv, "ttl", ttl, 0, MAX_GRANULE_TTL)) return e;
            has_ttl = true;
        }
    }

    auto n = cells::getNodeNoCreateConst(root.get(),db_state.get(),node);
    if (!n.valid())
        return "node not exists";
    if (n->get_owner() != t.senderAddress)
        return "insufficient privileges, node owner required";

    TIME_mks block_ts = b.hb->block_timestamp;
    auto vhash = blake2b_hash(param + value);

    {

        auto it = votes->votes.find(vhash);
        if (it == votes->votes.end()) {
            if (!has_ttl || ttl == 0) {
                return "param 'ttl' must be specified on first vote";
            }
            vote& z = votes->votes[vhash];
            z.param = param;
            z.value = value_i;
            z.create_time = block_ts.v;
            // ttl снаружи в секундах (как в контрактах/тестах), внутри — мкс
            z.ttl = to_mks(TTL_sec{(int64_t)ttl}).v;
            z.nodes.insert(node);
        } else {
            int64_t elapsed = block_ts.v - it->second.create_time;
            if (elapsed > it->second.ttl) {
                b.emit_cmd(t.tx_id, seqId, "vote_failed",
                    EmitObj().s("param", param).s("value", value).s("reason", "ttl_expired")
                             .s("elapsed", std::to_string((long long)elapsed))
                             .s("ttl", std::to_string((long long)it->second.ttl)).pack());
                {
                    votes->votes.erase(vhash);
                }

                return std::nullopt;
            }
            it->second.nodes.insert(node);
        }

        auto voted = votes->votes[vhash].nodes;
        // auto mf=getMe
        i128 stake = i128(0);
        for (auto& z : voted) {
            auto nn = cells::getNodeNoCreateConst(root.get(),db_state.get(),z);
            if (!nn.valid())
                return "node not found " + z.container;
            stake += nn->get_full_stake();
        }
        if ((stake * 100) / b.meta->fullStakeAll() > QUORUM) {
            auto vv = cells::getValuesNoCreate(root.get(),db_state.get(),t.roll,t.b->hb->block_timestamp);
            {
                
                vv->values[param] = value_i;
                if (param == "validator_min_stake")
                    vv->values["validator_min_stake_activated"] = 1;   // активация sybil (getMetaFull — TBD)
            }
            votes->votes.erase(vhash);
            b.emit_cmd(t.tx_id, seqId, "vote_applied", EmitObj().s("param", param).s("value", value).pack());
        }
    }

    b.emit_cmd(t.tx_id, seqId, "vote_counted", EmitObj().s("node", node.container).s("param", param).s("value", value).pack());

    return std::nullopt;
}

// ============================================================
// компакция: физически удаляет тумбстоуны старше cutoff.
// Post-order, порядок детей фиксирован (std::map), поэтому набор
// удаляемого одинаков у всех нод. Удаления из RocksDB — локальные,
// применяются после записи блока (в diff не идут).
// ============================================================
void Node::Service::prune_tombstones(Cellable* node, IDatabase* db, TIME_mks cutoff,
                             int64_t& remaining, std::vector<std::string>& out,
                             TIME_mks block_ts, Rollback* roll)
{
    if (!node) return;
    std::vector<std::string> keys;
    keys.reserve(node->children_hashes.size());
    for (auto& kv : node->children_hashes) keys.push_back(kv.first);

    for (auto& k : keys) {
        if (remaining <= 0) return;
        auto ch = cells::getLeafNoCreate(node, db, k, true);
        if (!ch.valid()) continue;

        prune_tombstones(ch.get(), db, cutoff, remaining, out, block_ts, roll);

        bool remove = false;
        if (ch->payload_ctor_idx == hsh::bc_deleted && ch->last_block_timestamp <= cutoff)
            remove = true;                                   // старый тумбстоун
        else if (ch->children_hashes.empty() && !ch->data.valid())
            remove = true;                                   // пустой родитель

        if (remove) {
            out.push_back(ch->getDbId());
            node->children_hashes.erase(k);
            node->children_ptrs.erase(k);
            node->markDirty(block_ts);
            remaining--;
        }
    }
}

std::optional<std::string> Node::Service::execute_compact(yyjson_val* params, b_params& b, t_params& t, int seqId)
{
    // Порог считаем внутри tx от block_timestamp: клиент присылает только
    // ретеншен, а само время удаления берётся из блока — у всех нод одно.
    int64_t retention = 0;
    if (auto e = yy_get_int64_t(params, "retention", retention, INT64_MIN, INT64_MAX)) return e;
    if (retention <= 0) return "compact: retention must be > 0 (мкс)";

    int64_t max_items = 1000;
    if (auto e = yy_get_int64_t(params, "max_items", max_items, INT64_MIN, INT64_MAX)) return e;
    if (max_items <= 0) return "compact: max_items must be > 0";

    TIME_mks block_ts = t.b->hb->block_timestamp;
    TIME_mks cutoff{block_ts.v - retention};
    if (cutoff.v <= 0) return "compact: cutoff <= 0 (retention больше времени чейна?)";

    auto st = cells::getStateNoCreate(root.get(), db_state.get(),t.roll,t.b->hb->block_timestamp);
    if (!st.valid()) return "compact: no state";

    std::vector<std::string> dels;
    int64_t remaining = max_items;
    prune_tombstones(root.get(), db_state.get(), cutoff, remaining, dels, block_ts, t.roll);

    for (auto& id : dels) local_deletes.push_back(id);

    bool complete = (remaining > 0);          // обошли всё до cutoff
    if (complete) st->compact_before_ts = cutoff;
    st->state_gen++;

    logNode("execute_compact: cutoff=%lld deleted=%d complete=%d gen=%lld",
            (long long)cutoff.v, (int)dels.size(), (int)complete, (long long)st->state_gen);
    // статистика наружу: ручной инструмент по ней решает, нужен ли ещё батч
    b.emit_cmd(t.tx_id, 0, "compact",
               EmitObj().n("deleted", (__int128)(int)dels.size())
                        .n("complete", (__int128)(int)complete)
                        .n("gen", (__int128)(long long)st->state_gen)
                        .n("cutoff", (__int128)(long long)cutoff.v).pack());
    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_gc(
    yyjson_val* params, b_params& b, t_params& t, int seqId, _db_to_save& dbd)
{
    logNode("execute_gc: START items=%d", (int)yyjson_arr_size(yyjson_obj_get(params, "items")));
    auto v = cells::getValuesNoCreateConst(root.get(), db_state.get());
    if (!v.valid()) return "values not found";
    if (v->emitters_bin.find(t.senderAddress) == v->emitters_bin.end())
        return "insufficient_privileges gc";

    yyjson_val* arr = yyjson_obj_get(params, "items");
    if (!arr || !yyjson_is_arr(arr)) return "param 'items' must be array";

    TIME_mks now{std::max(t.b->hb->block_timestamp.v, getNow().v)};

    int applied = 0, skipped = 0;
    int applied_granule = 0, applied_contract = 0, applied_node = 0, applied_address = 0;

    yyjson_arr_iter it; yyjson_arr_iter_init(arr, &it);
    yyjson_val* item;
    while ((item = yyjson_arr_iter_next(&it))) {
        if (!yyjson_is_str(item)) { skipped++; continue; }
        auto hex = std::string(yyjson_get_str(item));
        THASH_id h;
        if (yy_decode_hex(hex, "items", h.container, 32)) { skipped++; continue; }

        auto cc = cells::getByDbIdNoCreate(root.get(), db_state.get(), h, true, t.roll, b.hb->block_timestamp);
        if (!cc.valid() || !cc->data.valid()) { skipped++; continue; }

        logNode("execute_gc: dbid=%s payload_ctor_idx=%d", hex.c_str(), (int)cc->payload_ctor_idx);

        std::optional<std::string> err;
        switch (cc->payload_ctor_idx) {
        case hsh::bc_activity:
            err = gc_activity_apply(cc, now, t, b, dbd, applied_granule, applied_contract, applied_node, applied_address);
            // ← P0-3: applied_contract++ убран (gc_activity_apply уже считает по payload_ctor_idx)
            break;
        default:
            err = "not_gc_type";
            break;
        }

        if (err) skipped++;
        else     applied++;
    }

    b.emit_cmd(t.tx_id, seqId, "gc_granule",  EmitObj().n("count", (__int128)applied_granule).pack());
    b.emit_cmd(t.tx_id, seqId, "gc_contract", EmitObj().n("count", (__int128)applied_contract).pack());
    b.emit_cmd(t.tx_id, seqId, "gc_node",     EmitObj().n("count", (__int128)applied_node).pack());
    b.emit_cmd(t.tx_id, seqId, "gc_address",  EmitObj().n("count", (__int128)applied_address).pack());
    b.emit_cmd(t.tx_id, seqId, "gc",          EmitObj().n("applied", (__int128)applied).n("skipped", (__int128)skipped).pack());
    logNode("execute_gc: applied=%d skipped=%d granule=%d", applied, skipped, applied_granule);
    return std::nullopt;
}
std::optional<std::string> Node::Service::execute_add_address_key(yyjson_val* params, b_params& b, t_params& t, int seqId)
{
    std::string addr_hex; int64_t type = 0; std::string kb_hex, sig_hex;
    if (auto e = yy_get_string(params, "addr", addr_hex)) return e;
    if (auto e = yy_get_int64_t(params, "type", type, INT64_MIN, INT64_MAX)) return e;   // тип проверяется ниже
    if (auto e = yy_get_string(params, "keybuffer", kb_hex)) return e;
    if (auto e = yy_get_string(params, "sig", sig_hex)) return e;

    std::string kb, sig;
    ADDRESS_id addr;
    if (auto e = yy_decode_hex(addr_hex, "addr", addr.addr, 0)) return e;
    if (auto e = yy_decode_hex(kb_hex, "keybuffer", kb, 0)) return e;
    if (auto e = yy_decode_hex(sig_hex, "sig", sig, 0)) return e;
    auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(),addr,t.roll,t.b->hb->block_timestamp);
    if (!u.valid()) return "execute_add_address_key: address not found";

    // подпись уже проверена ключом из состояния этого же адреса в AddTxREQ,
    // поэтому «владелец адреса» — это sender == addr
    auto sk=t.tx->getSenderKey();
    if (!sk || base16::decode(sk->first)!=addr.addr) return "sender is not an owner";

    if (type != KEY_ED25519 && type != KEY_SECP256K1 && type != KEY_P256)
        return "key: unknown type";
    if (type == KEY_ED25519 && kb.size() != 32) return "key: bad ed25519 size";
    if ((type == KEY_SECP256K1 || type == KEY_P256) && kb.size() != 33 && kb.size() != 65)
        return "key: bad ecdsa size (33/65)";

    std::string msg = "add_address_key:" + addr_hex + ":" + kb_hex;
    if (!verify(Key{0, (uint8_t)type, kb}, sig, msg))
        return "sig: invalid";

    auto id = u->addKey((uint8_t)type, kb);
    if (!id) return "too many keys (max 5)";
    b.emit_cmd(t.tx_id, seqId, "add_address_key",
        EmitObj().s("addr", addr_hex).n("key_id", (__int128)(unsigned long long)*id).pack());
    return std::nullopt;
}

std::optional<std::string> Node::Service::execute_remove_address_key(yyjson_val* params, b_params& b, t_params& t, int seqId)
{
    std::string addr_hex; int64_t key_id = 0;
    if (auto e = yy_get_string(params, "addr", addr_hex)) return e;
    if (auto e = yy_get_int64_t(params, "key_id", key_id, 0, INT64_MAX)) return e;

    ADDRESS_id addr;
    if (auto e = yy_decode_hex(addr_hex, "addr", addr.addr, 0)) return e;
    auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(),addr,t.roll,t.b->hb->block_timestamp);
    if (!u.valid()) return (std::string)"execute_remove_address_key: address not found "+addr.str();

    // подпись уже проверена ключом из состояния этого же адреса в AddTxREQ,
    // поэтому «владелец адреса» — это sender == addr
    auto sk=t.tx->getSenderKey();
    if (!sk || base16::decode(sk->first)!=addr.addr) return "sender is not an owner";

    if (!u->hasKeyId((uint64_t)key_id)) return "key_id not found";
    if (u->sizeKeys() <= 1) return "cannot remove last key";

    u->removeKey((uint64_t)key_id);
    b.emit_cmd(t.tx_id, seqId, "remove_address_key",
        EmitObj().s("addr", addr_hex).n("key_id", (__int128)(long long)key_id).pack());
    return std::nullopt;
}



std::optional<std::string> Node::Service::execute_create_address(yyjson_val* params, b_params& b, t_params& t, int seqId)
{
    std::string addr_hex;
    int64_t ttl;
    if (auto e = yy_get_string(params, "addr", addr_hex)) return e;
    if (auto e = yy_get_int64_t(params, "ttl", ttl, 0, MAX_GRANULE_TTL)) return e;

    std::string addr_bin;
    if (auto e = yy_decode_hex(addr_hex, "addr", addr_bin, 0)) return e;
    if (addr_bin.size() != 32) return "addr: must be 32 bytes hex";

    ADDRESS_id addr; addr.addr = addr_bin;

    auto existing = cells::getAddressStateNoCreateConst(root.get(), db_state.get(),addr);
    if (existing.valid()) return "address already exists";

    yyjson_val* keys_arr = yyjson_obj_get(params, "keys");
    if (!keys_arr || !yyjson_is_arr(keys_arr)) return "keys: must be array";
    size_t nkeys = yyjson_arr_size(keys_arr);
    if (nkeys == 0 || nkeys > MAX_KEYS_PER_ADDRESS) return "keys: 1..5 required";

    struct K { uint8_t type; std::string kb; };
    std::vector<K> parsed;
    yyjson_arr_iter it; yyjson_arr_iter_init(keys_arr, &it);
    yyjson_val* item;
    while ((item = yyjson_arr_iter_next(&it))) {
        int64_t type = 0; std::string kb_hex;
        if (auto e = yy_get_int64_t(item, "type", type, INT64_MIN, INT64_MAX)) return e;   // тип проверяется ниже
        if (auto e = yy_get_string(item, "keybuffer", kb_hex)) return e;
        std::string kb;
        if (auto e = yy_decode_hex(kb_hex, "keybuffer", kb, 0)) return e;
        if (type != KEY_ED25519 && type != KEY_SECP256K1 && type != KEY_P256)
            return "key: unknown type";
        if (type == KEY_ED25519 && kb.size() != 32) return "key: bad ed25519 size";
        if ((type == KEY_SECP256K1 || type == KEY_P256) && kb.size() != 33 && kb.size() != 65)
            return "key: bad ecdsa size (33/65)";
        parsed.push_back({(uint8_t)type, kb});
    }

    auto u = cells::getAddressStateOrCreate(root.get(), db_state.get(),addr, t.roll,t.b->hb->block_timestamp);
    if (!u.valid()) return "create failed";
    for (auto& k : parsed) {
        auto id = u->addKey(k.type, k.kb);
        if (!id) return "addKey failed";
    }
    cells::getActivityOrCreate(root.get(),db_state.get(),u->getDbId(),{},TTL_sec{ttl},t.roll,t.b->hb->block_timestamp)->update_time(t.b->hb->block_timestamp,t.roll);

    t.gasUsed += b.fees.gas_create_address;
    b.emit_cmd(t.tx_id, seqId, "create_address",
        EmitObj().s("addr", addr_hex).n("keys", (__int128)(int)parsed.size()).pack());
    return std::nullopt;
}



//////////////////// GC HELPERS


// std::optional<std::string> Node::Service::gc_activity_apply(
//     const REF_getter<Cellable>& cc, TIME_mks now, t_params& t, b_params& b, _db_to_save& dbd)
std::optional<std::string> Node::Service::gc_activity_apply(
        const REF_getter<Cellable>& cc, TIME_mks now, t_params& ttt, b_params& bbb, _db_to_save& dbd,
        int& applied_granule, int& applied_contract, int& applied_node, int& applied_address)
{
    if (!cc->data.valid()) return "no data";
    auto* act = dynamic_cast<bc_activity*>(cc->data.get());
    if (!act) return "not bc_activity";
    if (!act->ttl.positive()) return "ttl <= 0";
    if (act->_update_time + act->ttl >= now) return "not expired";

    for (auto& dbid : act->dbid) {
        THASH_id h_;
        h_.container = dbid;   // ← bin (32 байта), не hex (64)
        if (h_.container.size() != 32) {
            logNode("gc: dbid '%s' bad size (skip)", dbid.c_str());
            continue;
        }
        auto g = cells::getByDbIdNoCreateConst(root.get(), db_state.get(), h_,true);
        if (!g.valid() || !g->data.valid()) {
            logNode("gc: dbid %s not found (skip)", dbid.c_str());
            continue;
        }

        logNode("gc: dbid=%s ctor_idx=%d", base16::encode(dbid).c_str(), (int)g->payload_ctor_idx);

        switch (g->payload_ctor_idx) {
        case hsh::bc_granule:
            applied_granule++;
            deleteGranule(g->data.get(), ttt.roll, dbd,ttt.b->hb->block_timestamp);
            break;

        case hsh::bc_node: {
            applied_node++;
            auto* n = dynamic_cast<bc_node*>(g->data.get());
            if (!n) break;
            if (n->isEnabled()) {
                logNode("gc: node %s enabled (skip)", n->getName().container.c_str());
                break;
            }
            auto name = n->getName();

            // 1. Вернуть stakes стейкерам
            auto st = cells::getStateNoCreate(root.get(), db_state.get(), ttt.roll,bbb.hb->block_timestamp);
            if (!st.valid()) break;
            for (auto& [user_addr, stake] : n->getStakes()) {
                auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(), user_addr,ttt.roll,ttt.b->hb->block_timestamp);
                if (u.valid()) {
                    u->balance += stake;
                    u->staked_in.erase(name);
                    cells::getActivityNoCreate(root.get(), db_state.get(), u->getDbId(),ttt.roll,ttt.b->hb->block_timestamp)
                        ->update_time(ttt.b->hb->block_timestamp, ttt.roll);
                }
                st->total_stake -= i128(stake);
            }

            // 2. Удалить из bc_nodelist
            auto nl = cells::getNodeListNoCreate(root.get(), db_state.get(),ttt.roll,ttt.b->hb->block_timestamp);
            if (nl.valid()) {
                nl->remove(name);
            }

            // 3. Удалить bc_node
            deleteGranule(n, ttt.roll, dbd,ttt.b->hb->block_timestamp);

            bbb.emit_cmd(ttt.tx_id, 0, "gc_node",
                EmitObj().s("name", name.container).b("stake_returned", true).pack());
            break;
        }

        case hsh::bc_address_state: {
            auto* u = dynamic_cast<bc_address_state*>(g->data.get());
            if (!u) break;
            if (!u->contracts.empty()) { logNode("gc: address has contracts (skip)"); break; }
            if (!u->staked_in.empty()) { logNode("gc: address is staker (skip)"); break; }

            applied_address++;
            i128 burned = u->balance;
            auto st = cells::getStateNoCreate(root.get(), db_state.get(), ttt.roll, bbb.hb->block_timestamp);
            if (st.valid() && burned > 0) {
                // t.markDirty(st.get());
                st->total_supply -= i128(burned);
            }

            deleteGranule(u, ttt.roll, dbd, ttt.b->hb->block_timestamp);
            bbb.emit_cmd(ttt.tx_id, 0, "gc_address_deleted",
                EmitObj().s("addr", base16::encode(g->getDbId()))
                         .s("burned", burned.str()).pack());
            break;
        }

        case hsh::bc_contract: {
            applied_contract++;
            auto* c = dynamic_cast<bc_contract*>(g->data.get());
            if (!c) break;
            auto name = c->name_;

            for (auto& owner_addr : c->owners) {
                auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(), owner_addr, ttt.roll,ttt.b->hb->block_timestamp);
                if (u.valid()) {
                    CONTRACT_id cn; cn.container = name;
                    // t.markDirty(u.get());
                    u->contracts.erase(cn);
                    // cells::getActivityNoCreate(root.get(), db_state.get(), u->getDbId())
                    //     ->update_time(t.b->hb->block_timestamp, t.roll);
                }
            }
            c->owners.clear();

            deleteGranule(c, ttt.roll, dbd,ttt.b->hb->block_timestamp);
            bbb.emit_cmd(ttt.tx_id, 0, "gc_contract_deleted", EmitObj().s("name", name).pack());
            break;
        }

        case hsh::bc_contract_balance: {
            auto* bal = dynamic_cast<bc_contract_balance*>(g->data.get());
            if (bal) {
                auto st = cells::getStateNoCreate(root.get(), db_state.get(),ttt.roll,ttt.b->hb->block_timestamp);
                if (st.valid() && bal->getAmount() > 0) {
                    st->total_supply -= i128(bal->getAmount());
                }
            }
            deleteGranule(g->data.get(), ttt.roll, dbd,ttt.b->hb->block_timestamp);
            break;
        }

        default:
            deleteGranule(g->data.get(), ttt.roll, dbd,ttt.b->hb->block_timestamp);
            break;
        }
    }
    deleteGranule(act, ttt.roll, dbd,ttt.b->hb->block_timestamp);
    return std::nullopt;
}