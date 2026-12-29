#include "Events/System/Net/httpEvent.h"
#include "Events/System/Net/rpcEvent.h"
#include "Events/System/Run/startServiceEvent.h"
#include "Events/System/timerEvent.h"
#include "base16.h"
#include "commonError.h"
#include "Events/Tools/telnetEvent.h"

#include "blake2bHasher.h"
#include "REF.h"
#include "Events/Tools/webHandlerEvent.h"
#include "IUtils.h"
#include "SERVICE_id.h"
#include "IInstance.h"
#include "broadcaster.h"
#include "THASH_id.h"
#include <csignal>
#include <unistd.h>
#include "QUORUM.h"
#include "corelib/mutexInspector.h"
#include "Event/bcEvent.h"
#include <exception>
#include <string>
#include <optional>
#include <cstdarg>
#include <cstdio>
#include <time.h>
#include <map>
#include <vector>
#include <set>
#include <algorithm>
#include "token2gas.h"
#include "nodeService.h"
#include "blocks.h"
#include "epoll_socket_info.h"
#include "event_mt.h"
#include "events_nodeService.hpp"
#include "getenv2.h"
#include "httpConnection.h"
#include "listenerBase.h"
#include "msg.h"
#include "ioBuffer.h"
#include "s_ed.h"
#include "unknown.h"
#include "listenerBuffered1Thread.h"
#include "t_params.h"
#include "__crc32.h"
#include "nodeService.h"
#include "CDatabaseRocksdb.h"
#include "NodeMsgSource.h"
#include "genesis.h"
#include "proceed_merkle_on_transaction_pool_hashers.h"

#include "yyjson_to_quickjs.h"
#include "pack_yyjson.h"
#include "js_tools.h"
#include "jsi/api/ContractHost.h"
#include "NodeGranuleIO.h"
#include "CallStack.h"
#include "CallContext.h"
#include "Events/Tools/telnetEvent.h"
#include "Events/System/Net/httpEvent.h"
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/write_batch.h>
#include <rocksdb/snapshot.h>
#include <rocksdb/utilities/checkpoint.h>
#include "s_key.h"
#include "cells.h"
#include "md_BlockStart.h"
#include "md/md_SlashEvidence.h"

static REF_getter<ContractHost> make_node_contract_host(const REF_getter<IDatabase> &db)
{
    REF_getter<ContractHost> h = new ContractHost();
    h->granules = new NodeGranuleIO(db);
    h->source = new NodeContractSourceIO(db);
    return h;
}

#include "CDatabaseLiteNode.h"
bool Node::Service::on_startService(const systemEvent::startService *)
{
    MUTEX_INSPECTOR;

    if (mode_ == Lite)
    {
        if (uplink_http_addr_.empty())
            return true;
        db_state = new CDatabaseLiteNode(db_name, uplink_http_addr_);
        DBG(logErr2("Node: lite mode, db=%s, http=%s", db_name.c_str(), uplink_http_addr_.c_str()));
    }
    else
    {
        DBG(logErr2("Node: full mode, wait ServiceInit"));
        db_state = new CDatabaseRocksdb(db_name);
        SECURE sec;
        sec.use_ssl = false;
        for (auto &z : http_granule_addr_)
            sendEvent(ServiceEnum::HTTP, new httpEvent::DoListen(z, sec, this));
        sendEvent(ServiceEnum::Timer, new timerEvent::SetTimer(TIMER_STALE_CLEANUP, NULL, NULL, 60., (route_t)this));
        // sendEvent(ServiceEnum::Timer, new timerEvent::SetTimer(TIMER_BLOCK_STATUS, NULL, NULL, 0.2, this));
        sendEvent(ServiceEnum::Timer, new timerEvent::SetTimer(timers::TIMER_BLOCK_START, NULL, NULL, 0.2, this));
        prev_block = load_last_block(db_state.get());
        // Zero means "ask the peers immediately after a restart"; normal
        // commits update this timestamp.ı
        last_block_commit_time = TIME_mks{};
        // Сверяем корневую гранулу ("") с корнем из last_block. Если они
        // расходятся, БД не согласована с закоммиченным блоком — это надо
        // видеть на старте, а не ловить через раунд.
        if (prev_block.valid())
        {
            std::string g;
            auto expected = prev_block->blockInfo->new_root_hash1;
            if (db_state->getGranule("", &g) == 0)
            {
                auto h = blake2b_hash(g);
                if (h != expected)
                    logNode("load: ROOT GRANULE MISMATCH granule=%s prev_block=%s",
                            h.str().c_str(), expected.str().c_str());
                else
                    logNode("load: root granule ok (%s)", h.str().c_str());
            }
            else
                logNode("load: NO root granule in DB (prev_block expects %s)", expected.str().c_str());
        }
        // block_lock=load_signed_block(db_state.get());   // legacy-ключ
        // loadCliVote();                                   // голоса cli (приоритетнее)
        root = getRoot(db_state.get(), prev_block);
        sendEvent(ServiceEnum::Scan, new bcEvent::ServiceInit(my_sk_bls, my_sk_ed, this_node_name, db_state, this));
    }

    contractHost = make_node_contract_host(db_state);

    init_genesis(root.get(), db_state.get());

    if (prev_block.valid())
    {
        if (!verify_block_all(prev_block))
        {
            logNode("if(!verify_block_all(prev_block))");
            prev_block = NULL;
        }
    }
    // load_round_journal();
    if (prev_block.valid())
        data_cache_add(prev_block->getHash(), prev_block);
    hour_cache_ensure();
    cleanup_startup_slots();

    for (auto &z : rpc_addr)
    {
        SECURE sec;
        sec.use_ssl = false;
        sendEvent(ServiceEnum::RPC, new rpcEvent::DoListen(z, sec));
    }
    sendEvent(ServiceEnum::Timer, new timerEvent::SetTimer(timers::TIMER_PERIODIC_CLOCK, NULL, NULL, 0.05, this));
    sendEvent(ServiceEnum::Timer, new timerEvent::SetTimer(timers::TIMER_REPORT_MEM, NULL, NULL, 30., this));

    std::string res;

    sendEvent(ServiceEnum::Telnet, new telnetEvent::RegisterCommand("", "^ds$", "show current element dump", ListenerBase::serviceId));
    sendEvent(ServiceEnum::Telnet, new telnetEvent::RegisterCommand("", "^go\\s+(.+)$", "go to child element", ListenerBase::serviceId));
    sendEvent(ServiceEnum::Telnet, new telnetEvent::RegisterCommand("", "^back$", "go to parent", ListenerBase::serviceId));

    return true;
}
#include "tools_mt.h"
/// Допуск tx в пул: JSON, sender (hex), key_id, подпись ключом из состояния.
/// Общий для клиента (AddTxREQ) и пира (GetTxRSP). Вход чужой — не бросает.
/// tx не меняет: объект пира может быть общим с другими нодами процесса.
std::optional<std::string> Node::Service::check_tx_admission(const REF_getter<MsgData::TX> &tx,
                                                             ADDRESS_id *sender_out, uint64_t *key_id_out)
{
    MUTEX_INSPECTOR;
    auto hash = tx->getHash();
    auto xroot = root;
    yyjson_doc *doc = yyjson_read(tx->tx_body.data(), tx->tx_body.size(), 0);
    if (!doc)
        return "tx_body: invalid json";

    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *sv = root ? yyjson_obj_get(root, "sender") : nullptr;
    yyjson_val *ki = root ? yyjson_obj_get(root, "key_id") : nullptr;
    std::string sender_hex;
    if (sv && yyjson_is_str(sv))
        sender_hex = yyjson_get_str(sv);
    int64_t key_id = -1;
    if (ki && yyjson_is_num(ki))
        key_id = yyjson_get_sint(ki);
    yyjson_doc_free(doc);

    ADDRESS_id senderAddress;
    if (sender_hex.empty())
        return "sender required";
    if (auto e = yy_decode_hex(sender_hex, "sender", senderAddress.addr, 0))
        return e;
    auto u = cells::getAddressStateNoCreateConst(xroot.get(), db_state.get(), senderAddress);
    if (!u.valid())
        return "sender address not found";
    if (key_id < 0)
        return "key_id required";
    auto k = u->getKey((uint64_t)key_id);
    if (!k)
        return "key_id not found";
    if (!verify(*k, tx->sig_ed_bin, hash.container))
        return "verify failed";

    if (sender_out)
        *sender_out = senderAddress;
    if (key_id_out)
        *key_id_out = (uint64_t)key_id;
    return std::nullopt;
}

bool Node::Service::AddTxREQ(const bcEvent::AddTxREQ *e)
{
    MUTEX_INSPECTOR;
    auto hash = e->tx->getHash();
    ADDRESS_id senderAddress;
    uint64_t key_id = 0;
    auto err = check_tx_admission(e->tx, &senderAddress, &key_id);

    if (!err)
    {
        e->tx->sender_addr = senderAddress;
        e->tx->sender_key_id = key_id;
        e->tx->sender_resolved = true;
        transaction_pool.insert_or_assign(hash, e->tx);

        // Local tx on the leader is an event for the short collection debounce.
        if (getMetaFull()->leader().name == this_node_name)
        {
            auto hb = slot_hb(epoch_current());
            if (hb.valid())
                sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_TX_DEBOUNCE, NULL, NULL, 0.5, this));
        }
    }
    passEvent(new bcEvent::AddTxRSP(hash, err.has_value(), err ? *err : "transaction added to pool",
                                    poppedFrontRoute(e->route)));
    return true;
}

// TODOY: сделано — фильтрация дерева рассылки по «живым» убрана совсем.
// Сейчас рассылка идёт по всему vne; вернуть можно, если понадобится.
bool Node::Service::on_timer(const timerEvent::TickTimer *e)
{
    MUTEX_INSPECTOR;
    if (e->tid == timers::TIMER_BLOCK_START)
    {
        MUTEX_INSPECTOR;
        TIMER_BLOCK_START();

        return true;
    }
    if (e->tid == TIMER_STALE_CLEANUP)
    {
        MUTEX_INSPECTOR;
        cleanup_stale(getNow().v);
        {
            MUTEX_INSPECTOR;
            const int64_t now = getNow().v;
            const int64_t ttl = (int64_t)DATA_CACHE_TTL_SEC * 1000000;

            int cnt = 0;
            for (auto it = data_cache.begin(); it != data_cache.end();)
            {

                if (now - it->second.first > ttl)
                {
                    // data_cache.erase(it->first);
                    it = data_cache.erase(it);
                    cnt++;
                }
                else
                    ++it;
            }
            logNode("[data_cache] cleanup %d items", cnt);
        }
        return true;
    }
    if (e->tid == TIMER_PERIODIC_CLOCK)
    {
        MUTEX_INSPECTOR;
        if (sync_in_progress)
        {
            logNode("skipped: sync in progress %s %d", __FILE__, __LINE__);
            return true;
        }
        return true;
    }
    if (e->tid == timers::TIMER_REPORT_MEM)
    {
        // report_mem();
    }
    return true;
}
bool Node::Service::on_alarm(const timerEvent::TickAlarm *e)
{
    MUTEX_INSPECTOR;

    switch (e->tid)
    {
    case timers::ALARM_SYNC_REQUIRED:
    {
        MUTEX_INSPECTOR;
        ALARM_SYNC_REQUIRED();
        return true;
    }
    case timers::ALARM_VALIDATE_BLOCK_END:
    {
        MUTEX_INSPECTOR;
        ALARM_VALIDATE_BLOCK_END();
        return true;
    }
    case timers::ALARM_BLOCK_START_END:
    {
        MUTEX_INSPECTOR;
        ALARM_BLOCK_START_END();
        return true;
    }
    case timers::ALARM_TX_DEBOUNCE:
    {
        MUTEX_INSPECTOR;
        ALARM_TX_DEBOUNCE();
        return true;
    }
    // ALARM_BLOCK_START_END больше не используется: сборку оффера
    // дёргает TIMER_BLOCK_START, потому что RSP приходят по одному разу.
    case timers::ALARM_SYNC_WATCHDOG:
    {
        MUTEX_INSPECTOR;
        if (!sync_in_progress)
            return true;
        logNode("sync watchdog: no activity for %.1f s — aborting sync, root from DB", SYNC_WATCHDOG_SEC);
        sync_in_progress = false;
        root = getRoot(db_state.get(), prev_block);
        return true;
    }
    case timers::ALARM_DL_TIMEOUT:
    {
        MUTEX_INSPECTOR;
        int64_t id = atoll(e->data->container.c_str());
        auto it = dl_tasks.find(id);
        if (it != dl_tasks.end())
        {
            auto done = it->second.done;
            dl_tasks.erase(it);
            logNode("[dl] task=%lld timeout", (long long)id);
            if (done)
                done(false);
        }
        return true;
    }
    case timers::ALARM_HB_LOCK:
    {
        MUTEX_INSPECTOR;
        ALARM_HB_LOCK(e);
        return true;
    }

    default:
        logNode("unhandled alarm %d", e->tid);
    }

    return false;
}

