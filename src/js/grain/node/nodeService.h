#pragma once

/// Типизированный доступ к кешу сообщений:
///   auto off = DC_GET(PushOfferREQ, hash);
/// Имя типа совпадает с msgid, dynamic_cast не используется.
#define DC_GET(TYPE, HASH) data_cache_get_as<MsgData::TYPE>((HASH), msgid::TYPE)

#include "hour_cache.h"
#include <atomic>
#include <mutex>
#include <functional>
#include "broadcaster.h"
#include "QUORUM.h"
// #include "signedBuffer.h"
#include "listenerBuffered1Thread.h"
#include <map>
#include "Events/System/Run/startServiceEvent.h"
#include "Events/Tools/telnetEvent.h"
#include "Events/Tools/webHandlerEvent.h"
#include "Events/System/Net/httpEvent.h"
#include "Events/System/timerEvent.h"
#include "Events/System/Net/httpEvent.h"
#include "Event/bcEvent.h"
#include "THASH_id.h"
#include "NODE_id.h"
#include "db_to_save.h"
#include "blst_cp.h"

#include "md/md_ValidateBlockCERT.h"

#include "md/md_ValidateBlockRSP.h"
#include "md/md_PushOffer.h"
#include "md/md_TxCollection.h"
#include "md/md_GetTxREQ.h"
#include "md/md_GetTxRSP.h"
#include "md/md_ValidateBlockCERT.h"
#include "md/md_BlockDiffValidateREQ.h"
#include "md/md_UnlockRoundREQ.h"
#include "md/md_BlockStatusREQ.h"
#include "md/md_BlockStart.h"
#include "md/md_Abort.h"
#include "md/md_GetRound.h"
#include "md/md_RoundJournal.h"

#include "blockMeta.h"


#include "t_params.h"
#include "ContractHost.h"
#include "cells.h"

std::set<NODE_id> getValidators(TIME_mks block_timestamp, IDatabase* db);

// #define HB_TIME_WINDOW 2
#define HB_SEND_TIMEOUT 4
#define HB_VERIFY_TIMEOUT 5
#define HB_LOCK_TIMEOUT_SEC 10.0
#define SLOT_MKS 3000000

/// Мёртвая зона в конце слота (100 мс): лидера в ней нет.
/// Нужна, чтобы на правой границе слота ноды с рассинхроном часов
/// не считали лидером разных участников и не устраивали гонку.
#define NO_LEADER_FRAME_MKS 100000

/// Idle-таймаут синка: если за это время не было ни одного акта активности
/// (запрос или пачка гранул) — синк прибивается, root поднимается из БД.
#define SYNC_WATCHDOG_SEC 5.0

/// Раунд/статус не чаще раза в секунду от прошлого блока: иначе пустые блоки
/// сыплются непрерывно (каждый блок сбрасывает лидера).
#define STATUS_INTERVAL_MKS 1000000
/// tx-аларм: пул пуст — ждём больше, но меньше интервала статуса.
#define TX_EMPTY_TIMEOUT_MKS 400000
/// tx-аларм: пришла tx — короткое окно «дожать» поток.
#define TX_SHORT_TIMEOUT_MKS 20000
/// Страховка sent, если блок не случился (до конца блока sent снимается и так).
#define TX_SENT_TTL_SEC 2.0
/// Лимит tx в блоке.
#define MAX_TXS_PER_BLOCK 200
/// Таймаут задачи async_dl (получение данных по хешам) и TTL кеша данных.
#define DL_TASK_TIMEOUT_SEC 3.0
#define DATA_CACHE_TTL_SEC 60

namespace Node
{
    enum Mode { Full = 0, Lite = 1 };

    /// Результат subblock_process: три исхода, чтобы вызывающий не догадывался.
    enum subblock_rc
    {
        SUB_WAIT  = 0,   // субблок не устоялся — ждём следующий статус
        SUB_NEXT  = 1,   // устоялся, можно идти к следующему субблоку
        SUB_FINAL = 2,   // цепочка закрыта (last) и консенсус есть — финалим
    };

