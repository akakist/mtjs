#pragma once
#include "md_Base.h"
#include "md_HeartBeatREQ.h"
#include "md_BlockStart.h"
namespace MsgData
{
    struct PushOfferREQ: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        PushOfferREQ():Base(msgid::PushOfferREQ){}
        static Base* construct() { return new PushOfferREQ();}

        THASH_id blockStartCERT_hash;   // ссылка на BlockStartCERT в кеше
        THASH_id txs_hash;   // на проводе: ссылка на TxCollection
        // Хеши SlashEvidence (доказательства эквивокации). Пустой вектор = нет слешей.
        std::vector<THASH_id> slash_evidence;
        void update(Blake2bHasher& h) const
        {
            h.update(blockStartCERT_hash.container);
            h.update(txs_hash.container);
        }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << blockStartCERT_hash;
            b << txs_hash;
            b << slash_evidence;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> blockStartCERT_hash;
            b >> txs_hash;
            b >> slash_evidence;
        }

    };
    struct PushOfferRSP: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        PushOfferRSP():Base(msgid::PushOfferRSP){}
        static Base* construct() { return new PushOfferRSP();}
        THASH_id offer_hash;
        blst_cpp::Signature sig;
        // keyId: версия ключа ноды, которой подписан ответ.
        uint32_t key_id = 0;
        void update(Blake2bHasher& h) const
        {
            h.update(offer_hash.container);
            h.update(sig.serialize());
            h.update(std::to_string(key_id));
        }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << offer_hash;
            b << sig;
            b << key_id;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> offer_hash;
            b >> sig;
            b >> key_id;
        }

    };
    struct PushOfferCERT: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        PushOfferCERT():Base(msgid::PushOfferCERT){}
        static Base* construct() { return new PushOfferCERT();}
        THASH_id offer_hash;
        blst_cpp::AggregateSignature agg_sig;
        std::map<NODE_id,uint32_t> nodes;
        void update(Blake2bHasher& h) const
        {
            h.update(offer_hash.container);
            h.update(agg_sig.serialize());
            for(auto& z: nodes)
            { h.update(z.first.container); h.update(std::to_string(z.second)); }
        }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << offer_hash;
            b << agg_sig;
            b << nodes;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> offer_hash;
            b >> agg_sig;
            b >> nodes;
        }

    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::PushOfferREQ> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::PushOfferREQ> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::PushOfferREQ();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::PushOfferRSP> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::PushOfferRSP> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::PushOfferRSP();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::PushOfferCERT> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::PushOfferCERT> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::PushOfferCERT();
    s->unpack2(b);
    return b;
}
