#pragma once
#include "md_Base.h"

namespace MsgData
{
    // Request for the unfinalized round state on a base/epoch.  The answer is
    // not a separate RSP type: nodes rebroadcast their active offer,
    // TxCollection, votes and attachments, so any returning node can catch up.
    struct GetRoundREQ: public Base
    {
        THASH_id prev_root;
        int64_t new_epoch = 0;

        GetRoundREQ():Base(msgid::GetRoundREQ){}
        static Base* construct() { return new GetRoundREQ(); }

        THASH_id getHash() const override { return hashPacked(); }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << prev_root;
            b << new_epoch;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> prev_root;
            b >> new_epoch;
        }
    };
}

inline outBuffer & operator<< (outBuffer& b, const REF_getter<MsgData::GetRoundREQ> &s)
{
    b << 1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b, REF_getter<MsgData::GetRoundREQ> &s)
{
    auto ver = b.get_PN();
    if(!s.valid())
        s = new MsgData::GetRoundREQ();
    s->unpack2(b);
    return b;
}