    enum timers
    {
        TIMER_PERIODIC_CLOCK = 0 ,
        ALARM_do_request_for_tx  = 2,
        ALARM_SYNC_WATCHDOG,
        TIMER_REPORT_MEM,
        TIMER_STALE_CLEANUP,
        // TIMER_BLOCK_STATUS,   // периодическая рассылка статуса лидером (200 мс)
        // TIMER_BLOCK_EXPIRED,
        ALARM_DL_TIMEOUT,   // шаг 3: повтор сбора сертификата 2/3
        TIMER_BLOCK_START,
        ALARM_BLOCK_START_END,
        ALARM_TX_DEBOUNCE,
        ALARM_VALIDATE_BLOCK_END,
        ALARM_SYNC_REQUIRED,   // дебаунс на получение head-сертов
        ALARM_HB_LOCK,         // таймаут активного hb_lock

    };
    class Service:
        public UnknownBase,
        public ListenerBuffered1Thread,
        public Broadcaster
    {
        bool on_startService(const systemEvent::startService*);
        bool on_timer(const timerEvent::TickTimer*);
        bool on_alarm(const timerEvent::TickAlarm*);
        bool handleEvent(const REF_getter<Event::Base>& e);



        Service(const SERVICE_id&, const std::string& nm, IInstance *ins, Mode mode);
        ~Service();


        bool on_CommandEntered(const telnetEvent::CommandEntered*);

    public:
        void deinit()
        {
            ListenerBuffered1Thread::deinit();
        }

        static UnknownBase* constructFull(const SERVICE_id& id, const std::string& nm, IInstance* obj) {
            return new Service(id, nm, obj, Full);
        }
        static UnknownBase* constructLite(const SERVICE_id& id, const std::string& nm, IInstance* obj) {
            return new Service(id, nm, obj, Lite);
        }

        bool on_RequestIncoming(const webHandlerEvent::RequestIncoming* e);
        bool AddTxREQ(const bcEvent::AddTxREQ *e);
        std::optional<std::string> check_tx_admission(const REF_getter<MsgData::TX>& tx,
                                                      ADDRESS_id* sender_out = nullptr, uint64_t* key_id_out = nullptr);
        bool ClientMsg(const bcEvent::ClientMsg *e);

        bool RequestIncoming(const httpEvent::RequestIncoming* e);
        // Можем ли мы валидировать состояние на базе из hb: читаем корневую
        // гранулу "" и сравниваем хеш её буфера с hb->prev_root_hash_1.
        bool can_validate(const REF_getter<MsgData::HeartBeatREQ>& hb);
        bool on_GetHashedDataREQ(const bcEvent::GetHashedDataREQ* e);
        bool on_GetHashedDataRSP(const bcEvent::GetHashedDataRSP* e);
        // env — конверт NodeMsgREQ со стек-кадром вызывающего: нужен для улики
        // (подпись лидера над payload), голый указатель, живёт весь вызов


        bool GetTxREQ(const MsgData::GetTxREQ* r, const NODE_id & src_node, const route_t& route);
        bool GetTxRSP(const MsgData::GetTxRSP* r, const NODE_id & src_node, const route_t& route);
        bool PushOfferREQ(const MsgData::PushOfferREQ* r, const NODE_id & src_node, const route_t& route);
        bool TxCollectionREQ(const MsgData::TxCollection* r, const NODE_id & src_node, const route_t& route);
        bool ValidateBlockCERT(const MsgData::ValidateBlockCERT* r, const NODE_id & src_node, const route_t& route);
        bool ValidateBlockRSP(const MsgData::ValidateBlockRSP* r, const NODE_id & src_node, const route_t& route);

        bool AbortOffer(const MsgData::AbortOffer* r, const NODE_id & src_node, const route_t& route);
        bool AbortTargetRSP(const MsgData::AbortTargetRSP* r, const NODE_id & src_node, const route_t& route);
        bool AbortTargetCERT(const MsgData::AbortTargetCERT* r, const NODE_id & src_node, const route_t& route);

        bool BlockDiffValidateREQ(const MsgData::BlockDiffValidateREQ* r, const NODE_id & src_node, const route_t& route);


        bool BlockStartREQ(const MsgData::BlockStartREQ* r, const NODE_id & src_node, const route_t& route);
        bool BlockStartRSP(const MsgData::BlockStartRSP* r, const NODE_id & src_node, const route_t& route);

        bool NodeMsgREQ(const bcEvent::NodeMsgREQ* m);
        bool NodeMsgRSP(const bcEvent::NodeMsgRSP* m);

        bool syncGetGranulesRSP(const bcEvent::syncGetGranulesRSP* m);
        bool syncGetGranulesREQ(const bcEvent::syncGetGranulesREQ*e);

        // void mark_activity(const std::set<NODE_id>& alive_set, Rollback* roll, TIME_mks block_timestamp);

        void broadcast_MsgEvent_via_broadcaster(const REF_getter<MsgData::Base>& p,  const TreeNode &tree);
        void send_NodeMsg_direct(const REF_getter<MsgData::Base>& p, const std::string& ip);
        void pass_NodeMsgRSP(const MsgData::Base *e,const route_t& r);

        bool BlockStartCERT(const MsgData::BlockStartCERT *r, const NODE_id &src_node, const route_t &route);

        bool verify_blockStartCERT(const REF_getter<MsgData::BlockStartCERT>& blockStartCERT);


        struct block_leader
        {
            bool quorum_block_start=false;
            // std::set<THASH_id> sent_tx;

            REF_getter<MsgData::HeartBeatREQ> hb_0=nullptr;
            REF_getter<MsgData::BlockStartCERT> blockStartCERT = nullptr;

            REF_getter<MsgData::PushOfferREQ> pushOfferREQ = nullptr;
            // Every valid offer seen for this (prev_root, epoch).  The active
            // pointer above is only the one currently being executed; the
            // journal must retain competing offers for recovery/evidence.
            std::map<THASH_id, REF_getter<MsgData::PushOfferREQ>> offers;
            bool pushOfferCERT_sent=false;
            // один оффер = одно исполнение на (prev_root, round)
            bool processed=false;
            std::map<THASH_id, REF_getter<MsgData::ValidateBlockCERT> > m_ValidateBlockCERT;
            // REF_getter<MsgData::BlockStatusREQ> block_status = nullptr;
            // std::map<THASH_id, REF_getter<bcEvent::NodeMsgREQ>> statuses__Y;

            /// client
            bool blockStart_replied=false;
            bool pushOffer_replied=false;
            bool diff_applied = false;
            THASH_id diff_applied_hash;
            // Periodic stage rebroadcasts: PushOffer before committee
            // quorum, BlockCERT after it.  These are local timers; the payload
            // is the already-signed object.
            TIME_mks last_offer_broadcast;
            TIME_mks last_cert_broadcast;
            TIME_mks last_vote_broadcast;
            THASH_id last_cert_broadcast_hash;
            // A valid committee-quorum certificate received from a peer.  It
            // is an intermediate proof (not finality) and must be repeated so
            // nodes that missed the offer can apply the certified diff, vote,
            // and later accept the full certificate.
            REF_getter<MsgData::ValidateBlockCERT> stage_cert;
            
        };
        _db_to_save db_to_save_Z;

        void TIMER_BLOCK_START();
        void ALARM_BLOCK_START_END();
        void ALARM_TX_DEBOUNCE();
        bool tx_quorum_reached(const THASH_id& hb_hash);
        bool byzantine_env(const char* name) const;
        bool RoundJournalREQ(const MsgData::RoundJournal* r, const NODE_id &src_node, const route_t& route);
        REF_getter<MsgData::RoundJournal> make_round_journal();
        void persist_round_journal(bool force=false);
        void load_round_journal();
        void clear_round_journal();
        void refresh_round_pins(const REF_getter<MsgData::RoundJournal>& j);
        void promote_round_cache_pins();

        // ── v2 abort by complete no-quorum proof ────────────────────────────
        struct abort_state_t
        {
            REF_getter<MsgData::AbortTarget> target;
            REF_getter<MsgData::AbortEvidence> evidence;
            std::map<NODE_id,uint32_t> nodes;
            std::map<NODE_id, REF_getter<MsgData::AbortTargetRSP>> rsps;
            blst_cpp::AggregateSignature agg_sig;
            bool cert_sent=false;
        };
        std::map<THASH_id, abort_state_t> abort_states;
        std::set<THASH_id> abort_offers_sent;
        std::map<int64_t, THASH_id> signed_abort_targets;
        // Own block votes by epoch.  This is the first, in-memory part of the
        // durable vote journal; it prevents signing a second blockInfo even if
        // l_blocks is cleared by a late commit.
        std::map<int64_t, THASH_id> my_block_votes;
        std::set<int64_t> byzantine_double_signed;
        bool has_current_block_votes();
        bool block_vote_begin(int64_t epoch, const REF_getter<MsgData::BlockInfo>& bi);
        bool abort_target_begin(int64_t epoch, const REF_getter<MsgData::AbortTarget>& target);
        // Signed offers for a future base/epoch: keep them and process once
        // the local state catches up (otherwise a fast leader block1 offer
        // would be lost by a node still committing block0).
        std::map<THASH_id, REF_getter<MsgData::PushOfferREQ>> pending_offers;
        void process_pending_offers();
        // Select the single execution offer for the current height.  A
        // conflicting offer is retained in bt.offers as evidence but never
        // becomes the active execution candidate.
        bool activate_offer_for_execution(const REF_getter<MsgData::PushOfferREQ>& offer);
        REF_getter<MsgData::AbortTarget> make_abort_target();
        bool verify_abort_evidence(const REF_getter<MsgData::AbortEvidence>& ev,
                                   const REF_getter<MsgData::AbortTarget>& target,
                                   BlockMetaFull* mf);
        bool verify_abort_cert(const REF_getter<MsgData::AbortTargetCERT>& cert,
                               BlockMetaFull* mf);
        bool verify_abort_block_cert(const REF_getter<MsgData::ValidateBlockCERT>& lc,
                                     BlockMetaFull* mf);
        REF_getter<MsgData::ValidateBlockCERT> make_abort_block_cert(
                const REF_getter<MsgData::AbortTargetCERT>& cert);
        void maybe_create_abort_offer();
        bool sign_abort_target(const REF_getter<MsgData::AbortOffer>& offer);
        void commit_abort_target(const REF_getter<MsgData::AbortTargetCERT>& cert);
        bool prepare_abort_state(const REF_getter<MsgData::AbortTarget>& target);
        void send_abort_target_rsp(const REF_getter<MsgData::AbortOffer>& offer);
        void ALARM_HB_LOCK(const timerEvent::TickAlarm* e);
        bool hb_lock_acquire(const REF_getter<MsgData::HeartBeatREQ>& hb);
        bool hb_lock_check(const REF_getter<MsgData::HeartBeatREQ>& hb);
        bool hb_lock_check_hash(const THASH_id& hash);
        void hb_lock_touch(const REF_getter<MsgData::HeartBeatREQ>& hb);
        void hb_lock_touch_hash(const THASH_id& hash);
        bool hb_lock_mark_block_voted(const REF_getter<MsgData::HeartBeatREQ>& hb);
        void hb_lock_clear(const char* why);
        REF_getter<MsgData::HeartBeatREQ> hb_lock_snapshot();
        void hb_lock_schedule(uint64_t token);
        void ALARM_VALIDATE_BLOCK_END();
        void rebroadcast_round_stage();
        void apply_certified_block(const REF_getter<MsgData::BlockInfo>& bi);
        bool round_quorum(BlockMetaFull* mf, THASH_id& winner_com, bool& quorum_com,
                          THASH_id& winner_all, bool& quorum_all);


        /// Синк идёт: гейт для всех обработчиков консенсуса.
        std::atomic<bool> sync_in_progress{false};
        // Time at which a persisted round journal was loaded at startup.
        // Abort creation waits one round so peers returning from the same
        // crash can supply missing votes; otherwise a full restart can abort
        // a round whose votes were still being exchanged.
        TIME_mks journal_loaded_at;
        // The committed head certificate is repeated so a node returning
        // from an outage can start catch-up without a GetRoundREQ fanout.
        TIME_mks last_head_cert_broadcast;
        // Local wall time of the last committed block.  Recovery probes must
        // not use block_timestamp: a long 200-tx block starts long before it
        // commits, and probing during normal execution creates a request storm.
        TIME_mks last_block_commit_time;
        // следующий запрос синка — с since=0 (полное дерево).
        // Нужен, когда слияние по дельте не сходится: у клиента не хватает
        // старых ячеек, и сервер их больше не пришлёт (фильтр > since).
        std::atomic<bool> sync_full{false};
        // дерево собирается с нуля (полный синк): старые/удалённые листья
        // не должны попасть в новое дерево.
        std::atomic<bool> sync_fresh_root{false};
        // compact_before_ts на момент старта синка. По нему на финальной пачке
        // понимаем, нужно ли применять правило компакции (порог мог приехать
        // в промежуточной пачке, и тогда локальное значение уже новое).
        TIME_mks sync_old_cutoff;
        /// Продлить/снять watchdog синка (перевзводится на каждой активности).
        // void sync_watchdog_arm();
        // void sync_watchdog_stop();

        std::map<THASH_id,block_leader> l_blocks;
        // Hashes of content-addressed bodies referenced by the active journal.
        // cleanup_stale promotes them into the current cache bucket before
        // dropping old buckets, so a stalled round never expires by wall time.
        std::set<std::string> round_pin;
        bool loading_round_journal=false;
        TIME_mks last_round_journal_write;
        // Состояние, привязанное к конкретному hb (ключ — hb_hash).
        // Сюда постепенно переносим всё из l_blocks.
        struct hb_state_t {
            bool replied_blockstart=false;   // ответили RSP на этот BlockStartREQ
            bool replied_offer=false;        // ответили PushOfferRSP на оффер этого hb
            bool executed=false;             // уже исполнили оффер этого hb
            bool head_cert_sent= false;     // послали прев блок серт перед хб
            std::set<NODE_id> tx_responded; // nodes that answered GetTxREQ (even empty)
        };
        std::map<THASH_id, hb_state_t> hb_blocks;
        // Активный HB, на который нода дала обязательство (подписала RSP/голос).
        // Новый HB не подписывается, пока hb_lock жив. Все обращения — под hb_lock_mx.
        std::mutex hb_lock_mx;
        REF_getter<MsgData::HeartBeatREQ> hb_lock;
        uint64_t hb_lock_token=0;
        bool hb_lock_block_voted=false;
        // Head-серты от других нод: по отправителю, для выбора максимальной высоты.
        std::map<NODE_id, REF_getter<MsgData::ValidateBlockCERT> > head_certs;
        // Серт-цель текущего синка: по нему фиксируем prev_block после сходимости.
        REF_getter<MsgData::ValidateBlockCERT> sync_target;
        void ALARM_SYNC_REQUIRED();
        std::map<NODE_id,std::map<int64_t,std::set<int64_t> > > filter_NodeMsgREQ;
        /// anti-replay для syncGetGranulesREQ: последний принятый current_time (mks) на узел
        std::map<NODE_id,int64_t> last_sync_req_time;
        std::map<THASH_id, REF_getter<MsgData::TX> >  transaction_pool;
        // tx, уже отданные в GetTxRSP: до конца блока не отдаём повторно.
        // Чистится при применении блока (или страховочным алармом).

        // ── кеш данных (data plane): hash -> REF<MsgData::Base> ──────────
        // Диффы, att_data, список tx: контентно-адресуемы хешами из blockInfo.
        std::map<THASH_id, std::pair<int64_t,REF_getter <MsgData::Base>> > data_cache;
        
        // задача «получить данные по хешам»; финалайз вызывается там же,
        // где пришёл последний ответ (или по таймауту).
        struct dl_task
        {
            int64_t id = 0;
            THASH_id need;
            std::string source;
            // size_t next_source = 0;
            std::function<void(bool)> done;
            int64_t deadline_mks = 0;
        };
        std::map<int64_t, dl_task> dl_tasks;
        int64_t dl_task_seq = 0;

        bool dl_test_done = false;   // тест-хук MTJS_TEST_DL_FETCH — один раз

        void data_cache_add(const THASH_id &h, const REF_getter<MsgData::Base>& p);
        REF_getter<MsgData::Base> data_cache_get(const THASH_id& h);

        /// Типизированное доставание из кеша: проверяем msgid->type и делаем
        /// static_cast вместо dynamic_cast (дешевле, и без RTTI-поиска).
        /// Возвращает пустой REF_getter, если данных нет или тип не тот.
        template<typename T>
        REF_getter<T> data_cache_get_as(const THASH_id& h, int mtype, bool disk=false)
        {
            auto d=data_cache_get(h);
            if(!d.valid())
                return REF_getter<T>();
            if(d->type!=mtype)
            {
                logNode("data_cache_get_as: type mismatch want=%d got=%d hash=%s",
                        mtype, d->type, h.str().c_str());
                return REF_getter<T>();
            }
            return REF_getter<T>(static_cast<T*>(d.get()));
        }
        /// Ключи кеша, уже лежащие на диске: удаляются в том же батче, что блок.
        std::set<std::string> data_cache_disk_keys;
        /// attachment_data из кеша по хешу; нет в кеше — ошибка логики (бросает)
        REF_getter<MsgData::attachment_data> att_from_cache(const THASH_id& h);
        /// Закинуть в кеш диффы/att_data/список tx (их getHash — ключи).
        // void cacheBlockPayloads(const REF_getter<MsgData::attachment_data>& att);
        /// Асинхронно получить данные по хешам из sources; done(true/false).
        void async_dl(const THASH_id& hashes,
                      const std::string& sources,
                      std::function<void(bool)> done);

        std::string self_ip();
        void commitFinalBlock(const REF_getter<MsgData::ValidateBlockCERT>& ba2,
                                     const REF_getter<MsgData::attachment_data>& atts);
        void finalize_round(const REF_getter<MsgData::attachment_data>& att, const REF_getter<MsgData::ValidateBlockCERT>& ba);
        void commit_block_cert_if_current(const REF_getter<MsgData::ValidateBlockCERT>& cert,
                                          const REF_getter<MsgData::attachment_data>& att);
        
        std::map<THASH_id/* block */,std::map<int, REF_getter<BlockMetaFull>> >block_meta;
                                    
        REF_getter<BlockMetaFull> getMetaFull(const THASH_id &meta_root_hash = THASH_id());

        /// Отладка догона: для ноды MTJS_SKIP_NODE игнорировать блоки
        /// до эпохи MTJS_SKIP_BLOCKS включительно. По умолчанию 0 (выключено).
        int64_t catchup_skip_until();

        /// Проверка чужого серта блока по СВОЕМУ состоянию: подписи всех
        /// подписантов + кворум по стейкам, которые нода знает.
        bool verify_block_cert(const REF_getter<MsgData::ValidateBlockCERT>& c, BlockMetaFull* mf);
        bool verify_block_cert_level(const REF_getter<MsgData::ValidateBlockCERT>& c,
                                     BlockMetaFull* mf, bool* full, bool* committee);

        THASH_id prev_root_hash_Z()
        {
            if(prev_block.valid())
                return prev_block->blockInfo->new_root_hash1;
            THASH_id r;
            r.container="";
            return r;
        }
        int64_t epoch_current()
        {
            if(prev_block.valid())
                return prev_block->blockInfo->heart_beat->new_epoch+1;
            return 0;

        }
        // Подписанный нами BlockInfo (замок): не даёт подписать два блока на одной высоте.
        // Хранится в БД под "...signed_block...", подгружается при старте.
        // REF_getter<MsgData::BlockInfo> block_lock;
        REF_getter<MsgData::ValidateBlockCERT> prev_block;

        // ── Шаг 3: сертификат 2/3 за (epoch, root) ──────────────────────────
        // Свои подписанные ValidateBlockRSP: отдаются по GetValidateBlockRSPREQ
        // другому лидеру. Держим 2 последние эпохи — отвечать нужно и после
        // применения блока (часть комитета к моменту сбора уже применила).
        // std::map<int64_t, REF_getter<MsgData::ValidateBlockRSP>> my_signed_rsp;
        // hb чужого лидера, виденный в PingREQ: признак, что на высоте был
        // подписан блок, даже если мы сами PushOfferREQ не получали.
        // std::map<int64_t, REF_getter<MsgData::HeartBeatREQ>> seen_hb;

        
        // void unlockRoundLocal(int64_t epoch, const THASH_id& base);

        int64_t node_start_timestamp=0;
        int64_t clock_lag_us_ = 0;              // тестовый сдвиг часов ноды (мкс, со знаком)
        TIME_mks getNow();                      // time source ноды = wall-clock + clock_lag_us_
        int64_t seqId2=0;
        void clear()
        {
            l_blocks.clear();
            block_meta.clear();
            // transaction_pool.clear();
            prev_block=NULL;

        }




        std::vector<REF_getter<MsgData::TX>>  collectTx();
        THASH_id execute_block(b_params &b,  const REF_getter<MsgData::HeartBeatREQ> &lc, MsgData::TxCollection* txs);
        /// Детерминированный слэш: проверить эвиденс двойной подписи и сжечь стейк.
        void apply_slash_evidence(b_params &b);
        bool removeTreeChildByDbId(const std::string& dbid, Rollback* roll, TIME_mks block_ts);
        /// keyId ключа этой ноды в текущем состоянии (та версия, которой реально
        /// подписывает my_sk_bls); nullopt — ключа нет в bc_node.
        std::optional<uint32_t> my_bls_key_id();
        /// keyId Ed-ключа этой ноды (та версия, которой подписывает my_sk_ed).
        std::optional<uint32_t> my_ed_key_id();
        /// Проверить Ed-подпись лидера у оффера; leader берётся из offer->hb.
        bool verify_leader_signed_offer(const MsgData::PushOfferREQ* offer);


        void calc_fee_rewards_nodes(b_params& t, const REF_getter<MsgData::HeartBeatREQ> &lc, i128 total_fees);

        bool verify_block_all(const REF_getter<MsgData::ValidateBlockCERT>& lc);

        std::optional<std::string> execute_transaction(const THASH_id &tx_id, b_params &b, const ADDRESS_id &senderAddress,
                const REF_getter<MsgData::TX> &tx, int64_t epoch);

        std::optional<std::string> execute_tx_commands(b_params &b, t_params& t,
                yyjson_val * j_tx, std::set<REF_getter<data_base>> * deleted_granules);



        REF_getter<IDatabase> db_state=nullptr;


        std::set<msockaddr_in> rpc_addr;
        void logNode(const char* fmt, ...);
        IInstance *iInstance=NULL;

        std::vector<std::string> telnet_data_path;

        blst_cpp::SecretKey my_sk_bls;
        std::string my_sk_ed;

        NODE_id this_node_name;

        std::set<msockaddr_in> web_addr;

        std::string my_sk_bls_env_key;
        std::string my_sk_ed_env_key;
        std::string db_name;

        MsgFactory msgFactory;



        REF_getter<ContractHost> contractHost=nullptr;
        REF_getter<Cellable> root = nullptr;


        std::optional<std::string> execute_mint(yyjson_val *params, b_params & b,t_params &t,   int seqId);
        std::optional<std::string> execute_transfer(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_node_create(yyjson_val *params, b_params &,t_params &t,   int seqId);
        std::optional<std::string> execute_node_update(yyjson_val *params, b_params &,t_params &t,   int seqId);
        std::optional<std::string> execute_node_stake(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_unstake_node(yyjson_val *params, b_params &,t_params &t, int seqId);
        std::optional<std::string> execute_node_enable(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_node_disable(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_contract_deploy(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_contract_update(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_vote(yyjson_val *params, b_params &,t_params &t,  int seqId);
        std::optional<std::string> execute_gc(yyjson_val* params, b_params& b, t_params& t, int seqId, _db_to_save& dbd);
        // компакция: физически удаляет тумбстоуны bc_deleted с ts <= cutoff.
        // Удаления локальные (в diff не идут) — применяются после коммита блока.
        std::optional<std::string> execute_compact(yyjson_val* params, b_params& b, t_params& t, int seqId);
        std::vector<std::string> local_deletes;   // id, удаляемые из RocksDB после коммита
        // deterministic post-order prune: удаляет bc_deleted с ts <= cutoff и пустые узлы.
        // Один и тот же обход используется исполнением компакции и догоном синка.
        // диагностика: дамп дерева (MTJS_TREE_DUMP=1)
        void dump_tree(Cellable* c, IDatabase* db, const char* tag, int depth, int maxdepth);
        void prune_tombstones(Cellable* node, IDatabase* db, TIME_mks cutoff,
                              int64_t& remaining, std::vector<std::string>& out,
                              TIME_mks block_ts, Rollback* roll);
        std::optional<std::string> execute_create_address(yyjson_val* params, b_params& b, t_params& t, int seqId);
        std::optional<std::string> execute_add_address_key(yyjson_val* params, b_params& b, t_params& t, int seqId);
        std::optional<std::string> execute_remove_address_key(yyjson_val* params, b_params& b, t_params& t, int seqId);

        std::optional<std::string> gc_activity_apply(
                const REF_getter<Cellable>& cc, TIME_mks now, t_params& t, b_params& b, _db_to_save& dbd,
                int& applied_granule, int& applied_contract, int& applied_node, int& applied_address);



        Mode mode_ = Full;
        std::string uplink_http_addr_;                    // lite
        std::set<msockaddr_in> http_granule_addr_;      // full

        bool get_stale(const std::string& hash, std::string& out);

        struct StaleEntry { std::string body; int64_t ts; };
        // Кеш вытесненных гранул: отдельная БД, часовые CF (unixtime/3600).
        // Слеш-контейнер для доказательств эквивокации:
        // нода -> keyId -> эпоха -> blockInfo_hash -> голос (ValidateBlockRSP).
        // Наполняется ПОСЛЕ проверки подписи, до фильтров комитета/кворума.
        std::map<NODE_id, std::map<uint32_t, std::map<int64_t, std::map<THASH_id, REF_getter<MsgData::ValidateBlockRSP>>>>> slash_votes;
        // Хеши SlashEvidence, уже разосланных лидером (broadcast один раз).
        std::set<THASH_id> sent_evidence;
        void cleanup_slash_votes();
        static constexpr int64_t SLASH_KEEP_EPOCHS = 8;
        HourCache hour_cache;
        void hour_cache_ensure();
        void cleanup_stale(int64_t now);
        static constexpr int64_t STALE_TTL_SEC = 1 * 60;

        bool on_LiteSetUplinkREQ(const bcEvent::LiteSetUplinkREQ* e);
        void collect_granules_since_blocktimestamp(Cellable *c, IDatabase *db, TIME_mks block_timestamp, std::vector<std::pair<std::string,std::string>>&dbdump, int64_t& cnt, const route_t &route);
        void process_offer(const REF_getter<MsgData::PushOfferREQ> & offer,const REF_getter<MsgData::HeartBeatREQ> & hb);
        

        void apply_diffs(const REF_getter<MsgData::BlockInfo>& b);


    };

}