// Проверка под mutex, что hb_lock пуст или принадлежит этому же HB.
bool Node::Service::hb_lock_check_hash(const THASH_id &hash)
{
    std::lock_guard<std::mutex> g(hb_lock_mx);
    return !hb_lock.valid() || hb_lock->getHash() == hash;
}

bool Node::Service::hb_lock_check(const REF_getter<MsgData::HeartBeatREQ> &hb)
{
    if (!hb.valid())
        return false;
    return hb_lock_check_hash(hb->getHash());
}

REF_getter<MsgData::HeartBeatREQ> Node::Service::hb_lock_snapshot()
{
    std::lock_guard<std::mutex> g(hb_lock_mx);
    return hb_lock;
}

void Node::Service::hb_lock_schedule(uint64_t token)
{
    sendEvent(ServiceEnum::Timer,
              new timerEvent::ResetAlarm(timers::ALARM_HB_LOCK,
                                         toRef(std::to_string(token)),
                                         NULL, HB_LOCK_TIMEOUT_SEC, this));
}

// Захват на успешном подписании стартблока (или создании HB лидером).
// Если lock уже стоит на другом HB — false: подписывать/создавать нельзя.
bool Node::Service::hb_lock_acquire(const REF_getter<MsgData::HeartBeatREQ> &hb)
{
    if (!hb.valid())
        return false;
    uint64_t token = 0;
    bool started = false;
    {
        std::lock_guard<std::mutex> g(hb_lock_mx);
        if (!hb_lock.valid())
        {
            hb_lock = hb;
            hb_lock_block_voted = false;
            token = ++hb_lock_token;
            started = true;
        }
        else if (hb_lock->getHash() == hb->getHash())
        {
            token = hb_lock_token;
        }
        else
        {
            return false;
        }
    }
    if (started)
    {
        hb_lock_schedule(token);
        logNode("hb_lock: acquired hb=%s round=%d",
                hb->getHash().str().c_str(), (int)hb->round);
    }
    return true;
}

void Node::Service::hb_lock_touch_hash(const THASH_id &hash)
{
    uint64_t token = 0;
    bool arm = false;
    {
        std::lock_guard<std::mutex> g(hb_lock_mx);
        if (hb_lock.valid() && !hb_lock_block_voted && hb_lock->getHash() == hash)
        {
            token = hb_lock_token;
            arm = true;
        }
    }
    if (arm)
        hb_lock_schedule(token);
}

void Node::Service::hb_lock_touch(const REF_getter<MsgData::HeartBeatREQ> &hb)
{
    if (hb.valid())
        hb_lock_touch_hash(hb->getHash());
}

// После собственного ValidateBlockRSP lock становится жёстким: таймер его
// больше не снимает (release только commit/sync).
bool Node::Service::hb_lock_mark_block_voted(const REF_getter<MsgData::HeartBeatREQ> &hb)
{
    if (!hb.valid())
        return false;
    uint64_t token = 0;
    {
        std::lock_guard<std::mutex> g(hb_lock_mx);
        if (!hb_lock.valid() || hb_lock->getHash() != hb->getHash())
            return false;
        hb_lock_block_voted = true;
        token = hb_lock_token;
    }
    sendEvent(ServiceEnum::Timer,
              new timerEvent::StopAlarm(timers::ALARM_HB_LOCK,
                                        toRef(std::to_string(token)), this));
    logNode("hb_lock: block voted -> hard lock hb=%s", hb->getHash().str().c_str());
    return true;
}

void Node::Service::hb_lock_clear(const char *why)
{
    uint64_t token = 0;
    std::string hash;
    bool had = false;
    {
        std::lock_guard<std::mutex> g(hb_lock_mx);
        if (hb_lock.valid())
        {
            token = hb_lock_token;
            hash = hb_lock->getHash().str();
            hb_lock = nullptr;
            hb_lock_block_voted = false;
            ++hb_lock_token;
            had = true;
        }
    }
    if (had)
    {
        sendEvent(ServiceEnum::Timer,
                  new timerEvent::StopAlarm(timers::ALARM_HB_LOCK,
                                            toRef(std::to_string(token)), this));
        logNode("hb_lock: cleared (%s) hb=%s", why, hash.c_str());
    }
}

void Node::Service::ALARM_HB_LOCK(const timerEvent::TickAlarm *e)
{
    uint64_t token = 0;
    if (e && e->data.valid())
        token = strtoull(e->data->container.c_str(), nullptr, 10);
    bool had = false;
    bool hard = false;
    std::string hash;
    {
        std::lock_guard<std::mutex> g(hb_lock_mx);
        if (!hb_lock.valid() || token != hb_lock_token)
        {
            logNode("hb_lock: stale alarm token=%llu", (unsigned long long)token);
            return;
        }
        had = true;
        hard = hb_lock_block_voted;
        hash = hb_lock->getHash().str();
        if (!hard)
        {
            hb_lock = nullptr;
            hb_lock_block_voted = false;
            ++hb_lock_token;
        }
    }
    if (!had)
        return;
    if (hard)
        logNode("hb_lock: timeout ignored (block already voted) hb=%s", hash.c_str());
    else
        logNode("hb_lock: timeout -> released hb=%s", hash.c_str());
}

bool Node::Service::handleEvent(const REF_getter<Event::Base> &e)
{
    MUTEX_INSPECTOR;
    // для лога в catch: там 'e' — это уже std::exception
    const auto ev_id = e->id;
    XTRY;
    try
    {
        MUTEX_INSPECTOR;
        auto &ID = e->id;
        switch (ID)
        {
        case bcEventEnum::LiteSetUplinkREQ:
            return on_LiteSetUplinkREQ((const bcEvent::LiteSetUplinkREQ *)e.get());
        case bcEventEnum::ClientMsg:
            return ClientMsg((const bcEvent::ClientMsg *)e.get());
        case bcEventEnum::AddTxREQ:
            return AddTxREQ(static_cast<const bcEvent::AddTxREQ *>(e.get()));

        case bcEventEnum::syncGetGranulesREQ:
            return syncGetGranulesREQ((const bcEvent::syncGetGranulesREQ *)e.get());
        case bcEventEnum::syncGetGranulesRSP:
            return syncGetGranulesRSP((const bcEvent::syncGetGranulesRSP *)e.get());
        case bcEventEnum::NodeMsgREQ:
            return NodeMsgREQ((const bcEvent::NodeMsgREQ *)e.get());
        case bcEventEnum::NodeMsgRSP:
            return NodeMsgRSP((const bcEvent::NodeMsgRSP *)e.get());
        case bcEventEnum::GetHashedDataREQ:
            return on_GetHashedDataREQ((const bcEvent::GetHashedDataREQ *)e.get());
        case bcEventEnum::GetHashedDataRSP:
            return on_GetHashedDataRSP((const bcEvent::GetHashedDataRSP *)e.get());
        case timerEventEnum::TickTimer:
            return on_timer((const timerEvent::TickTimer *)e.get());
        case timerEventEnum::TickAlarm:
            return on_alarm((const timerEvent::TickAlarm *)e.get());
        case webHandlerEventEnum::RequestIncoming:
            return on_RequestIncoming((const webHandlerEvent::RequestIncoming *)e.get());
        case telnetEventEnum::CommandEntered:
            return on_CommandEntered((const telnetEvent::CommandEntered *)e.get());
        case systemEventEnum::startService:
            return on_startService((const systemEvent::startService *)e.get());
        case bcEventEnum::ClientMsgReply:
            passEvent(e);
            return true;
        case httpEventEnum::RequestIncoming:
            return RequestIncoming(static_cast<const httpEvent::RequestIncoming *>(e.get()));
        case rpcEventEnum::IncomingOnAcceptor:
        {
            MUTEX_INSPECTOR;
            const rpcEvent::IncomingOnAcceptor *ev = static_cast<const rpcEvent::IncomingOnAcceptor *>(e.get());
            auto &IDA = ev->e->id;

            switch (IDA)
            {
            case bcEventEnum::ClientMsg:
                return ClientMsg((const bcEvent::ClientMsg *)ev->e.get());
            case bcEventEnum::AddTxREQ:
                return AddTxREQ(static_cast<const bcEvent::AddTxREQ *>(ev->e.get()));
            case bcEventEnum::GetHashedDataREQ:
                return on_GetHashedDataREQ(static_cast<const bcEvent::GetHashedDataREQ *>(ev->e.get()));
            case bcEventEnum::GetHashedDataRSP:
                return on_GetHashedDataRSP(static_cast<const bcEvent::GetHashedDataRSP *>(ev->e.get()));

            case bcEventEnum::syncGetGranulesREQ:
                return syncGetGranulesREQ((const bcEvent::syncGetGranulesREQ *)ev->e.get());
            case bcEventEnum::syncGetGranulesRSP:
                return syncGetGranulesRSP((const bcEvent::syncGetGranulesRSP *)ev->e.get());
            case bcEventEnum::NodeMsgREQ:
                return NodeMsgREQ((const bcEvent::NodeMsgREQ *)ev->e.get());
            case bcEventEnum::NodeMsgRSP:
                return NodeMsgRSP((const bcEvent::NodeMsgRSP *)ev->e.get());
            default:
                throw CommonError("unhabdled ev %d %s", IDA, iUtils->genum_name(IDA));
            }
        }
        break;
        case rpcEventEnum::IncomingOnConnector:
        {
            MUTEX_INSPECTOR;
            const rpcEvent::IncomingOnConnector *ev = static_cast<const rpcEvent::IncomingOnConnector *>(e.get());
            auto &IDC = ev->e->id;
            switch (IDC)
            {
            case bcEventEnum::ClientMsg:
                return ClientMsg((const bcEvent::ClientMsg *)ev->e.get());
            case bcEventEnum::AddTxREQ:
                return AddTxREQ(static_cast<const bcEvent::AddTxREQ *>(ev->e.get()));
            case bcEventEnum::syncGetGranulesREQ:
                return syncGetGranulesREQ((const bcEvent::syncGetGranulesREQ *)ev->e.get());
            case bcEventEnum::syncGetGranulesRSP:
                return syncGetGranulesRSP((const bcEvent::syncGetGranulesRSP *)ev->e.get());
            case bcEventEnum::NodeMsgREQ:
                return NodeMsgREQ((const bcEvent::NodeMsgREQ *)ev->e.get());
            case bcEventEnum::NodeMsgRSP:
                return NodeMsgRSP((const bcEvent::NodeMsgRSP *)ev->e.get());

            default:
                throw CommonError("unhabdled ev %d %s", IDC, iUtils->genum_name(IDC));
            }
        }
        break;

        default:
            throw CommonError("unhabdled ev %d %s", ID, iUtils->genum_name(ID));
        }
    }
    catch (std::exception &e)
    {
        // id в том же виде, что в get_symbol_name.cpp: 0x%08x + имя.
        // Для незарегистрированных событий имя = "unknown", но код виден.
        logNode("Node std::exception %s @ev 0x%08x %s",
                e.what(), (unsigned)ev_id, iUtils->genum_name((uint32_t)ev_id));
    }
    XPASS;
    return false;
}
#include <regex>
static bool match(const std::string &re, const std::string &buf, std::vector<std::string> &tokens)
{
    MUTEX_INSPECTOR;
    std::regex rgx(re);
    std::smatch match;
    if (std::regex_search(buf, match, rgx))
    {
        tokens.clear();
        for (size_t i = 0; i < match.size(); i++)
        {
            tokens.push_back(match[i].str());
        }
        return true;
    }
    return false;
}
bool Node::Service::on_CommandEntered(const telnetEvent::CommandEntered *e)
{
    MUTEX_INSPECTOR;
    logNode("telnet command %s", e->command.c_str());
    std::vector<std::string> tokens;
    auto ds = "^ds$";
    auto go = "^go\\s+(.+)$";
    auto back = "^back$";
    if (match("^make_snapshot$", e->command, tokens))
    {
        auto db = dynamic_cast<CDatabaseRocksdb *>(db_state.get());
        if (!db)
        {
            sendEvent(ServiceEnum::Telnet, new telnetEvent::Reply(e->socketId, "make_snapshot: not rocksdb\n", this));
            return true;
        }
        std::string ts = std::to_string(time(NULL));
        std::string snap_path = db_name + "_snapshot_" + ts;
        rocksdb::Checkpoint *cp = nullptr;
        rocksdb::Status s = rocksdb::Checkpoint::Create(db->db_ptr, &cp);
        if (s.ok())
            s = cp->CreateCheckpoint(snap_path);
        delete cp;
        sendEvent(ServiceEnum::Telnet, new telnetEvent::Reply(e->socketId,
                                                              (std::string) "make_snapshot: " + (s.ok() ? "ok " : "err ") + snap_path + "\n", this));
        return true;
    }
    if (match(ds, e->command, tokens))
    {
    }
    if (match(go, e->command, tokens))
    {

        sendEvent(ServiceEnum::Telnet, new telnetEvent::Reply(e->socketId, "if(match(go, e->command, tokens)) " + std::to_string(tokens.size()) + "\n", this));
        if (tokens.size() == 2)
        {
            sendEvent(ServiceEnum::Telnet, new telnetEvent::Reply(e->socketId, "if(tokens.size()==2)\n", this));
            telnet_data_path.push_back(tokens[1]);
        }
    }
    if (match(back, e->command, tokens))
    {
        telnet_data_path.pop_back();
    }

    sendEvent(ServiceEnum::Telnet, new telnetEvent::Reply(e->socketId, "NodeService received command: " + e->command + "\n", this));

    return true;
}

