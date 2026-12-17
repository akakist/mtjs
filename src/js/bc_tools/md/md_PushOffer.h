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
