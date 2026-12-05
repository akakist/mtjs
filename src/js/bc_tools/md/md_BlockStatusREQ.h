#pragma once
#include "md_Base.h"
#include "md_BlockAcceptedREQ.h"
#include <map>
#include "IUtils.h"
#include "blockMeta.h"
#include "blockMeta.h"
#include "QUORUM.h"
#define ROUND_DURATION 5000000
struct SB_result
{
    /// это вычисляемые значения
    bool vote_finished=false;
    bool corrupt=false;
    bool has_committe_quorum=false;
    THASH_id committe_quorum_hash;
    bool has_noncommite_quorum=false;
    THASH_id non_committe_quorum_hash;

};

namespace MsgData
{
#ifdef KALL    
    struct Slash: public Base
    {
        Slash():Base(msgid::Slash) {}
        std::set<NODE_id> nodes;
        void pack(outBuffer&o){
            o<<nodes;
        }
        void unpack(inBuffer&o){
            o>>nodes;
        }
        void update(Blake2bHasher& h)const {
            for(auto &z:nodes)
            h.update(z.container);
        }
    };
#endif    
    struct Integer: public Base
    {
        Integer(int64_t v):Base(msgid::Integer),value(v) {}
        Integer():Base(msgid::Integer),value(0) {}
        static Base* construct() { return new Integer(); }
        int64_t value;
        void pack(outBuffer& o){
            o<<value;
        }
        void unpack(inBuffer& o){
            o>>value;

        }
        void update(Blake2bHasher& h)const {
            h.update(std::to_string(value));
        }
    };
// #endif
#ifdef KALL
    /// Субблок: оффер лидера + подписи по нему.
    /// accepted_* — состояние ДО применения слэша, slash — ПОСЛЕ (локально посчитанный
    /// результат с сожжённым стейком эквивокаторов; кворум >67% всего стейка, слэшнутых не считаем).
    /// Лидер здесь не решает: он только собирает и рассылает агрегаты подписей.

    /// Общие поля любого субблока — один переход цепочки раунда.
    struct SubblockBase: public Base
    {
        SubblockBase(int type):Base(type) {}
        int round=0;
        int subblock=0;          // индекс в цепочке раунда
        // THASH_id offer_hash;     // оффер (accept); для слэша пуст
        THASH_id att_data_hash;  // диффы перехода

        void pack(outBuffer& o) const override
        {
            MUTEX_INSPECTOR;
            Base::pack(o);
            o<<round<<subblock<<att_data_hash;
        }
        void unpack(inBuffer& o) override
        {
            MUTEX_INSPECTOR;
            Base::unpack(o);
            o>>round>>subblock>>att_data_hash;
        }
        void update(Blake2bHasher& h) const override
        {
            h.update(std::to_string(round));
            h.update(std::to_string(subblock));
            h.update(att_data_hash.container);
        }
    };
#endif

    /// Акцепт: оффер + агрегированные подписи по нему.
#ifdef KALL    
    struct SubblockAccepted: public SubblockBase
    {
        SubblockAccepted():SubblockBase(msgid::SubblockAccepted) {}
        static Base* construct() { return new SubblockAccepted(); }

        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> accepted;

        void add_accepted(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n, BlockMetaFull* mf)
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
                    stakes[z.first]+=mf->getPrevStake(x);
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
                accepted.insert({h,new MsgData::BlockAcceptedREQ});
                accepted[h]->blockInfo=r->blockInfo;
            }
            accepted[h]->agg_sig.add(r->sig);
            accepted[h]->node_validators.insert(n);
        }

        void pack(outBuffer& o) const override
        {
            MUTEX_INSPECTOR;
            SubblockBase::pack(o);
            o<<accepted;
        }
        void unpack(inBuffer& o) override
        {
            MUTEX_INSPECTOR;
            SubblockBase::unpack(o);
            o>>accepted;
        }
        void update(Blake2bHasher& h) const override
        {
            SubblockBase::update(h);
            for(auto& z: accepted)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
        }
    };
