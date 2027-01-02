#pragma once
#include "md_Base.h"
#include "md_HeartBeatREQ.h"
#include "md_attachment_data.h"
namespace MsgData
{
    /// BlockInfo — то, что подписывают все валидаторы (и комитет, и не-комитет):
    /// new_root_hash1 (корень состояния), att_data_hash (attachment_data, считается в execute_tx),
    /// offer_hash (оффер лидера) и heart_beat раунда. hash(BlockInfo) = сертификат состояния.
    struct BlockInfo: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        static Base* construct()
        {
            return new BlockInfo();
        }
        BlockInfo():Base(msgid::BlockInfo),heart_beat(new HeartBeatREQ())
        {

        }
        BlockInfo(const THASH_id& _new_root_hash,
        const THASH_id & _att_hash,
        const THASH_id & _offer_hash,
        const THASH_id & _prev_root,
        const REF_getter<HeartBeatREQ> &_heart_beat
        ):Base(msgid::BlockInfo),
        new_root_hash1(_new_root_hash),
        att_data_hash(_att_hash),
        offer_hash(_offer_hash),
        prev_root(_prev_root),
        heart_beat(_heart_beat)
        {
        }
        THASH_id new_root_hash1;
        THASH_id att_data_hash;
        THASH_id offer_hash;   // v2: hash of the leader offer; abort block: hash of AbortTarget
        THASH_id prev_root;    // база блока
        REF_getter<HeartBeatREQ> heart_beat;

        std::string dump()
        {
            std::string s;
            s+=" new_root_hash1:" +new_root_hash1.str()
            +" att_data_hash:" +att_data_hash.str()
            +" offer_hash:" +offer_hash.str()
            +" prev_root:" +prev_root.str()
            +" heart_beat:" +heart_beat->getHash().str();
            return s;
            
        }


        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b<<new_root_hash1;
            b<<att_data_hash;
            b<<offer_hash;
            b<<prev_root;
            b<<heart_beat;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>new_root_hash1;
            b>>att_data_hash;
            b>>offer_hash;
            b>>prev_root;
            b>>heart_beat;
        }

    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockInfo> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockInfo> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockInfo();
    s->unpack2(b);
    return b;
}
