#pragma once
// Abort target / evidence / offer / vote / certificate.
// The target is the leaderless empty block.  It is canonical and its hash
// does NOT include evidence, votes, a leader, a round, or the certificate.
// Evidence and the complete certificate travel with the message (no cache
// dependency).
#include "md_Base.h"
#include "md_ValidateBlockRSP.h"
#include "blst_cp.h"
#include "NODE_id.h"

namespace MsgData
{
    struct AbortTarget;
    struct AbortEvidence;
}

// These serializers are used by AbortOffer/AbortTargetCERT before their full
// definitions below; declare them first so overload lookup sees them.
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortTarget> &s);
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortTarget> &s);
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortEvidence> &s);
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortEvidence> &s);

namespace MsgData
{

    struct AbortTarget: public Base
    {
        AbortTarget():Base(msgid::AbortTarget){}
        static Base* construct() { return new AbortTarget(); }
        THASH_id getHash() const override { return hashPacked(); }

        THASH_id prev_root;
        int64_t new_epoch = 0;
        THASH_id new_root;
        // Hash of the previous BlockInfo (not a certificate hash).
        THASH_id head_block_hash;

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << prev_root;
            b << new_epoch;
            b << new_root;
            b << head_block_hash;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> prev_root;
            b >> new_epoch;
            b >> new_root;
            b >> head_block_hash;
        }
    };

    struct AbortEvidence: public Base
    {
        AbortEvidence():Base(msgid::AbortEvidence){}
        static Base* construct() { return new AbortEvidence(); }
        THASH_id getHash() const override { return hashPacked(); }

        THASH_id prev_root;
        int64_t new_epoch = 0;
        // All block votes visible to the proposer.  U (uncast stake) is not
        // an input: the verifier computes it from its own validator set.
        std::vector<REF_getter<ValidateBlockRSP>> block_votes;

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << prev_root;
            b << new_epoch;
            b << block_votes;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> prev_root;
            b >> new_epoch;
            b >> block_votes;
        }
    };

    struct AbortOffer: public Base
    {
        AbortOffer():Base(msgid::AbortOffer){}
        static Base* construct() { return new AbortOffer(); }
        THASH_id getHash() const override { return hashPacked(); }

        REF_getter<AbortTarget> target;
        REF_getter<AbortEvidence> evidence;

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << target;
            b << evidence;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> target;
            b >> evidence;
        }
    };

    struct AbortTargetRSP: public Base
    {
        AbortTargetRSP():Base(msgid::AbortTargetRSP){}
        static Base* construct() { return new AbortTargetRSP(); }
        THASH_id getHash() const override { return hashPacked(); }

        THASH_id target_hash;
        blst_cpp::Signature sig;
        NODE_id node_validator;
        uint32_t key_id = 0;

        static THASH_id signHash(const THASH_id &target_hash)
        {
            return blake2b_hash(std::string("AbortTargetRSP/v1") + target_hash.container);
        }
        THASH_id getSignHash() const
        {
            return signHash(target_hash);
        }
        void sign(const blst_cpp::SecretKey &sk)
        {
            sig.sign(sk, getSignHash().container);
        }
        bool verify(const blst_cpp::PublicKey &pk) const
        {
            return sig.verify(pk, getSignHash().container);
        }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << target_hash;
            b << sig;
            b << node_validator;
            b << key_id;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> target_hash;
            b >> sig;
            b >> node_validator;
            b >> key_id;
        }
    };

    struct AbortTargetCERT: public Base
    {
        AbortTargetCERT():Base(msgid::AbortTargetCERT){}
        static Base* construct() { return new AbortTargetCERT(); }
        THASH_id getHash() const override { return hashPacked(); }

        REF_getter<AbortTarget> target;
        REF_getter<AbortEvidence> evidence;
        blst_cpp::AggregateSignature agg_sig;
        std::map<NODE_id,uint32_t> nodes;

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << target;
            b << evidence;
            b << agg_sig;
            b << nodes;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> target;
            b >> evidence;
            b >> agg_sig;
            b >> nodes;
        }
    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortTarget> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortTarget> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::AbortTarget();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortEvidence> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortEvidence> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::AbortEvidence();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortOffer> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortOffer> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::AbortOffer();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortTargetRSP> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortTargetRSP> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::AbortTargetRSP();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::AbortTargetCERT> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::AbortTargetCERT> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::AbortTargetCERT();
    s->unpack2(b);
    return b;
}
