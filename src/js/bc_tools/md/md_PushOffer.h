#pragma once
#include "md_Base.h"
#include "md_HeartBeatREQ.h"
namespace MsgData
{
    struct PushOfferREQ: public Base
    {
        // Content hash: everything except leader_sig.  The signature is
        // verified over getSignHash(), so it must not be part of the content
        // identity.  The old BlockStartCERT flow kept blockStartCERT_hash;
        // v2 leaves it empty and will remove it in a later migration.
        PushOfferREQ():Base(msgid::PushOfferREQ){}
        static Base* construct() { return new PushOfferREQ(); }

        THASH_id blockStartCERT_hash;   // deprecated (v1); empty in v2
        REF_getter<HeartBeatREQ> hb;    // v2: base/epoch/round/leader/head cert
        THASH_id txs_hash;              // hash of TxCollection
        std::vector<THASH_id> slash_evidence;
        NODE_id leader;                 // v2: signer/proposer (hb.leader is provenance)
        uint32_t leader_ed_key_id = 0;
        std::string leader_sig;         // Ed25519 over getSignHash()

        void update(Blake2bHasher& h) const
        {
            h.update(blockStartCERT_hash.container);
            if(hb.valid())
                h.update(hb->getHash().container);
            h.update(txs_hash.container);
            for(auto &z : slash_evidence)
                h.update(z.container);
            h.update(leader.container);
            h.update(std::to_string(leader_ed_key_id));
        }

        void packContent(outBuffer& b) const
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << blockStartCERT_hash;
            b << hb;
            b << txs_hash;
            b << slash_evidence;
            b << leader;
            b << leader_ed_key_id;
        }

        THASH_id getHash() const override
        {
            outBuffer b;
            packContent(b);
            Blake2bHasher h;
            h.update(b.data(), b.size());
            THASH_id r;
            r.container=h.final();
            return r;
        }

        THASH_id getSignHash() const
        {
            return blake2b_hash(std::string("PushOfferREQ/v1") + getHash().container);
        }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            packContent(b);
            b << leader_sig;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> blockStartCERT_hash;
            b >> hb;
            b >> txs_hash;
            b >> slash_evidence;
            b >> leader;
            b >> leader_ed_key_id;
            b >> leader_sig;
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