Node::Service::~Service()
{
}

bool Node::Service::NodeMsgREQ(const bcEvent::NodeMsgREQ *m)
{
    // sync_in_progress больше не логируем: это состояние, а не отказ.

    auto &s = filter_NodeMsgREQ[m->node_signer][m->node_start_timestamp];
    while (s.size() > 100)
    {
        s.erase(s.begin());
    }
    if (s.count(m->seqId2))
    {
        logNode("filter_NodeMsgREQ.count(m->seqId2) %lld", m->seqId2);
        return true;
    }
    s.insert(m->seqId2);
    {
        // Раньше здесь стоял if(!sync_in_progress): режим синка выключен,
        // защита теперь в проверках перед подписью.
        auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), m->node_signer);
        if (!n.valid())
            return true;
        if (!verify_ed_pk(n->get_ed_pk(), m->signature, blake2b_hash(m->msg_payload)))
        {
            logNode("verify failed 11");
            return true;
        }
    }
    inBuffer in(m->msg_payload);
    auto id = in.get_PN();

    REF_getter<MsgData::Base> msg = msgFactory.create(id);
    msg->unpack(in);

    if (!sync_in_progress)
    {
        switch (msg->type)
        {
        case msgid::ValidateBlockRSP:
            return ValidateBlockRSP(static_cast<const MsgData::ValidateBlockRSP *>(msg.get()), m->node_signer, m->route);
        case msgid::AbortOffer:
            return AbortOffer(static_cast<const MsgData::AbortOffer *>(msg.get()), m->node_signer, m->route);
        case msgid::AbortTargetRSP:
            return AbortTargetRSP(static_cast<const MsgData::AbortTargetRSP *>(msg.get()), m->node_signer, m->route);
        case msgid::AbortTargetCERT:
            return AbortTargetCERT(static_cast<const MsgData::AbortTargetCERT *>(msg.get()), m->node_signer, m->route);
        case msgid::GetTxRSP:
            return GetTxRSP(static_cast<const MsgData::GetTxRSP *>(msg.get()), m->node_signer, m->route);
        case msgid::PushOfferREQ:
            return PushOfferREQ(static_cast<const MsgData::PushOfferREQ *>(msg.get()), m->node_signer, m->route);
        case msgid::TxCollection:
            return TxCollectionREQ(static_cast<const MsgData::TxCollection *>(msg.get()), m->node_signer, m->route);
        case msgid::ValidateBlockCERT:
            return ValidateBlockCERT(static_cast<const MsgData::ValidateBlockCERT *>(msg.get()), m->node_signer, m->route);
        case msgid::BlockCERT:
            return BlockCERT(static_cast<const MsgData::BlockCERT *>(msg.get()), m->node_signer, m->route);
        case msgid::SlashEvidence:
            // Evidence принимаем в кеш по хешу; проверка — при включении в оффер/исполнении.
            data_cache_add(msg->getHash(), msg);
            return true;
        case msgid::BlockDiffValidateREQ:
            return BlockDiffValidateREQ(static_cast<const MsgData::BlockDiffValidateREQ *>(msg.get()), m->node_signer, m->route);
        case msgid::HeartBeatREQ:
            return HeartBeatREQ(static_cast<const MsgData::HeartBeatREQ *>(msg.get()), m->node_signer, m->route);

        default:
            throw CommonError("unjandled3 MsgData %s", msgName(msg->type));
        }
    }
    else
    {
        switch (msg->type)
        {
        case msgid::GetTxREQ:
        case msgid::PushOfferREQ:
        case msgid::ValidateBlockCERT:
            // case msgid::ConfirmLeaderREQ:

        default:
            logNode("skipped in sync mode %s", msgName(msg->type));
        }
    }

    return true;
}

bool Node::Service::NodeMsgRSP(const bcEvent::NodeMsgRSP *m)
{
    if (m->route.size())
    {
        passEvent(m);
        return true;
    }

    auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), m->node_signer);
    if (!n.valid())
    {
        logNode("NodeMsgRSP from unknown node %s, ignore", m->node_signer.container.c_str());
        return true;
    }
    if (!verify_ed_pk(n->get_ed_pk(), m->signature, blake2b_hash(m->msg_payload)))
    {
        logNode("verify failed @4");
        return true;
    }
    inBuffer in(m->msg_payload);
    auto id = in.get_PN();

    REF_getter<MsgData::Base> ee = msgFactory.create(id);
    ee->unpack(in);

    switch (id)
    {
    case msgid::GetTxRSP:
        return GetTxRSP(static_cast<const MsgData::GetTxRSP *>(ee.get()), m->node_signer, m->route);
    case msgid::ValidateBlockRSP:
        return ValidateBlockRSP(static_cast<const MsgData::ValidateBlockRSP *>(ee.get()), m->node_signer, m->route);
    case msgid::AbortTargetRSP:
        return AbortTargetRSP(static_cast<const MsgData::AbortTargetRSP *>(ee.get()), m->node_signer, m->route);
    default:
        throw CommonError("unhandled22 p020 %s", msgName(id));
        break;
    }

    return true;
}

TIME_mks Node::Service::getNow()
{
    return TIME_mks{iUtils->getNow().v + clock_lag_us_};
}

Node::Service::Service(const SERVICE_id &id, const std::string &nm, IInstance *ins, Mode m)
    : UnknownBase(nm),
      ListenerBuffered1Thread(nm, id),
      Broadcaster(ins),
      iInstance(ins),
      mode_(m)
{
    MUTEX_INSPECTOR;
    clock_lag_us_ = ins->getConfig()->get_int64_t("clock_lag_us", 0, "test clock skew (us, signed)");
    node_start_timestamp = getNow().v;

    if (mode_ == Lite)
    {
        // Lite: без сети, без ключей. Только uplink + локальный кеш.
        uplink_http_addr_ = ins->getConfig()->get_string("node_http_addr", "", "full node /granule addr (required for lite)");
        db_name = ins->getConfig()->get_string2("db_name", "db/nl0", "lite db name");
        return;
    }

    // Full
    rpc_addr = ins->getConfig()->get_tcpaddr("rpc_addr", "127.0.0.1:2345", "rpc address(es) of node ex: ip:port,ip2:port2");
    web_addr = ins->getConfig()->get_tcpaddr("web_addr", "127.0.0.1:2347", "web address(es) of node ex: ip:port,ip2:port2");

    std::string bls_sk_hex = iInstance->getConfig()->get_string("my_sk_bls", "", "BLS secret (hex, inline)");
    std::string ed_sk_hex = iInstance->getConfig()->get_string("my_sk_ed", "", "Ed secret (hex, inline)");
    if (!bls_sk_hex.empty())
        my_sk_bls.deserializebase16Str(bls_sk_hex);
    else
        my_sk_bls.deserializebase16Str(getenv2(my_sk_bls_env_key));
    if (!ed_sk_hex.empty())
        my_sk_ed = base16::decode(ed_sk_hex);
    else
        my_sk_ed = base16::decode(getenv2(my_sk_ed_env_key));

    this_node_name.container = ins->getConfig()->get_string("this_node_name", "n0", "registered name of node");
    db_name = ins->getConfig()->get_string2("db_name", "grain", "db name");
    http_granule_addr_ = ins->getConfig()->get_tcpaddr("http_granule_addr", "127.0.0.1:3301", "HTTP /granule addr (full mode)");
}

bool Node::Service::on_RequestIncoming(const webHandlerEvent::RequestIncoming *)
{
    MUTEX_INSPECTOR;
    return true;
}
void registerNodeService(const char *pn)
{
    MUTEX_INSPECTOR;
    /// регистрация в фабрике сервиса и событий

    XTRY;
    if (pn)
    {
        iUtils->registerPlugingInfo(pn, IUtils::PLUGIN_TYPE_SERVICE, ServiceEnum::Node, "Node", getEvents_nodeService());
        iUtils->registerPlugingInfo(pn, IUtils::PLUGIN_TYPE_SERVICE, ServiceEnum::NodeLite, "NodeLite", getEvents_nodeService());
    }
    else
    {
        iUtils->registerService(ServiceEnum::Node, Node::Service::constructFull, "Node");
        iUtils->registerService(ServiceEnum::NodeLite, Node::Service::constructLite, "NodeLite");
        regEvents_nodeService();
    }
    XPASS;
}

bool Node::Service::RequestIncoming(const httpEvent::RequestIncoming *e)
{
    MUTEX_INSPECTOR;
    if (mode_ != Full)
        return true;
    auto uri = std::string(e->req->url);
    if (uri.rfind("/granule", 0) != 0)
        return true;

    std::map<std::string, std::string> q;
    auto pos = uri.find('?');
    if (pos != std::string::npos)
    {
        std::string qs = uri.substr(pos + 1);
        size_t start = 0;
        while (start < qs.size())
        {
            size_t amp = qs.find('&', start);
            std::string pair = qs.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
            size_t eq = pair.find('=');
            if (eq != std::string::npos)
                q[pair.substr(0, eq)] = pair.substr(eq + 1);
            if (amp == std::string::npos)
                break;
            start = amp + 1;
        }
    }
    std::string addr_hex = q.count("addr") ? q["addr"] : "";
    std::string hash_hex = q.count("hash") ? q["hash"] : "";

    HTTP::Response rsp(e->req);
    rsp.setHeader("Content-Type", "application/json");
    if (addr_hex.empty())
    {
        rsp.setStatus(400);
        rsp.make_response(R"({"error":"addr required"})");
        return true;
    }
    std::string addr_bin = base16::decode(addr_hex);
    if (addr_bin.size() != 32)
    {
        rsp.setStatus(400);
        rsp.make_response(R"({"error":"addr must be 32 bytes hex"})");
        return true;
    }
    std::string expected_hash = hash_hex.empty() ? "" : base16::decode(hash_hex);
    if (!expected_hash.empty() && expected_hash.size() != 32)
    {
        rsp.setStatus(400);
        rsp.make_response(R"({"error":"hash must be 32 bytes hex"})");
        return true;
    }

    // 1) актуальное
    std::string body;
    int r = db_state->getGranule(addr_bin, &body);
    if (r == 0 && !body.empty())
    {
        if (expected_hash.empty() || blake2b_hash(body).container == expected_hash)
        {
            rsp.make_response(R"({"body":")" + base16::encode(body) + R"(","stale":false})");
            return true;
        }
    }
    // 2) stale_cache по hash
    if (!expected_hash.empty())
    {
        std::string stale_body;
        if (get_stale(expected_hash, stale_body))
        {
            rsp.make_response(R"({"body":")" + base16::encode(stale_body) + R"(","stale":true})");
            return true;
        }
    }
    // 3) 404
    rsp.setStatus(404);
    rsp.make_response(R"({"error":"not found"})");
    return true;
}
std::optional<uint32_t> Node::Service::my_bls_key_id()
{
    auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), this_node_name);
    if (!nd.valid())
        return std::nullopt;
    return nd->find_bls_key_version(blst_cpp::PublicKey(my_sk_bls));
}

std::optional<uint32_t> Node::Service::my_ed_key_id()
{
    auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), this_node_name);
    if (!nd.valid())
        return std::nullopt;
    const std::string pk = extract_public_ed(my_sk_ed);
    for (size_t i = nd->ed_keys_count(); i--;)
        if (nd->get_ed_key((uint32_t)i) == pk)
            return (uint32_t)i;
    return std::nullopt;
}

bool Node::Service::verify_leader_signed_offer(const MsgData::PushOfferREQ *offer)
{
    MUTEX_INSPECTOR;
    if (!offer || !offer->hb.valid())
    {
        logNode("offer verify: no hb");
        return false;
    }
    auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), offer->leader);
    if (!nd.valid())
    {
        logNode("offer verify: unknown leader %s", offer->leader.container.c_str());
        return false;
    }
    if (offer->leader_ed_key_id >= nd->ed_keys_count())
    {
        logNode("offer verify: bad ed keyId=%u for leader %s",
                (unsigned)offer->leader_ed_key_id, offer->leader.container.c_str());
        return false;
    }
    if (offer->leader_sig.size() != crypto_sign_BYTES)
    {
        logNode("offer verify: missing/bad ed signature for leader %s",
                offer->leader.container.c_str());
        return false;
    }
    if (!verify_ed_pk(nd->get_ed_key(offer->leader_ed_key_id),
                      offer->leader_sig, offer->getSignHash()))
    {
        logNode("offer verify: ed signature mismatch for leader %s",
                offer->leader.container.c_str());
        return false;
    }
    return true;
}