#endif    
#ifdef KALL
    /// Слэш: доказательство (разные акцепты одной высоты) + подписи за слэш.
    struct SubblockSlashed: public SubblockBase
    {
        SubblockSlashed():SubblockBase(msgid::SubblockSlashed) {}
        static Base* construct() { return new SubblockSlashed(); }

        /// Доказательство: конфликтующие акцепты одной высоты (лидер копирует их
        /// из голосов accept-субблока). Ноды только проверяют evidence.
        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> evidence;
        /// Эквивокаторы — выводятся из evidence; лидер кладёт для быстрого доступа.
        std::set<NODE_id> nodes;
        /// Голоса за сам слэш-переход.
        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> votes;

        void add_slashed(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n)
        {
            auto h=r->blockInfo->getHash();
            if(!votes.count(h))
            {
                votes[h]=new MsgData::BlockAcceptedREQ;
                votes[h]->blockInfo=r->blockInfo;
            }
            votes[h]->agg_sig.add(r->sig);
            votes[h]->node_validators.insert(n);
        }

        void pack(outBuffer& o) const override
        {
            MUTEX_INSPECTOR;
            SubblockBase::pack(o);
            o<<evidence<<nodes<<votes;
        }
        void unpack(inBuffer& o) override
        {
            MUTEX_INSPECTOR;
            SubblockBase::unpack(o);
            o>>evidence>>nodes>>votes;
        }
        void update(Blake2bHasher& h) const override
        {
            SubblockBase::update(h);
            for(auto& z: nodes)
                h.update(z.container);
            for(auto& z: evidence)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
            for(auto& z: votes)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
        }
    };
#endif
    struct Round: public Base
    {
        Round():Base(msgid::Round) {}
        static Base* construct() { return new Round(); }

        // std::map<int,REF_getter<Base>> subblocks;
        NODE_id leader;
        TIME_mks round_timestamp;
        THASH_id offer_hash;

        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> accepted;

        void add_accepted(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n, BlockMetaFull* mf)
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
                    stakes[z.first]+=mf->getPrevStake(x);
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
                accepted.insert({h,new MsgData::BlockAcceptedREQ});
                accepted[h]->blockInfo=r->blockInfo;
            }
            accepted[h]->agg_sig.add(r->sig);
            accepted[h]->node_validators.insert(n);
        }

        /// Достать/создать субблок по индексу (REF_getter: вектор хранит указатели).
        // REF_getter<SubBlock> getOrCreateSubblock(int idx)
        // {
        //     auto it=subblocks.find(idx);
        //     if(it!=subblocks.end())
        //         return it->second;
            
        //     if(idx<0) return nullptr;
        //     if(subblocks.size()<=(size_t)idx)
        //         subblocks.resize((size_t)idx+1);
        //     if(!subblocks[idx].valid())
        //         subblocks[idx]=new SubBlock();
        //     return subblocks[idx];
        // }

        void pack(outBuffer& o) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(o);
            o<<leader<<round_timestamp<<offer_hash<<accepted;
        }
        void unpack(inBuffer& o) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(o);
            o>>leader>>round_timestamp>>offer_hash>>accepted;
        }
        void update(Blake2bHasher& h) const
        {
            h.update(leader.container);
            h.update(round_timestamp.str());
            h.update(offer_hash.container);
            for(auto &z: accepted)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
        }
    };

    // Единая шина статуса: мапы агрегированных сертов по вариантам.
    // Ходит broadcast'ом (NodeMsg), ответы — отдельные события по route.
    struct BlockStatusREQ: public Base
    {
        BlockStatusREQ():Base(msgid::BlockStatusREQ) {}
        static Base* construct() { return new BlockStatusREQ(); }

        REF_getter<MsgData::HeartBeatREQ> hb;
        bool is_finished=false;
        /// Хеш батча tx этого блока (пока один; позже — массив).
        THASH_id batch_hash;
        std::map<int, REF_getter<Round>> rounds;

        void update(Blake2bHasher& h) const
        {
            for(auto& z: rounds)
            {
                z.second->update(h);
            }
            hb->update(h);
            h.update(batch_hash.container);
            h.update(std::to_string(is_finished));
        }
        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b<<hb<<batch_hash<<rounds<<is_finished;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>hb>>batch_hash>>rounds>>is_finished;
        }
    };
}

inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::Round> &s)
{
    b<<1; s->pack(b); return b;
}
inline inBuffer & operator>> (inBuffer& b, REF_getter<MsgData::Round> &s)
{
    auto ver=b.get_PN();
    if(!s.valid()) s=new MsgData::Round();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockStatusREQ> &s)
{
    b<<1; s->pack(b); return b;
}
inline inBuffer & operator>> (inBuffer& b, REF_getter<MsgData::BlockStatusREQ> &s)
{
    auto ver=b.get_PN();
    if(!s.valid()) s=new MsgData::BlockStatusREQ();
    s->unpack2(b);
    return b;
}
