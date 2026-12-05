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

    /// Акцепт: оффер + агрегированные подписи по нему.
    struct Round: public Base
    {
        Round():Base(msgid::Round) {}
        static Base* construct() { return new Round(); }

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
            if(accepted[h]->blockInfo->round!=r->blockInfo->round)
            {
                return;   
            }
            accepted[h]->agg_sig.add(r->sig);
            accepted[h]->node_validators.insert(n);
        }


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