void Node::Service::apply_slash_evidence(b_params &b)
{
    MUTEX_INSPECTOR;
    if (!b.pushOfferREQ.valid() || b.pushOfferREQ->slash_evidence.empty())
        return;
    std::set<THASH_id> seen;
    for (auto &h : b.pushOfferREQ->slash_evidence)
    {
        if (!seen.insert(h).second)
            continue;
        auto se = DC_GET(SlashEvidence, h);
        if (!se.valid())
        {
            logNode("apply_slash: no SlashEvidence %s in cache", h.str().c_str());
            continue;
        }
        if (se->votes.size() < 2)
        {
            logNode("apply_slash: evidence %s votes=%zu (<2)", h.str().c_str(),
                    (size_t)se->votes.size());
            continue;
        }
        // Все голоса evidence — от одной ноды, одной версии ключа и одной эпохи;
        // нужны минимум два разных blockInfo. Голосов может быть больше двух.
        bool bad = false;
        NODE_id node;
        uint32_t key_id = 0;
        int64_t ep0 = 0;
        std::set<THASH_id> block_hashes;
        for (size_t i = 0; i < se->votes.size(); ++i)
        {
            auto &v = se->votes[i];
            if (!v.valid() || !v->blockInfo.valid() || !v->blockInfo->heart_beat.valid())
            {
                logNode("apply_slash: evidence %s bad vote %zu", h.str().c_str(), i);
                bad = true;
                break;
            }
            if (i == 0)
            {
                node = v->node_validator;
                key_id = v->key_id;
                ep0 = v->blockInfo->heart_beat->new_epoch;
            }
            else if (v->node_validator != node || v->key_id != key_id ||
                     v->blockInfo->heart_beat->new_epoch != ep0)
            {
                logNode("apply_slash: evidence %s mixed node/keyId/epoch", h.str().c_str());
                bad = true;
                break;
            }
            block_hashes.insert(v->blockInfo->getHash());
        }
        if (bad)
            continue;
        if (block_hashes.size() < 2)
        {
            logNode("apply_slash: evidence %s has only %zu distinct blockInfo",
                    h.str().c_str(), (size_t)block_hashes.size());
            continue;
        }
        auto n = cells::getNodeNoCreate(root.get(), db_state.get(), node,
                                        NULL, b.hb->block_timestamp);
        if (!n.valid())
        {
            logNode("apply_slash: node %s not found", node.container.c_str());
            slash_votes.erase(node);
            continue;
        }
        if (key_id >= n->bls_keys_count())
        {
            logNode("apply_slash: node %s bad keyId %u", node.container.c_str(),
                    (unsigned)key_id);
            continue;
        }
        bool sig_ok = true;
        for (size_t i = 0; i < se->votes.size(); ++i)
        {
            if (!se->votes[i]->verify(n->get_bls_key(key_id)))
            {
                logNode("apply_slash: evidence %s sig verify failed (vote %zu)",
                        h.str().c_str(), i);
                sig_ok = false;
                break;
            }
        }
        if (!sig_ok)
            continue;
        if (n->get_slashed_epoch() != 0)
        {
            logNode("apply_slash: node %s already slashed at epoch %lld",
                    node.container.c_str(), (long long)n->get_slashed_epoch());
            slash_votes.erase(node);
            continue;
        }
        // Стейкеры больше не держат стейк в этой ноде: иначе обратный индекс
        // staked_in навсегда оставит их «стейкерами» (и GC их не удалит).
        for (auto &z : n->getStakes())
        {
            auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(), z.first,
                                                    NULL, b.hb->block_timestamp);
            if (u.valid())
                u->staked_in.erase(node);
        }
        const i128 burned = n->burn_all_stake();
        n->setEnabled(false);
        n->set_slashed_epoch(ep0);
        auto st = cells::getStateNoCreate(root.get(), db_state.get(), NULL, b.hb->block_timestamp);
        if (!st.valid())
            throw CommonError("apply_slash: state not found --@#888");
        st->total_supply -= burned;
        st->total_stake -= burned;
        b.emit_block_cmd("slash",
                         EmitObj().s("node", node.container).s("key_id", std::to_string((unsigned)key_id)).s("epoch", std::to_string((long long)ep0)).s("burned", burned.str()).pack());
        slash_votes.erase(node);
        logNode("apply_slash: node=%s keyId=%u epoch=%lld burned=%s",
                node.container.c_str(), (unsigned)key_id,
                (long long)ep0, burned.str().c_str());
    }
}

THASH_id Node::Service::execute_block(b_params &b, const REF_getter<MsgData::HeartBeatREQ> &lc, MsgData::TxCollection *txs)
{
    MUTEX_INSPECTOR;
    if (prev_block.valid())
    {
        // std::string nv;
        // for (auto& z : prev_block->node_validators) nv += z.container.substr(0,8) + ",";
        // DBG(logNode("[DIAG] prev node_validators(%zu): %s", prev_block->node_validators.size(), nv.c_str()));
    }

    // DBG(logNode("[TRACE execute_block] begin txs=%zu", (size_t)txs->txs.size()));
    // logNode("[execute_block] sender %s",b.)
    {
        auto st = cells::getStateNoCreate(root.get(), db_state.get(), NULL, b.hb->block_timestamp);
        auto bh = lc->new_epoch;
        if (st.valid())
        {

            st->block_height = bh;
        }
    }
#ifdef DEBUG
    {
        std::vector<std::string> ks;
        for (auto &z : db_to_save_Z.cells)
            if (z.first.size() == 32)
                ks.push_back(z.first);
        std::sort(ks.begin(), ks.end());
        std::string all;
        for (auto &k : ks)
        {
            all += k;
            for (auto &z : db_to_save_Z.cells)
                if (z.first == k)
                {
                    all += z.second;
                    break;
                }
        }
        logNode("[DIAG] execute_block IN: cells=%zu leaves=%zu hash=%s", (size_t)db_to_save_Z.cells.size(), ks.size(), blake2b_hash(all).str().c_str());
    }
#endif
    DBG(logNode("execute_block: tx_count=%zu", (size_t)txs->txs.size()));

    // Nonce повышаем после всех tx: внутри цикла u взят до execute_transaction,
    // а откат (unpack_mx) заменяет data-объект — и incNonce уходит в отвязанный объект.
    std::vector<ADDRESS_id> nonce_bumps;
    // nonce из блока применяется после цикла, поэтому в пределах блока
    // второй tx того же сендера должен видеть уже учтённый nonce.
    std::map<ADDRESS_id, int64_t> pending_nonce;
    for (int ti = 0; ti < txs->txs.size(); ti++)
    {
        MUTEX_INSPECTOR;
        // resetBlockExpired(b.validateBlockREQ->heart_beat->node_leader);
        std::optional<std::string> t_err;
        auto tt = txs->txs[ti];
        auto tx_hash = tt->getHash();
        auto &tj = tt->tx_body;
        yyjson_val *jroot2 = yyjson_doc_get_root(tt->doc);
        std::string sender_hex;
        yyjson_val *sv2 = jroot2 ? yyjson_obj_get(jroot2, "sender") : nullptr;
        if (sv2 && yyjson_is_str(sv2))
            sender_hex = yyjson_get_str(sv2);

        int64_t key_id = -1;
        yyjson_val *ki2 = jroot2 ? yyjson_obj_get(jroot2, "key_id") : nullptr;
        if (ki2 && yyjson_is_num(ki2))
            key_id = yyjson_get_sint(ki2);

        ADDRESS_id senderAddress;
        if (sender_hex.empty())
            t_err = "sender address not specified";
        else
            t_err = yy_decode_hex(sender_hex, "sender", senderAddress.addr, 0); // мусор — ошибка tx
        if (!t_err)
        {
            auto uu = cells::getAddressStateNoCreateConst(root.get(), db_state.get(), senderAddress);
            if (!uu.valid())
            {
                t_err = "sender address not found";
            }
            else if (key_id < 0)
            {
                t_err = "key_id required";
            }
            else
            {
                auto k = uu->getKey((uint64_t)key_id);
                if (!k)
                {
                    t_err = "key_id not found";
                }
                else if (!verify(*k, tt->sig_ed_bin, tt->getHash().container))
                {
                    t_err = "verify failed";
                }
            }
        }
        if (!t_err)
        {
            MUTEX_INSPECTOR;
            auto u = cells::getAddressStateNoCreateConst(root.get(), db_state.get(), senderAddress);
            if (!u.valid())
            {
                t_err = "sender invalid";
                logNode("sender invalid");
            }
            if (!t_err)
            {
                int64_t nonce;
                // плохой nonce — ошибка tx, а не падение блока
                t_err = tt->getNonce(nonce);
                if (!t_err && u->getNonce() + pending_nonce[senderAddress] != nonce)
                {
                    logNode("invalid nonce, expected %lld got %lld", u->getNonce() + pending_nonce[senderAddress], nonce);
                    t_err = "invalid nonce";
                }
                if (!t_err)
                {
                    MUTEX_INSPECTOR;
                    if (!lc.valid())
                        logNode("if(!lc.valid()) AA");
                    if (!lc.valid())
                        logNode("if(!lc->heart_beat.valid()) AA");
                    // t_params t;
                    // t.senderAddress=senderAddress;
                    if (getenv("MTJS_TREE_DUMP"))
                        logNode("[TRACE tx-begin] tx=%s", base16::encode(tt->getHash().container).substr(0, 12).c_str());
                    t_err = execute_transaction(tt->getHash(), b, senderAddress, tt, epoch_current());
                    if (getenv("MTJS_TREE_DUMP"))
                        logNode("[TRACE tx-end] tx=%s err=%d", base16::encode(tt->getHash().container).substr(0, 12).c_str(), (int)(t_err ? 1 : 0));
                    nonce_bumps.push_back(senderAddress);
                    pending_nonce[senderAddress]++;
                    // logNode("execute_block: after tx att_blockRoot_children=%d", (int)b.att_data->blockRoot.children.size());
                }
            }
        }
        if (!t_err)
            b.emit_tx_cmd(tx_hash, "result", EmitObj().b("success", true).pack());
        else
            b.emit_tx_cmd(tx_hash, "error", EmitObj().s("error", *t_err).pack());
    }

    // Фаза block-level изменений — вне tx: nonce, затем награды.
    for (auto &a : nonce_bumps)
    {
        auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(), a, NULL, b.hb->block_timestamp);
        if (!u.valid())
        {
            logNode("execute_block: nonce bump: address not found");
            continue;
        }
        u->incNonce();
    }
    {
        // bt.pending_fees+=i128(b.node_rewards);
        if (txs->txs.empty())
        {
            // Финальный (пустой) субблок: раздаём накопленные за блок комиссии
            // нодам один раз (а не на каждом accept — там были разные округления).
            calc_fee_rewards_nodes(b, lc, b.node_rewards);
            // bt.pending_fees=i128(0);
        }
    }
    // Слеши: доказательства эквивокации из оффера применяем до финального merkle.
    apply_slash_evidence(b);
    // Отключаем ноды, не ответившие на прошлый блок (missed_rounds > missed_rounds_max).
    // Детерминировано: тот же вход prev_block->node_validators на всех нодах.
    // Вызов ДО финального merkle, чтобы enabled/missed_rounds попали в root-хеш блока.
    {
        // ВАЖНО: node_validators — это только комитет (подписавшие). Ноды вне
        // комитета живые, но в node_validators не входят — их нельзя считать
        // «пропустившими». Правильный вход — node_diff_validators (все, кто
        // ответил на BlockDiffValidateREQ).
        if (prev_block.valid())
        {
            // Детерминированный вход: комитет из состояния, а не локальный серт.
            std::set<NODE_id> alive_set(b.meta->committe_members.begin(),
                                        b.meta->committe_members.end());
        }
    }
#ifdef DEBUG
    {
        // Из чего складывается корень: сколько изменённых ячеек и какой длины ключи.
        // Если short>0 — это изменения, которые НЕ попадут в аттач (фильтр 32 байта).
        size_t l32 = 0, sh = 0;
        std::string shk;
        for (auto &z : db_to_save_Z.cells)
        {
            if (z.first.size() == 32)
                l32++;
            else
            {
                sh++;
                if (sh <= 8)
                {
                    shk += base16::encode(z.first);
                    shk += "/";
                }
            }
        }
        logNode("execute_block: changed=%zu leaves32=%zu short=%zu shortkeys=%s",
                (size_t)db_to_save_Z.cells.size(), l32, sh, shk.c_str());
    }
