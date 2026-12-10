#pragma once
#include "md_Base.h"
#include "md_HeartBeatREQ.h"
#include "md_BlockStart.h"
namespace MsgData
{
    struct PushOfferREQ: public Base
    {

        PushOfferREQ():Base(msgid::PushOfferREQ){}
        static Base* construct() { return new PushOfferREQ();}

        REF_getter<MsgData::BlockStartCERT> blockStartCERT;
        std::vector<REF_getter<MsgData::TX> > transaction_bodies;
        void update(Blake2bHasher& h) const
        {
            blockStartCERT->update(h);
            for(auto& z: transaction_bodies)
            {
                h.update(z->tx_body);
            }
        }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << blockStartCERT;
            b << transaction_bodies;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> blockStartCERT;
            b >> transaction_bodies;
        }

    };
    struct PushOfferRSP: public Base
    {

        PushOfferRSP():Base(msgid::PushOfferRSP){}
        static Base* construct() { return new PushOfferRSP();}
        THASH_id offer_hash;
        blst_cpp::Signature sig;
        void update(Blake2bHasher& h) const
        {
            h.update(offer_hash.container);
            h.update(sig.serialize());
        }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << offer_hash;
            b << sig;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> offer_hash;
            b >> sig;
        }

    };
    struct PushOfferCERT: public Base
    {

        PushOfferCERT():Base(msgid::PushOfferCERT){}
        static Base* construct() { return new PushOfferCERT();}
        THASH_id offer_hash;
        blst_cpp::AggregateSignature agg_sig;
        std::set<NODE_id> nodes;
        void update(Blake2bHasher& h) const
        {
            h.update(offer_hash.container);
            h.update(agg_sig.serialize());
            for(auto& z: nodes)
            h.update(z.container);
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
