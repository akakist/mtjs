#pragma once
#include "md_Base.h"

#include "md_BlockInfo.h"
#include <set>
#include "blst_cp.h"
#include "md_ValidateBlockCERT.h"
namespace MsgData
{
    struct BlockCERT: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        BlockCERT()
            : Base(msgid::BlockCERT)
        {
        }

        static Base* construct()
        {
            return new BlockCERT();
        }
        std::map<THASH_id, REF_getter<MsgData::ValidateBlockCERT> > m_ValidateBlockCERT;

        void pack(outBuffer &b) const final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << m_ValidateBlockCERT;
            XPASS;
        }
        void unpack(inBuffer &b) final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> m_ValidateBlockCERT;
            XPASS;
        }
    };

}


inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockCERT> &s)
{
    MUTEX_INSPECTOR;
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockCERT> &s)
{
    MUTEX_INSPECTOR;
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockCERT();
    s->unpack2(b);
    return b;
}