#endif
    auto rh = proceed_merkle_on_transaction_pool_hashers(root, db_to_save_Z);
    {
#ifdef DEBUG
        std::vector<std::string> ks;
        for (auto &z : db_to_save_Z.cells)
            if (z.first.size() == 32)
                ks.push_back(z.first);
        std::sort(ks.begin(), ks.end());
        std::string all;
        for (auto &k : ks)
        {
            all += k;
            for (auto &z : db_to_save_Z.cells)
                if (z.first == k)
                {
                    all += z.second;
                    break;
                }
        }
        {
            std::string dump;
            for (auto &k : ks)
            {
                dump += base16::encode(k); // полный ключ
                dump += ":";
                for (auto &z : db_to_save_Z.cells)
                    if (z.first == k)
                    {
                        dump += base16::encode(z.second);
                        break;
                    } // полное значение
                dump += " ";
            }

            DBG(logNode("[DIAGDUMP] %s", dump.c_str()));
        }
#endif
        // {
        //     std::string ik; size_t inn=0;
        //     for (auto& z : db_to_save_Z.cells)
        //         if (z.first.size()<32) { ik += base16::encode(z.first); ik += base16::encode(z.second); inn++; }
        //     logNode("[DIAG] execute_block INNER: n=%zu hash=%s", inn, blake2b_hash(ik).str().c_str());
        // }
        // DBG(logNode("[DIAG] execute_block OUT: cells=%zu leaves=%zu hash=%s root=%s", (size_t)db_to_save_Z.cells.size(), ks.size(), blake2b_hash(all).str().c_str(), rh.str().c_str()));
    }
    return rh;
}

void Node::Service::calc_fee_rewards_nodes(b_params &b, const REF_getter<MsgData::HeartBeatREQ> &lc, i128 total_fees)
{
    MUTEX_INSPECTOR;

    i128 total_staked = i128(0);
    auto nn = cells::getAllNodesConst(root.get(), db_state.get());
    auto local_prev_block = prev_block;
    std::set<NODE_id> ns;
    // v2: PushOfferCERT removed.  Temporary policy: pay the current committee.
    std::set<NODE_id> pay = b.meta->committe_members;
    if (local_prev_block.valid())
    {
        for (auto &z : pay)
        {
            ns.insert(z);
            auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), z);
            if (!n.valid())
                throw CommonError("if(!n.valid()) --@34");

            total_staked += n->get_full_stake();
        }
        for (auto &z : pay)
        {
            auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), z);
            if (!n.valid())
                throw CommonError("if(!n.valid())00@@");

            auto portion = n->get_full_stake() * total_fees / total_staked;
            auto u = cells::getAddressStateNoCreate(root.get(), db_state.get(), n->get_owner(), NULL, b.hb->block_timestamp);
            if (u.valid())
            {
                {

                    u->balance += portion;
                }
            }
            else
            {
                // owner не найден — аномалия (node_create owner должен быть)
                logNode("calc_fee_rewards: owner not found for node %s (skip reward %s)",
                        z.container.c_str(), portion.str().c_str());
            }
            b.emit_block_cmd("reward", EmitObj().s("node", z.container).s("fee", portion.str()).pack());
        }
    }

    b.emit_block_cmd("total_fee", EmitObj().s("fee", total_fees.str()).pack());
}

#include <stdlib.h>
// TODOU: сделано — isNodeGreater не используется, удалён.
bool Node::Service::verify_block_all(const REF_getter<MsgData::ValidateBlockCERT> &lc)
{
    /// Проверка prev_block: кворум >67% по node_diff_validators + агрегат над hash(BlockInfo).
    /// BlockInfo содержит att_data_hash и new_root_hash1 — проверяются и хеш аттача, и корень.
    if (!lc.valid())
        return false;
    if (lc->abort_cert.valid())
    {
        auto mf = getMetaFull();
        return verify_abort_block_cert(lc, mf.get());
    }
    {
        MUTEX_INSPECTOR;
        std::vector<blst_cpp::PublicKey> agg_pk;

        i128 stake = i128(0);
        for (auto &z : lc->node_validators)
        {
            auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), z.first);
            if (!n.valid())
                throw CommonError("if(!n.valid()) #00");
            if (z.second >= n->bls_keys_count())
            {
                logNode("verify_block_all: bad keyId=%u for %s -> reject",
                        (unsigned)z.second, z.first.container.c_str());
                return false;
            }
            agg_pk.push_back(n->get_bls_key(z.second));
            stake += n->get_full_stake();
        }
        i128 full_stake = i128(0);
        auto ls = cells::getAllNodesConst(root.get(), db_state.get());
        for (auto &z : ls)
        {
            if (z->isEnabled())
            {
                full_stake += z->get_full_stake();
            }
        }

        if ((stake * 100) / full_stake < QUORUM)
        {
            logNode("this quorum %lld", (stake * 100) / full_stake);
            logNode("verify lc quorum failed %lld %lld", stake, full_stake);
            return false;
        }
        if (!lc->agg_sig.verify(agg_pk, lc->blockInfo->getHash().container))
        {
            logNode("verify lc - sign invalid");
            return false;
        }
    }

    return true;
}

int64_t Node::Service::catchup_skip_until()
{
    static std::map<std::string, int64_t> cache;
    auto it = cache.find(this_node_name.container);
    if (it != cache.end())
        return it->second;
    int64_t v = 0;
    const char *sn = getenv("MTJS_SKIP_NODE");
    const char *sb = getenv("MTJS_SKIP_BLOCKS");
    if (sn && sb && this_node_name.container == std::string(sn))
        v = atoll(sb);
    if (v > 0)
        logNode("[SKIP] node %s ignores blocks up to epoch %lld", this_node_name.container.c_str(), (long long)v);
    cache[this_node_name.container] = v;
    return v;
}

bool Node::Service::verify_block_cert_level(const REF_getter<MsgData::ValidateBlockCERT> &c,
                                            BlockMetaFull *mf, bool *full, bool *committee)
{
    if (full)
        *full = false;
    if (committee)
        *committee = false;
    if (!c.valid() || !c->blockInfo.valid() || !c->blockInfo->heart_beat.valid())
        return false;
    if (c->abort_cert.valid())
    {
        // An abort block is carried as a normal certificate plus the abort
        // target certificate.  It is always a final-level proof.
        if (!verify_abort_block_cert(c, mf))
            return false;
        if (full)
            *full = true;
        if (committee)
            *committee = true;
        return true;
    }
    std::vector<blst_cpp::PublicKey> pks;
    i128 stake = i128(0);
    i128 stake_committee = i128(0);
    for (auto &n : c->node_validators)
    {
        auto nd = cells::getNodeNoCreateConst(root.get(), db_state.get(), n.first);
        if (!nd.valid())
        {
            logNode("verify_block_cert: unknown signer %s -> reject", n.first.container.c_str());
            return false;
        }
        if (n.second >= nd->bls_keys_count())
        {
            logNode("verify_block_cert: bad keyId=%u for %s -> reject",
                    (unsigned)n.second, n.first.container.c_str());
            return false;
        }
        pks.push_back(nd->get_bls_key(n.second));
        auto s = mf->getPrevStake(n.first);
        stake += s;
        if (mf->isMemberCommitte(n.first))
            stake_committee += s;
    }
    if (pks.empty())
        return false;
    if (!c->agg_sig.verify(pks, c->blockInfo->getHash().container))
    {
        logNode("verify_block_cert: agg_sig verify failed");
        return false;
    }
    bool full_ok = mf->full_stake_all.v ? (stake * 100 / mf->full_stake_all > QUORUM) : false;
    bool committee_ok = mf->full_stake_committe.v
                            ? (stake_committee * 100 / mf->full_stake_committe > QUORUM)
                            : false;
    if (full)
        *full = full_ok;
    if (committee)
        *committee = committee_ok;
    DBG(logNode("verify_block_cert: epoch=%lld stake=%s/%s committee=%s/%s signers=%zu -> full=%d committee=%d",
                (long long)c->blockInfo->heart_beat->new_epoch, stake.str().c_str(),
                mf->full_stake_all.str().c_str(), stake_committee.str().c_str(),
                mf->full_stake_committe.str().c_str(), c->node_validators.size(),
                (int)full_ok, (int)committee_ok));
    return true;
}

bool Node::Service::verify_block_cert(const REF_getter<MsgData::ValidateBlockCERT> &c, BlockMetaFull *mf)
{
    bool full = false;
    if (!verify_block_cert_level(c, mf, &full, nullptr))
        return false;
    return full;
}


// ── data plane: кеш данных и задачи async_dl ────────────────────────────
// std::string Node::Service::self_ip()
// {
//     auto me = cells::getNodeNoCreateConst(root.get(), db_state.get(), this_node_name);
//     if (me.valid()) return me->get_ip();
//     return std::string();
// }

REF_getter<MsgData::attachment_data> Node::Service::att_from_cache(const THASH_id &h)
{
    auto d = data_cache_get(h);
    auto *a = dynamic_cast<MsgData::attachment_data *>(d.get());
    if (!a)
        throw CommonError("att_from_cache: attachment_data %s not in cache @#451", h.str().c_str());
    return a;
}

/// Префикс дисковых записей кеша. Ключи ячеек состояния — ровно 32 байта,
/// так что 11-байтовый префикс не пересекается с ними и с "...last_block...".
static const char *CACHE_PREFIX = "___cache___";

void Node::Service::data_cache_add(const THASH_id &h, const REF_getter<MsgData::Base> &p)
{
    // null в кеш класть нельзя: ключ не появится, а data_cache_get вернёт «нет ключа»,
    // и флаг будет молча не выставлен. Флаги — только MsgData::Integer(1).
    if (!p.valid())
        throw CommonError("data_cache_add: null payload for %s @#455", h.str().c_str());

    {
        // пишем сразу: смысл записи — пережить падение внутри блока.
        // Теперь — в отдельную БД кеша (часовые бакеты), а не в state.
        hour_cache_ensure();
        hour_cache.put(h.container, p->getBuffer());
    }
    // data_cache_created[h] = getNow().v;
    if (getenv("MTJS_DATA_TRACE"))
        logNode("[data] cached %s type=%s", h.str().c_str(), msgName(p->type));
}

REF_getter<MsgData::Base> Node::Service::data_cache_get(const THASH_id &h)
{

    // fallback: ищем в БД кеша (часовые бакеты)
    hour_cache_ensure();
    std::string buf;
    if (!hour_cache.get(h.container, buf) || buf.empty())
        return nullptr;
    inBuffer in(buf);

    auto id = in.get_PN();
    REF_getter<MsgData::Base> p = msgFactory.create(id);
    p->unpack(in);

    if (getenv("MTJS_DATA_TRACE"))
        logNode("[data] loaded from disk %s type=%s", h.str().c_str(), msgName(p->type));
    return p;
}

// ── Per-height slot cache (infinite) ────────────────────────────────────
// Consensus objects are keyed by the height they belong to (the active
// epoch_current()), not by their content hash: 1234/hb, 1234/offer,
// 1234/blockcert.  Content-addressed bodies (tx collections, attachments,
// evidence) stay in the hourly data_cache.
static constexpr int64_t SLOT_KEEP_HEIGHTS = 2;

std::string Node::Service::slot_key(int64_t height, const char *kind) const
{
    return std::to_string(height) + "/" + kind;
}

void Node::Service::slot_put(int64_t height, const char *kind, const REF_getter<MsgData::Base> &p)
{
    if (!p.valid())
        throw CommonError("slot_put: null payload key=%s", slot_key(height, kind).c_str());
    hour_cache_ensure();
    hour_cache.put_inf(slot_key(height, kind), p->getBuffer());
    if (getenv("MTJS_DATA_TRACE"))
        logNode("[slot] cached %s type=%s", slot_key(height, kind).c_str(), msgName(p->type));
    if (getenv("MTJS_JOURNAL_TRACE") && (std::string(kind) == "offer" || std::string(kind) == "blockcert"))
        logNode("RoundState persisted epoch=%lld kind=%s type=%s",
                (long long)height, kind, msgName(p->type));
}

REF_getter<MsgData::Base> Node::Service::slot_get(int64_t height, const char *kind)
{
    hour_cache_ensure();
    std::string buf;
    if (!hour_cache.get_inf(slot_key(height, kind), buf) || buf.empty())
        return nullptr;
    inBuffer in(buf);
    auto id = in.get_PN();
    REF_getter<MsgData::Base> p = msgFactory.create(id);
    p->unpack(in);
    if (getenv("MTJS_DATA_TRACE"))
        logNode("[slot] loaded %s type=%s", slot_key(height, kind).c_str(), msgName(p->type));
    if (getenv("MTJS_JOURNAL_TRACE") && (std::string(kind) == "offer" || std::string(kind) == "blockcert"))
        logNode("RoundState loaded epoch=%lld kind=%s type=%s",
                (long long)height, kind, msgName(p->type));
    return p;
}

void Node::Service::slot_erase(int64_t height, const char *kind)
{
    if (!hour_cache.opened())
        return;
    hour_cache.erase_inf(slot_key(height, kind));
}

REF_getter<MsgData::HeartBeatREQ> Node::Service::slot_hb(int64_t height)
{
    return slot_get_as<MsgData::HeartBeatREQ>(height, "hb", msgid::HeartBeatREQ);
}

