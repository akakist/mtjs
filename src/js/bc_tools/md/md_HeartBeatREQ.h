#pragma once
#include "md_Base.h"
#include "THASH_id.h"

#include "NODE_id.h"
namespace MsgData
{
    struct HeartBeatREQ: public Base
    {

        HeartBeatREQ():Base(msgid::HeartBeatREQ)
        {

        }
        HeartBeatREQ(const THASH_id& _prev_block_hash, int64_t _newepoch,  TIME_mks bs, int _round, const NODE_id& _l):Base(msgid::HeartBeatREQ),
            prev_root_hash_1(_prev_block_hash), new_epoch(_newepoch),  block_timestamp(bs),round(_round), leader(_l)
        {
        }
        THASH_id prev_root_hash_1;
        int64_t new_epoch=0;
        TIME_mks block_timestamp;
        int round=0;
        NODE_id leader;

        bool equals(const REF_getter<HeartBeatREQ> &a)
        {
            MUTEX_INSPECTOR;
            return prev_root_hash_1 == a->prev_root_hash_1 &&
                    new_epoch == a->new_epoch &&
                    block_timestamp==a->block_timestamp &&
                    round==a->round &&
                    leader==a->leader;
        }

        void update(Blake2bHasher& h) const
        {
            MUTEX_INSPECTOR;
            h.update(prev_root_hash_1.container);
            h.update(std::to_string(new_epoch));
            h.update(block_timestamp.str());
            h.update(std::to_string(round));
            h.update(leader.container);
        }
        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;

            Base::pack(b);
            b<<prev_root_hash_1;
            b<<new_epoch;
            b<<block_timestamp;
            b<<round;
            b<<leader;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>prev_root_hash_1;
            b>>new_epoch;
            b>>block_timestamp;
            b>>round;
            b>>leader;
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
