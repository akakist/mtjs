#pragma once
// Serialized projection of the current unfinalized round.
//
// This is not a dump of l_blocks: it contains only protocol facts that can be
// verified and replayed.  Local execution flags (processed/diff_applied), the
// aggregation cache m_ValidateBlockCERT and recovery timers are intentionally
// absent; they are recomputed locally.
#include "md_Base.h"
#include "md_PushOffer.h"
#include "md_ValidateBlockRSP.h"
#include "md_Abort.h"

namespace MsgData
{
    struct RoundJournal: public Base
    {
        RoundJournal():Base(msgid::RoundJournal){}
        static Base* construct() { return new RoundJournal(); }

        int64_t epoch = 0;
        THASH_id prev_root;
        THASH_id active_offer_hash;

        // All valid offers and votes visible for this (prev_root, epoch).
        std::vector<REF_getter<PushOfferREQ>> offers;
        std::vector<REF_getter<ValidateBlockRSP>> votes;

        // Abort candidates and target signatures collected for this round.
        std::vector<REF_getter<AbortOffer>> abort_offers;
        std::vector<REF_getter<AbortTargetRSP>> abort_target_rps;

        // Content-addressed bodies referenced by the small objects above.
        // Only the hashes travel here; the bodies stay in the local cache and
        // are pinned for the lifetime of the active round.
        std::vector<THASH_id> tx_collections;
        std::vector<THASH_id> slash_evidence;
        std::vector<THASH_id> attachments;

        THASH_id getHash() const override { return hashPacked(); }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << epoch;
            b << prev_root;
            b << active_offer_hash;
            b << offers;
            b << votes;
            b << abort_offers;
            b << abort_target_rps;
            b << tx_collections;
            b << slash_evidence;
            b << attachments;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> epoch;
            b >> prev_root;
            b >> active_offer_hash;
            b >> offers;
            b >> votes;
            b >> abort_offers;
            b >> abort_target_rps;
            b >> tx_collections;
            b >> slash_evidence;
            b >> attachments;
        }
    };
}

inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::RoundJournal> &s)
{
    b << 1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b, REF_getter<MsgData::RoundJournal> &s)
{
    auto ver = b.get_PN();
    if(!s.valid())
        s = new MsgData::RoundJournal();
    s->unpack2(b);
    return b;
}