REF_getter<MsgData::PushOfferREQ> Node::Service::slot_offer(int64_t height)
{
    return slot_get_as<MsgData::PushOfferREQ>(height, "offer", msgid::PushOfferREQ);
}

REF_getter<MsgData::BlockCERT> Node::Service::slot_blockcert(int64_t height)
{
    return slot_get_as<MsgData::BlockCERT>(height, "blockcert", msgid::BlockCERT);
}

void Node::Service::slot_erase_height(int64_t height)
{
    slot_erase(height, "hb");
    slot_erase(height, "offer");
    slot_erase(height, "blockcert");
    slot_erase(height, "my_block_signature");
    slot_erase(height, "my_abort_signature");
    if (hour_cache.opened())
    {
        hour_cache.erase_inf("voted.block." + std::to_string(height));
        hour_cache.erase_inf("voted.abort." + std::to_string(height));
    }
    round_local.erase(height);
    my_block_votes.erase(height);
    signed_abort_targets.erase(height);
}

void Node::Service::cleanup_slot_cache(int64_t old_epoch, int64_t new_epoch)
{
    if (!hour_cache.opened() || new_epoch < 0)
        return;
    // Keep the last SLOT_KEEP_HEIGHTS heights, including the active one:
    // for 2 that is {new_epoch-1, new_epoch}; delete everything older.
    const int64_t keep_from = new_epoch - (SLOT_KEEP_HEIGHTS - 1);
    const int64_t old_from = std::max<int64_t>(0, old_epoch - (SLOT_KEEP_HEIGHTS - 1));

    std::set<std::string> old_hashes;
    auto add_hash = [&](const THASH_id &h)
    {
        if (!h.container.empty())
            old_hashes.insert(h.container);
    };
    auto add_offer_hashes = [&](const REF_getter<MsgData::PushOfferREQ> &o)
    {
        if (!o.valid())
            return;
        add_hash(o->txs_hash);
        for (auto &h : o->slash_evidence)
            add_hash(h);
    };
    auto add_cert_hashes = [&](const REF_getter<MsgData::ValidateBlockCERT> &c)
    {
        if (!c.valid() || !c->blockInfo.valid())
            return;
        add_hash(c->blockInfo->att_data_hash);
        if (c->blockInfo->heart_beat.valid())
        {
            // The head cert is stored content-addressed too.  It may be the
            // only copy a lagging peer can fetch.
            // (For old heights this is usually still the previous block's cert.)
        }
    };
    auto add_slot_hashes = [&](int64_t h)
    {
        add_offer_hashes(slot_offer(h));
        auto bc = slot_blockcert(h);
        if (bc.valid())
            for (auto &z : bc->m_ValidateBlockCERT)
                add_cert_hashes(z.second);
    };

    // Collect content referenced by heights that are being dropped.
    std::vector<int64_t> drop;
    for (int64_t h = old_from; h <= old_epoch; ++h)
    {
        if (h >= 0 && h < keep_from)
        {
            drop.push_back(h);
            add_slot_hashes(h);
        }
    }
    if (drop.empty())
        return;

    // Collect content still referenced by the retained window and by the
    // state/pending/sync objects.  A shared hash must not be erased.
    std::set<std::string> keep_hashes;
    auto keep_hash = [&](const THASH_id &h)
    {
        if (!h.container.empty())
            keep_hashes.insert(h.container);
    };
    auto keep_offer = [&](const REF_getter<MsgData::PushOfferREQ> &o)
    {
        if (!o.valid())
            return;
        keep_hash(o->txs_hash);
        for (auto &h : o->slash_evidence)
            keep_hash(h);
    };
    auto keep_cert = [&](const REF_getter<MsgData::ValidateBlockCERT> &c)
    {
        if (!c.valid() || !c->blockInfo.valid())
            return;
        keep_hash(c->blockInfo->att_data_hash);
    };
    for (int64_t h = std::max<int64_t>(0, keep_from); h <= new_epoch; ++h)
    {
        keep_offer(slot_offer(h));
        auto bc = slot_blockcert(h);
        if (bc.valid())
            for (auto &z : bc->m_ValidateBlockCERT)
                keep_cert(z.second);
        auto myv = slot_get_as<MsgData::ValidateBlockRSP>(h, "my_block_signature", msgid::ValidateBlockRSP);
        if (myv.valid() && myv->blockInfo.valid())
            keep_hash(myv->blockInfo->att_data_hash);
    }
    keep_cert(prev_block);
    for (auto &z : pending_offers)
        keep_offer(z.second);
    for (auto &z : head_certs)
        keep_cert(z.second);
    if (sync_target.valid())
        keep_cert(sync_target);
    for (auto &z : abort_states)
    {
        if (z.second.evidence.valid())
        {
            // AbortEvidence carries block votes, not a content hash; keep its
            // referenced attachment bodies if they are still in the slots.
        }
    }

    for (auto &h : old_hashes)
        if (!keep_hashes.count(h))
            hour_cache.erase(h);

    for (auto &h : drop)
        slot_erase_height(h);
}

void Node::Service::cleanup_startup_slots()
{
    // Simulate one height advance so the slot at E-2 is removed while the
    // last committed height (E-1) and the active height (E) remain.
    const int64_t e = epoch_current();
    if (e > 0)
        cleanup_slot_cache(e - 1, e);
}

void Node::Service::async_dl(const THASH_id &hash,
                             const std::string &source,
                             std::function<void(bool)> done)
{
    MUTEX_INSPECTOR;
    if (data_cache_get(hash).valid())
    {
        done(true);
        return;
    }

    // Дедуп: задача на этот хеш уже в полёте — её колбэк разбудит обработку.
    // Без этого каждый рефреш статуса (0.5с) порождал бы новую загрузку.
    // for (auto& z : dl_tasks)
    //     for (auto& nh : need)
    //         if (z.second.need.count(nh))
    //         {
    //             logNode("[dl] уже в полёте task=%lld, пропускаю", (long long)z.second.id);
    //             return;
    //         }

    dl_task t;
    t.id = ++dl_task_seq;
    // t.need = need;
    // t.have = have;
    t.source = source;
    t.done = done;
    t.deadline_mks = getNow().v + (int64_t)(DL_TASK_TIMEOUT_SEC * 1000000);
    const int64_t id = t.id;
    dl_tasks[id] = t;
    sendEvent(ServiceEnum::Timer,
              new timerEvent::SetAlarm(timers::ALARM_DL_TIMEOUT, toRef(std::to_string(id)),
                                       NULL, DL_TASK_TIMEOUT_SEC, this));
    // logNode("[dl] task=%lld start need=%zu have=%zu sources=%zu",
    //         (long long)id, need.size(), have.size(), sources.size());
    // requestNextDlSource(dl_tasks[id]);
    sendEvent(source, ServiceEnum::Node,
              new bcEvent::GetHashedDataREQ(t.id, hash, ListenerBase::serviceId));
}
/// @brief  проверка валидности хб по хешу текущего состояния.
/// @param hb 
/// @return 
bool Node::Service::can_validate(const REF_getter<MsgData::HeartBeatREQ> &hb)
{
    MUTEX_INSPECTOR;
    if (!hb.valid())
        return false;
    // Пустая база в hb — это генезис: у лидера ещё нет prev_block.
    // Валидно только если мы сами на генезисе (иначе мы впереди него).
    if (hb->prev_root_hash_1.container.empty())
        return !prev_block.valid();
    std::string g;
    if (db_state->getGranule("", &g) != 0)
    {
        logNode("can_validate: no root granule in DB");
        return false;
    }
    auto our = blake2b_hash(g);
    if (our != hb->prev_root_hash_1)
    {
        logNode("can_validate: base mismatch mine=%s hb=%s epoch mine=%lld hb=%lld",
                our.str().c_str(), hb->prev_root_hash_1.str().c_str(),
                (long long)epoch_current(), (long long)hb->new_epoch);
        return false;
    }
    return true;
}

bool Node::Service::on_GetHashedDataREQ(const bcEvent::GetHashedDataREQ *e)
{
    MUTEX_INSPECTOR;
    // std::vector<int> statuses;
    // std::vector<REF_getter<MsgData::Base>> data;
    // for (auto& h : e->hashes)
    // {
    auto p = data_cache_get(e->hash);
    if (p.valid())
    {
        passEvent(new bcEvent::GetHashedDataRSP(e->task_id, e->hash, p, poppedFrontRoute(e->route)));
        // statuses.push_back(HashedData::OK);
        // data.push_back(p);
    }
    //     else
    //         statuses.push_back(HashedData::NOT_FOUND);
    // }
    // logNode("[dl] serve task=%lld asked=%zu found=%zu",
    //         (long long)e->task_id, e->hashes.size(), data.size());
    // sendEvent(e->reply_to, ServiceEnum::Node,
    //           new bcEvent::GetHashedDataRSP(e->task_id, e->hashes, statuses, data, route_t()));
    return true;
}

bool Node::Service::on_GetHashedDataRSP(const bcEvent::GetHashedDataRSP *r)
{
    MUTEX_INSPECTOR;
    auto it = dl_tasks.find(r->task_id);
    if (it == dl_tasks.end())
    {
        // ответ на уже завершённую/просроченную задачу
        logNode("if (it == dl_tasks.end())");
        return true;
    }
    dl_task &t = it->second;
    // Ключ здесь — запрошенный хеш, а не посчитанный: сверяем содержимое,
    // иначе пир может подсунуть произвольные данные под нужный хеш.
    auto got = r->data.valid() ? r->data->getHash() : THASH_id();
    if (!r->data.valid() || got != it->second.need)
    {
        logNode("on_GetHashedDataRSP: hash mismatch want=%s got=%s -> drop",
                it->second.need.str().c_str(), got.str().c_str());
        t.done(false);
        sendEvent(ServiceEnum::Timer,
                  new timerEvent::StopAlarm(timers::ALARM_DL_TIMEOUT,
                                            toRef(std::to_string(r->task_id)), this));
        dl_tasks.erase(r->task_id);
        return true;
    }
    data_cache_add(it->second.need, r->data.get());

    t.done(true);

    sendEvent(ServiceEnum::Timer, new timerEvent::StopAlarm(timers::ALARM_DL_TIMEOUT, toRef(std::to_string(r->task_id)), this));
    dl_tasks.erase(r->task_id);
    // size_t k = 0;   // индекс в data (только OK)
    // for (size_t i = 0; i < r->hashes.size(); i++)
    // {
    //     if (i >= r->statuses.size()) break;
    //     if (r->statuses[i] != HashedData::OK) continue;
    //     if (k >= r->data.size()) break;
    //     auto p = r->data[k++];
    //     if (!p.valid()) continue;
    //     if (p->getHash() != r->hashes[i])
    //     {
    //         logNode("[dl] task=%lld BAD_HASH for %s",
    //                 (long long)r->task_id, r->hashes[i].str().c_str());
    //         continue;
    //     }
    //     data_cache_add(p->getHash(),p.get());
    //     t.have.insert(r->hashes[i]);
    // }

    // if (t.have.size() == t.need.size())
    // {
    //     auto done = t.done;
    //     const int64_t id = t.id;
    //     dl_tasks.erase(it);
    //     logNode("[dl] task=%lld complete", (long long)id);
    //     if (done) done(true);
    //     return true;
    // }

    // requestNextDlSource(t);
    return true;
}

void Node::Service::finalize_round(const REF_getter<MsgData::attachment_data> &att, const REF_getter<MsgData::ValidateBlockCERT> &ba)
{
    MUTEX_INSPECTOR;
    // logNode("Node::Service::finalize_round @34");
    auto mf = getMetaFull();
    
    {
        std::vector<std::string> nnn;
        for(auto& z: ba->node_validators)
        {
            nnn.push_back(z.first.container);
        }
        logNode("finalize_round: %s",iUtils->join(",",nnn).c_str());

    }

    std::map<std::string, std::string> leaves;
    {
        {
            for (auto &z : att->diffs)
                leaves[z.first] = z.second;
        }
    }

    // Реплей: replaceLeaf всегда помечает путь грязным, поэтому одна свёртка
    // ниже пересчитает все внутренние узлы по этим путям.
    {
        Rollback roll;
        for (auto &id : att->deletes)
        {
            removeTreeChildByDbId(id, &roll, ba->blockInfo->heart_beat->block_timestamp);
            bool have = false;
            for (auto &x : local_deletes)
                if (x == id)
                {
                    have = true;
                    break;
                }
            if (!have)
                local_deletes.push_back(id);
        }
        for (auto &z : leaves)
        {
            THASH_id h;
            h.container = z.first;
            if (h.container.size() != 32)
                throw CommonError("finalize_round: bad leaf key size=%zu", z.first.size());
            cells::replaceLeaf(root.get(), db_state.get(), h, &roll, z.second, true);
        }
    }
    // Одна свёртка на блок: в дамп попадут листья, пересчитанные внутренние узлы и корень.
    _db_to_save fin;
    const THASH_id rh = proceed_merkle_on_transaction_pool_hashers(root, fin);
    db_to_save_Z.add(fin);

    if (rh != ba->blockInfo->new_root_hash1)
    {
        db_to_save_Z.clear();
        throw CommonError("finalize_round: local root %s != block %s (round=%d, нужен sync)",
                          rh.str().c_str(), ba->blockInfo->new_root_hash1.str().c_str(), round);
    }

    commitFinalBlock(ba, att);
}

