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
    struct Integer: public Base
    {
        Integer(int64_t v):Base(msgid::Integer),value(v) {}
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

    /// Субблок: оффер лидера + подписи по нему.
    /// accepted_* — состояние ДО применения слэша, slash — ПОСЛЕ (локально посчитанный
    /// результат с сожжённым стейком эквивокаторов; кворум >67% всего стейка, слэшнутых не считаем).
    /// Лидер здесь не решает: он только собирает и рассылает агрегаты подписей.

    struct SubBlock: public Base
    {
        SubBlock():Base(msgid::SubBlock) {}
        static Base* construct() { return new SubBlock(); }
        int round=0;
        int subblock=0;
        THASH_id offer_hash;
        THASH_id att_data_hash;
        
        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> accepted;
        std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>> slash;
        bool last=false;
        // THASH_id result_root_hash;
        // THASH_id att_hash;
        void add_slashed(const REF_getter<MsgData::ValidateBlockRSP> &r,  const NODE_id& n)
        {
            auto h=r->blockInfo->getHash();
            if(!slash.count(h))
            {
                slash[h]=new MsgData::BlockAcceptedREQ;
                slash[h]->blockInfo=r->blockInfo;

            }
            slash[h]->agg_sig.add(r->sig);
            slash[h]->node_validators.insert(n);
        }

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
            if(!accepted.count(h))
            {
                accepted.insert({h,new MsgData::BlockAcceptedREQ});
                accepted[h]->blockInfo=r->blockInfo;
            }

            if(stake * 100 / mf->full_stake_committe > QUORUM)
            {
                if(h==winner)
                {
                    accepted[h]->agg_sig.add(r->sig);
                    accepted[h]->node_validators.insert(n);
                }
            }
            else
            {
                    accepted[h]->agg_sig.add(r->sig);
                    accepted[h]->node_validators.insert(n);
            }

        }
        // Эквивокация детектится ТОЛЬКО внутри одной мапы (acc/dbl).
        // accept и slash — разные мапы, поэтому нода, подписавшая и A, и B,
        // эквивокатором не считается.
        // void add_accepted_generic(std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>>& acc,
        //                           std::map<THASH_id, REF_getter<MsgData::BlockAcceptedREQ>>& dbl,
        //                           const REF_getter<MsgData::ValidateBlockRSP> &r,
        //                           const THASH_id& winner)
        // {
        //     auto h=r->blockInfo->getHash();
        //     // кворум уже набран: принимаем только подписи победившего хеша
        //     if(!winner.container.empty() && winner != h)
        //         return;
        //     // тот же BlockInfo — это дубль, а не эквивокация
        //     auto it=acc.find(h);
        //     if(it!=acc.end() && it->second.valid() && it->second->node_validators.count(r->node_validator))
        //         return;
        //     // нода уже подписала ДРУГОЙ BlockInfo в этой же мапе — эквивокация
        //     for(auto & z: acc)
        //         if(z.first!=h && z.second.valid() && z.second->node_validators.count(r->node_validator))
        //         {
        //             auto &d=dbl[h];
        //             if(!d.valid())
        //             {
        //                 d=new MsgData::BlockAcceptedREQ();
        //                 d->blockInfo=r->blockInfo;
        //             }
        //             if(d->node_validators.count(r->node_validator))
        //                 return;   // дубль второй подписи
        //             d->node_validators.insert(r->node_validator);
        //             d->agg_sig.add(r->sig);
        //             return;
        //         }
        //     auto & b=acc[h];
        //     if(!b.valid())
        //         b=new MsgData::BlockAcceptedREQ();
        //     b->blockInfo=r->blockInfo;
        //     b->node_validators.insert(r->node_validator);
        //     b->agg_sig.add(r->sig);
        // }
        // void add_accepted_by_committe(const REF_getter<MsgData::ValidateBlockRSP> &r, const THASH_id& winner)
        // {
        //     add_accepted_generic(accepted_by_committe, double_signed_by_committe, r, winner);
        // }
        // void add_slash(const REF_getter<MsgData::ValidateBlockRSP> &r)
        // {
        //     add_accepted_generic(slash, double_signed_slash, r, THASH_id());
        // }

        void pack(outBuffer& o) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(o);
            o<<round<<subblock<<accepted<<slash<<last<<offer_hash<<att_data_hash;
        }
        void unpack(inBuffer& o) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(o);
            o>>round>>subblock>>accepted>>slash>>last>>offer_hash>>att_data_hash;
        }
        void update(Blake2bHasher& h) const
        {
            h.update(offer_hash.container);
            h.update(att_data_hash.container);
            h.update(std::to_string(round));
            h.update(std::to_string(subblock));
            h.update(std::to_string(last));
            for(auto& z: accepted)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
            for(auto& z: slash)
            {
                h.update(z.first.container);
                z.second->update(h);
            }
        }
    };

    struct Round: public Base
    {
        Round():Base(msgid::Round) {}
        static Base* construct() { return new Round(); }

        std::map<int,REF_getter<SubBlock>> subblocks;
        /// true — субблоков больше не будет: лидер вышел за половину слота либо пул пуст.
        /// Клиент, увидев finished, понимает, что можно переходить к финализации.
        bool finished=false;
        NODE_id leader;
        TIME_mks round_timestamp;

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
            o<<subblocks<<finished<<leader<<round_timestamp;
        }
        void unpack(inBuffer& o) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(o);
            o>>subblocks>>finished>>leader>>round_timestamp;
        }
        void update(Blake2bHasher& h) const
        {
            for(auto& z: subblocks)
            {
                z.second->update(h);
            }
            h.update(std::to_string(finished));
            h.update(leader.container);
            h.update(round_timestamp.str());
        }
    };

    // Единая шина статуса: мапы агрегированных сертов по вариантам.
    // Ходит broadcast'ом (NodeMsg), ответы — отдельные события по route.
    struct BlockStatusREQ: public Base
    {
        BlockStatusREQ():Base(msgid::BlockStatusREQ) {}
        static Base* construct() { return new BlockStatusREQ(); }

        REF_getter<MsgData::HeartBeatREQ> hb;
        std::map<int, REF_getter<Round>> rounds;

        void update(Blake2bHasher& h) const
        {
            for(auto& z: rounds)
            {
                z.second->update(h);
            }
            hb->update(h);
        }
        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b<<hb<<rounds;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>hb>>rounds;
        }
    };
}

inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::SubBlock> &s)
{
    b<<1; s->pack(b); return b;
}
inline inBuffer & operator>> (inBuffer& b, REF_getter<MsgData::SubBlock> &s)
{
    auto ver=b.get_PN();
    if(!s.valid()) s=new MsgData::SubBlock();
    s->unpack2(b);
    return b;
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
