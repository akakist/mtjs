#pragma once
#include "md_Base.h"
#include "THASH_id.h"

#include "NODE_id.h"
namespace MsgData
{
    struct HeartBeatREQ: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        HeartBeatREQ():Base(msgid::HeartBeatREQ)
        {

        }
        HeartBeatREQ(const THASH_id& _prev_block_hash, int64_t _newepoch,  TIME_mks bs, int _round, const THASH_id& head_block_hash_):Base(msgid::HeartBeatREQ),
            prev_root_hash_1(_prev_block_hash), new_epoch(_newepoch),  block_timestamp(bs),round(_round),  head_block_hash(head_block_hash_)
        {
        }
        THASH_id prev_root_hash_1;
        int64_t new_epoch=0;
        TIME_mks block_timestamp;
        int round=0;
        // Hash of the previous BlockInfo (content identity, not the cert variant).
        THASH_id head_block_hash;

        bool equals(const REF_getter<HeartBeatREQ> &a)
        {
            MUTEX_INSPECTOR;
            return prev_root_hash_1 == a->prev_root_hash_1 &&
                    new_epoch == a->new_epoch &&
                    block_timestamp==a->block_timestamp &&
                    round==a->round &&
                    head_block_hash==a->head_block_hash;
        }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;

            Base::pack(b);
            b<<prev_root_hash_1;
            b<<new_epoch;
            b<<block_timestamp;
            b<<round;
            b<<head_block_hash;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>prev_root_hash_1;
            b>>new_epoch;
            b>>block_timestamp;
            b>>round;
            b>>head_block_hash;
        }
        static Base* construct()
        {
            return new HeartBeatREQ();
        }

    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::HeartBeatREQ> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::HeartBeatREQ> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::HeartBeatREQ();
    s->unpack2(b);
    return b;
}