void print_exception(JSIContext *ctx);

std::optional<std::string> Node::Service::execute_tx_commands(b_params &b, t_params &t,
                                                              yyjson_val *j_tx, std::set<REF_getter<data_base>> *deleted_granules)
{
    MUTEX_INSPECTOR;
    if (!yyjson_is_arr(j_tx))
        return "command list must be json array";

    yyjson_arr_iter iter;
    yyjson_arr_iter_init(j_tx, &iter);

    uint32_t index = 0;
    yyjson_val *item;
    {
        MUTEX_INSPECTOR;
        if (t.gasUsed > t.gasLimitGas)
            return "gas exceeds limit";
        while ((item = yyjson_arr_iter_next(&iter)))
        {
            MUTEX_INSPECTOR;
            bool err = false;
            yyjson_val *contract = yyjson_obj_get(item, "contract");
            yyjson_val *method = yyjson_obj_get(item, "method");
            yyjson_val *params = yyjson_obj_get(item, "params");
            if (contract == NULL)
                return "'contract' field required";
            if (method == NULL)
                return "'method' field required";
            if (params == NULL)
                return "'params' field required";
            if (!yyjson_is_str(contract))
                return "'contract' must be string type";
            if (!yyjson_is_str(method))
                return "'method' must be string type";
            if (!yyjson_is_obj(params))
                return "'params' must be object type";
            std::string contract_str = yyjson_get_str(contract);
            std::string method_str = yyjson_get_str(method);

            if (contract_str == "root")
            {
                MUTEX_INSPECTOR;
                // logNode("execute_tx_commands: contract=root method=%s", method_str.c_str());
                std::optional<std::string> err;
                auto meth = method_str;
                if (meth == "mint")
                    err = execute_mint(params, b, t, index);
                else if (meth == "transfer")
                    err = execute_transfer(params, b, t, index);
                else if (meth == "node_create")
                    err = execute_node_create(params, b, t, index);
                else if (meth == "node_update")
                    err = execute_node_update(params, b, t, index);
                else if (meth == "node_stake")
                    err = execute_node_stake(params, b, t, index);
                else if (meth == "node_unstake")
                    err = execute_unstake_node(params, b, t, index);
                else if (meth == "node_enable")
                    err = execute_node_enable(params, b, t, index);
                else if (meth == "node_disable")
                    err = execute_node_disable(params, b, t, index);
                else if (meth == "contract_deploy")
                    err = execute_contract_deploy(params, b, t, index);
                else if (meth == "contract_update")
                    err = execute_contract_update(params, b, t, index);
                else if (meth == "vote")
                    err = execute_vote(params, b, t, index);
                else if (meth == "gc")
                    err = execute_gc(params, b, t, index, db_to_save_Z);
                else if (meth == "compact")
                    err = execute_compact(params, b, t, index);
                else if (meth == "create_address")
                    err = execute_create_address(params, b, t, index);
                else if (meth == "add_address_key")
                    err = execute_add_address_key(params, b, t, index);
                else if (meth == "remove_address_key")
                    err = execute_remove_address_key(params, b, t, index);
                else
                    return "unhandled method '" + method_str + "' for root contract";
                if (err)
                    logNode("err: %s", err->c_str());
                if (err)
                    return err;
            }
            else
            {
                MUTEX_INSPECTOR;
                // JSI-контракт (gym.js и т.п.)
                CONTRACT_id c;
                c.container = contract_str;
                auto cc = contractHost->get_contract(root.get(), c);
                if (!cc.valid())
                    return "contract not found: " + contract_str;

                // params yyjson -> бинарь (тот же формат, что granule_pack)
                std::string params_packed;
                try
                {
                    params_packed = pak::pack_yyjson(params, MAX_PACK_DEPTH);
                }
                catch (const std::exception &e)
                {
                    return std::string("params pack error: ") + e.what();
                }

                CallStack call_stack;

                // внешний CallContext — чтобы call_method докладывал emits в него (parent->emits)
                TxContext ext_ctx(TIME_mks{});
                ext_ctx.contract = cc.get();
                ext_ctx.host = contractHost.get();
                ext_ctx.call_stack = &call_stack;
                ext_ctx.value_ptr = &t.value; // текущий value (нода)
                ext_ctx.deleted_granules = deleted_granules;
                void *prev_ctx = JSI_GetContextOpaque(cc->ctx);
                JSI_SetContextOpaque(cc->ctx, &ext_ctx);

                NodeMsgSource src(&t);
                CONTRACT_id caller;
                // результат метода верхнего уровня не нужен (nullptr)
                bool ok = cc->call_method(root.get(), method_str, params_packed, nullptr, &src,
                                          &call_stack, contractHost.get(), t.roll, caller, &b.fees, deleted_granules, b.hb->block_timestamp);

                JSI_SetContextOpaque(cc->ctx, prev_ctx);

                if (!ok)
                {
                    std::string emsg;
                    JSIValue exc = JSI_GetException(cc->ctx);
                    if (!JSI_IsUndefined(exc))
                    {
                        const char *s = JSI_ToCString(cc->ctx, exc);
                        if (s)
                        {
                            emsg = s;
                            JSI_FreeCString(cc->ctx, s);
                        }
                        JSI_FreeValue(cc->ctx, exc);
                    }
                    return "contract call failed: " + contract_str + "." + method_str + (emsg.empty() ? "" : ": " + emsg);
                }
                for (auto &ev : ext_ctx.emits)
                {
                    DBG(logNode("  emit: %s = %s", ev.name.c_str(), ev.value.c_str()));
                }

                // эмиты текущей команды → b.emit_command(tx_id, seqId=index, name, value_json)
                for (auto &ev : ext_ctx.emits)
                {
                    b.emit_cmd(t.tx_id, (int)index, ev.name, ev.value);
                }
            }
            ++index;
        }
    }
    return std::nullopt;
}
std::optional<std::string> token_2_gas(int64_t tokens, int64_t priority,
                                       int64_t gas_per_token_base, int64_t &result)
{
    if (priority < 0 || priority > 99)
        return "priority must be 0..99";
    if (tokens < 0)
        return "tokens must be >= 0";
    if (gas_per_token_base <= 0)
        return "gas_per_token must be > 0";

    int64_t gas_per_token = gas_per_token_base * (100 - priority) / 100; // base=1000 → 1000..10
    if (gas_per_token <= 0)
        return "gas_per_token <= 0";

    __int128 gasLimit_gas = (__int128)tokens * gas_per_token;
    if (gasLimit_gas > INT64_MAX)
        return "gasLimit overflow";
    result = (int64_t)gasLimit_gas;
    return std::nullopt;
}

std::optional<std::string> gas_2_token(int64_t gasUsed, int64_t priority,
                                       int64_t gas_per_token_base, int64_t &result)
{
    if (priority < 0 || priority > 99)
        return "priority must be 0..99";
    if (gasUsed < 0)
        return "gasUsed must be >= 0";
    if (gas_per_token_base <= 0)
        return "gas_per_token must be > 0";

    int64_t gas_per_token = gas_per_token_base * (100 - priority) / 100; // base=1000 → 1000..10
    if (gas_per_token <= 0)
        return "gas_per_token <= 0";

    // округление вверх: ceil(gasUsed / gas_per_token); минимум 1 токен (анти-спам)
    int64_t tokens = (gasUsed + gas_per_token - 1) / gas_per_token;
    if (tokens < 1)
        tokens = 1;

    result = tokens;
    return std::nullopt;
}
std::optional<std::string> Node::Service::execute_transaction(const THASH_id &tx_id, b_params &b, const ADDRESS_id &senderAddress,
                                                              const REF_getter<MsgData::TX> &tx, int64_t epoch)
{
    MUTEX_INSPECTOR;
    Rollback roll;
    std::set<REF_getter<data_base>> deleted_granules;
    // ▼▼▼ INSERT: bc_state tx_count++ (TX попала в блок; NULL — не rollback)
    {
        // OrCreate: ячейка попадает в children_ptrs дерева, иначе мутация
        // остаётся на детачнутой копии и calc_tree_hash её не сохранит.
        auto st = cells::getStateNoCreate(root.get(), db_state.get(), &roll, b.hb->block_timestamp);
        if (!st.valid())
            throw CommonError("if (!st.valid()) ");
        st->tx_count++;
        DBG(logNode("tx_count %lld", st->tx_count);)
    }
    // ▲▲▲
    int64_t gasLimitTokens = 0, priority = 0, value = 0;
    yyjson_val *jroot = yyjson_doc_get_root(tx->doc);
    yyjson_val *j_tx = yyjson_obj_get(jroot, "tx");
    // tx без списка команд — ошибка tx, а не падение блока
    std::optional<std::string> err;
    if (!j_tx)
        err = "param 'tx' must be specified";
    if (!err)
        err = yy_get_int64_t(jroot, "value", value, 0, INT64_MAX);
    if (!err)
        err = yy_get_int64_t(jroot, "gasLimit", gasLimitTokens, 0, INT64_MAX); // в токенах
    if (!err)
        err = yy_get_int64_t(jroot, "priority", priority, 0, 99);
    if (err)
    {
        b.emit_tx_cmd(tx_id, "error", EmitObj().s("error", *err).pack());
        return err;
    }

    auto v = cells::getValuesNoCreateConst(root.get(), db_state.get());
    int64_t gas_per_token_base = b.fees.gas_per_token;

    int64_t gasLimit_gas = 0;
    if (auto e = token_2_gas(gasLimitTokens, priority, gas_per_token_base, gasLimit_gas))
    {
        // b.emit_tx(tx_id, "error", R"({"error":"%s"})", e->c_str());
        return e;
    }

    t_params t(db_state);
    t.senderAddress = senderAddress;
    t.tx = tx;
    t.epoch = epoch;
    t.tx_id = tx_id;
    t.roll = &roll;
    t.value = value;
    t.gasLimitGas = gasLimit_gas;
    t.deleted_granules = &deleted_granules;
    t.b = &b;
    {
        int64_t n = 0;
        if (!tx->getNonce(n))
            t.nonce = (int64_t)n;
    }
    {
        yyjson_val *cid = yyjson_obj_get(jroot, "chainId");
        if (cid && yyjson_is_num(cid))
            t.chain_id = (int64_t)yyjson_get_sint(cid);
        else if (cid && yyjson_is_str(cid))
            t.chain_id = (int64_t)std::atoll(yyjson_get_str(cid));
    }
    t.tx_index = 0; // TBD

    auto uu = cells::getAddressStateNoCreate(root.get(), db_state.get(), senderAddress, t.roll, b.hb->block_timestamp);
    if (!uu.valid())
        throw CommonError("if(!uu.valid())");

    i128 bal0 = i128(0);
    {

        bal0 = uu->balance;
        // i128: сумма двух int64 из tx не должна переполняться
        if (uu->balance < i128(gasLimitTokens) + value)
        {
            // b.emit_tx(tx_id, "error", R"({"error":"not enough funds to reserve gasLimit+value"})");
            return "not enough funds to reserve gasLimit+value";
        }
    }

    root->calc_tree_hash(db_to_save_Z);

    // helper: списать газ (в токенах) с баланса и вернуть ошибку (если priority/gas невалидны)
    auto charge_gas = [&](int64_t gas_charged, int64_t &spent) -> std::optional<std::string>
    {
        if (auto e = gas_2_token(gas_charged, priority, gas_per_token_base, spent))
            return e;

        uu->balance -= spent;
        b.node_rewards += spent;
        return std::nullopt;
    };

    // helper: rollback + emit error + списать газ + лог; возвращает сообщение
    auto fail = [&](const std::string &msg, int64_t gas_charged) -> std::optional<std::string>
    {
        t.gasUsed += t.roll->size() * b.fees.gas_per_byte;
        t.rollback();
        // uu указывал на data_base до отката; rollback (unpack_mx) заменил объект,
        // поэтому перечитываем сендера ЗАНОВО — иначе газ спишется в отвязанный объект.
        uu = cells::getAddressStateNoCreate(root.get(), db_state.get(), senderAddress, t.roll, b.hb->block_timestamp);
        // b.emit_tx(t.tx_id, "error", R"({"error":"%s"})", msg.c_str());
        int64_t spent = 0;
        if (auto e = charge_gas(gas_charged, spent))
            return e;
        i128 bal1 = i128(0);
        {
            bal1 = uu->balance;
        }
        DBG(logNode("[t] tx=%s value=%lld gasLimitTokens=%lld priority=%lld gasLimit_gas=%lld gpt=%lld "
                    "gasUsed=%lld rollback=%d total=%lld spentTokens=%lld value_spent=0 bal %lld->%lld status=err msg=\"%s\"",
                    base16::encode(tx_id.container).c_str(),
                    (long long)value, (long long)gasLimitTokens, (long long)priority,
                    (long long)gasLimit_gas,
                    (long long)(gas_per_token_base * (100 - priority) / 100),
                    (long long)t.gasUsed, (int)t.roll->size(), (long long)t.gasUsed,
                    (long long)spent,
                    bal0.toInt64(), bal1.toInt64(), msg.c_str()));
        return msg;
    };
    // std::set<REF_getter<data_base>> deteled_granules;
    try
    {
        err = execute_tx_commands(b, t, j_tx, &deleted_granules);
    }
    catch (const std::bad_alloc &)
    {
        throw;
    } // нехватка ресурсов — не ошибка tx
    // CommonError — нарушен инвариант ноды (например, порча локального состояния):
    // не ошибка tx. Блок падает на этой ноде, как и раньше, и она уходит в sync —
    // иначе ноды с разным состоянием дали бы tx разный результат.
    catch (const CommonError &)
    {
        throw;
    }
    catch (const std::exception &e)
    {
        // @#887 исключение библиотеки на входе tx не валит блок (триаж P0 #2): tx фейлится
        // с откатом и газом, блок идёт дальше. Срабатывание = дыра в валидации: закрыть проверкой.
        logErr2("@#887 execute_transaction: exception in tx %s: %s",
                base16::encode(tx_id.container).c_str(), e.what());
        return fail("internal error", t.gasUsed);
    }
    if (err)
        return fail(*err, t.gasUsed);

    if (t.value < 0)
        return fail("value exceeds limit", t.gasUsed);

    if (t.gasUsed > gasLimit_gas)
        return fail("gas exceeds limit", gasLimit_gas);

    _db_to_save db_dump;
    for (auto &z : deleted_granules)
    {
        deleteGranule(z.get(), &roll, db_dump, t.b->hb->block_timestamp);
    }
    root->calc_tree_hash(db_dump);
    // t.gasUsed += db_dump.size();
    t.gasUsed += db_dump.size_leaves() * b.fees.gas_per_byte;
    if (t.gasUsed > gasLimit_gas)
        return fail("gas exceeds limit", gasLimit_gas);

    int64_t spent = 0;
    if (auto e = charge_gas(t.gasUsed, spent))
        return e;

    {

        uu->balance -= value - t.value;
    }
    i128 bal1 = i128(0);
    {
        bal1 = uu->balance;
    }

    root->calc_tree_hash(db_dump);
    if (getenv("MTJS_TREE_DUMP"))
    {
        for (auto &z : db_dump.cells)
            logNode("[TRACE tx-diff] tx=%s id=%s h=%s",
                    base16::encode(tx_id.container).substr(0, 12).c_str(),
                    base16::encode(z.first).substr(0, 16).c_str(),
                    base16::encode(blake2b_hash(z.second).container).substr(0, 16).c_str());
    }
    db_to_save_Z.add(db_dump);
    DBG(logNode("[t] tx=%s value=%lld gasLimitTokens=%lld priority=%lld gasLimit_gas=%lld gpt=%lld "
                "gasUsed=%lld db_dump=%d total=%lld spentTokens=%lld value_spent=%lld bal %lld->%lld status=ok",
                base16::encode(tx_id.container).c_str(),
                (long long)value, (long long)gasLimitTokens, (long long)priority,
                (long long)gasLimit_gas,
                (long long)(gas_per_token_base * (100 - priority) / 100),
                (long long)(t.gasUsed - db_dump.size()), (int)db_dump.size(), (long long)t.gasUsed,
                (long long)spent, (long long)(value - t.value),
                bal0.toInt64(), bal1.toInt64()));
    return std::nullopt;
}

