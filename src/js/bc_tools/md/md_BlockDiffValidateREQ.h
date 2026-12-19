#pragma once
#include "md_Base.h"

#include "md_ValidateBlockCERT.h"
#include "blst_cp.h"
#include "md_attachment_data.h"
namespace MsgData
{
    struct BlockDiffValidateREQ: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        BlockDiffValidateREQ(
        const REF_getter<MsgData::attachment_data> &_att_data

    ): Base(msgid::BlockDiffValidateREQ), 
            att_data(_att_data)
        {

        }
        BlockDiffValidateREQ(): Base(msgid::BlockDiffValidateREQ){};
        static Base* construct()
        {
            return new BlockDiffValidateREQ();
        }
        REF_getter<MsgData::attachment_data> att_data;
        void pack(outBuffer& b) const final
        {
    MUTEX_INSPECTOR;
            Base::pack(b);
            b << att_data;
        }
        void unpack(inBuffer& b) final
        {
    MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> att_data;
        }
    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockDiffValidateREQ> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockDiffValidateREQ> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockDiffValidateREQ();
    s->unpack2(b);
    return b;
}