inline uint64_t read_uint64(const uint8_t *data)
{
    return (static_cast<uint64_t>(data[0]) << 56) |
           (static_cast<uint64_t>(data[1]) << 48) |
           (static_cast<uint64_t>(data[2]) << 40) |
           (static_cast<uint64_t>(data[3]) << 32) |
           (static_cast<uint64_t>(data[4]) << 24) |
           (static_cast<uint64_t>(data[5]) << 16) |
           (static_cast<uint64_t>(data[6]) << 8) |
           (static_cast<uint64_t>(data[7]));
}
// void Node::Service::sync_watchdog_arm()
// {
//     sendEvent(ServiceEnum::Timer, new timerEvent::ResetAlarm(timers::ALARM_SYNC_WATCHDOG,NULL,NULL,SYNC_WATCHDOG_SEC,this));
// }
// void Node::Service::sync_watchdog_stop()
// {
// sendEvent(ServiceEnum::Timer, new timerEvent::StopAlarm(timers::ALARM_SYNC_WATCHDOG,NULL,this));
// }
REF_getter<BlockMetaFull> Node::Service::getMetaFull(const THASH_id &meta_root_hash)
{
    MUTEX_INSPECTOR;

    int round = 0;
    TIME_mks prev_time = prev_block.valid() ? prev_block->blockInfo->heart_beat->block_timestamp : TIME_mks{};
    round = (iUtils->getNow() - prev_time).v / ROUND_DURATION;
    // if(prev_block.valid())
    // {
    //     round=(iUtils->getNow() - prev_block->blockInfo->heart_beat->block_timestamp).v / ROUND_DURATION;
    // }
    // else
    //     round=(iUtils->getNow() - TIME_mks{}).v / ROUND_DURATION;

    // int round=hb->round;
    // корень, на котором построен блок (meta_root_hash) может отличаться от
    // нашего текущего — иначе мету для проверяемого блока не собрать.
    auto b = meta_root_hash.container.empty() ? prev_root_hash_Z() : meta_root_hash;
    // auto round=ti_ / HB_TIME_WINDOW;
    auto it = block_meta.find(b);
    if (it != block_meta.end())
    {
        auto i2 = it->second.find(round);
        if (i2 != it->second.end())
            return i2->second;
        // return it->second;
    }

    REF_getter<BlockMetaFull> m = new BlockMetaFull();
    block_meta[b][round] = m;
    m->round = round;
    m->round_start = TIME_mks{prev_time.v + round * ROUND_DURATION};
    // ? TIME_mks{prev_block->blockInfo->heart_beat->block_timestamp.v + (int64_t)round * ROUND_DURATION}
    // : iUtils->getNow();
    // auto an=cells::getAllNodes(root.get(),db_state.get());
    auto aan = cells::getNodeListNoCreateConst(root.get(), db_state.get());
    if (!aan.valid())
        throw CommonError("if(!aan.valid())");
    int live_nodes = 0;
    std::map<NODE_id, REF_getter<const bc_node>> nnn;
    for (auto &z : aan->list)
    {
        auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), z);
        if (!n.valid())
            throw CommonError("if(!n.valid())");
        nnn[z] = n;
        m->bls_pks[z] = n->get_bls_pk();
        m->ips[z] = n->get_ip();
    }

    auto v = cells::getValuesNoCreateConst(root.get(), db_state.get());
    if (!v.valid())
        throw CommonError("if(!v.valid())");
    ;

    auto validators_percent = v->getValue("validator_count_percent");
    auto minstake = v->getValue("validator_min_stake");

    // Валидаторами (и лидерами) могут быть только активные ноды со стейком >= minstake.
    // Активность = подпись диффа в пределах TTL (last_seen не протух).
    // живость — по last_update (timestamp): 0 = sentinel «ещё не пинговал» → включаем;
    // иначе сравниваем отставание с TTL (детерминированно по block_timestamp прошлого блока).
    // const TTL_mks NODE_TTL = TTL_mks{60 * 1000000};   // 60с
    // TIME_mks now_ts = prev_block.valid()
    //     ? prev_block->blockInfo->heart_beat->block_timestamp : TIME_mks{};
    for (auto &x : nnn)
        if (x.second->isEnabled() && x.second->get_full_stake() > 0 && x.second->get_full_stake() >= minstake)
            live_nodes++;

    size_t validator_count = (live_nodes * validators_percent) / 100;

    std::map<int64_t, std::map<NODE_id, REF_getter<const bc_node>>> result;

    for (auto &x : nnn)
    {
        if (!x.second->isEnabled())
            continue;
        // Нода без стейка — не валидатор: не должна попадать в ротацию лидера,
        // иначе созданная через node_create «фантомная» нода даёт мёртвые слоты.
        if (x.second->get_full_stake() <= 0)
            continue;
        if (x.second->get_full_stake() < minstake)
            continue;
        m->all_nodes_enabled.push_back(x.first);
        m->prev_stakes[x.second->getName()] = x.second->get_full_stake();
        std::string seed = x.first.container;
        if (prev_block.valid())
        {
            seed += prev_block->blockInfo->heart_beat->prev_root_hash_1.container;
        }
        // else logNode("!if(prev_block.valid())");
        // seed+=std::to_string(round);
        auto h = blake2b_hash(seed);
        if (h.container.size() != 32)
            throw CommonError("if(h.container.size()!=32)");
        auto w = read_uint64((uint8_t *)h.container.data());
        auto fs = x.second->get_full_stake();
        if (fs.v)
            w /= fs.v;
        result[w].insert_or_assign(x.first, x.second);
    }
    for (auto &x : result)
    {
        for (auto &z : x.second)
        {
            m->position_of_node[z.second->getName()] = m->vne.size();
            m->vne.push_back(z.second->getElement());
            m->vne_map[z.second->getName()] = z.second->getElement();
        }
    }
    {
        DBG(logErr2("m->tree_all_nodes building from vne size %d", m->vne.size()));
        m->tree_all_nodes = buildTree(m->vne);
    }

    if (m->vne.empty())
        throw CommonError("vne is empty");
    if (validator_count > m->vne.size())
        validator_count = m->vne.size(); // не выходим за пределы vne
    std::vector<NodeElement> vne_committe;

    // Попытка 1: строгий фильтр (уже пинговал && stake >= minstake)
    for (size_t i = 0; vne_committe.size() < validator_count && i < m->vne.size(); i++)
    {
        auto n = cells::getNodeNoCreateConst(root.get(), db_state.get(), m->vne[i].name);
        if (!n.valid())
            continue;
        if (m->vne[i].stake_A >= minstake)
        {
            auto n = m->vne[i].name;
            vne_committe.push_back(m->vne[i]);
            m->committe_members.insert(n);
        }
    }

    // Попытка 2: без answered (только stake) — если строгий не набрался
    if (vne_committe.size() < validator_count)
    {
        // logNode("getMetaFull: strict filter gave %zu < %zu, relax answered",
        // vne_committe.size(), (size_t)validator_count);
        for (size_t i = 0; vne_committe.size() < validator_count && i < m->vne.size(); i++)
        {
            if (m->committe_members.count(m->vne[i].name))
                continue; // уже в комитете
            if (m->vne[i].stake_A >= minstake)
            {
                auto n = m->vne[i].name;
                vne_committe.push_back(m->vne[i]);
                m->committe_members.insert(n);
            }
        }
    }
    // Не-комитет: enabled-ноды, не попавшие в комитет. Нужен для проверки
    // подписей субблоков (accepted_by_noncommitte) и кворума по full_stake_all.
    m->noncommitte_members.clear();
    for (auto &n : m->all_nodes_enabled)
    {
        if (!m->committe_members.count(n))
            m->noncommitte_members.insert(n);
    }
    if (vne_committe.empty())
    {
        throw CommonError("if (vne_committe.empty())");
        return nullptr;
    }
    m->leader_ip = vne_committe[0].ip;

    {
        m->tree_committe = buildTree(vne_committe);
    }
    m->committee_vne = vne_committe;

    m->full_stake_all = m->fullStakeAll();
    m->full_stake_committe = m->fullStakeCommitte();

    return m;
}

void Node::Service::logNode(const char *fmt, ...)
{

    int64_t ep = epoch_current();
    {
        va_list ap;
        va_start(ap, fmt);
        fprintf(stdout, "%lf [Node] [%s] [%s] [%lld] ", double(iUtils->getNow().v) / 1000000., this_node_name.container.c_str(), prev_root_hash_Z().str().c_str(), (long long)ep);
        vfprintf(stdout, fmt, ap);
        fprintf(stdout, "\n");
        va_end(ap);
    }
    if (0)
    {
        va_list ap;
        va_start(ap, fmt);
        std::string pn = this_node_name.container + ".log";
        FILE *f = fopen(pn.c_str(), "a");
        if (f)
        {
            fprintf(f, "%lf [Node] [%s] [%s] [%lld] ", double(iUtils->getNow().v) / 1000000., this_node_name.container.c_str(), prev_root_hash_Z().str().c_str(), (long long)ep);
            vfprintf(f, fmt, ap);
            fprintf(f, "\n");
            fclose(f);
        }
        va_end(ap);

        // fclose(f);
    }
}
