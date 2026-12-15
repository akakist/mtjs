#pragma once
#include "md_Base.h"

#include "md_BlockInfo.h"
#include <set>
#include "blst_cp.h"
namespace MsgData
{
    /// Сертификат: BlockInfo + кто подписал (node_validators) + агрегат (agg_sig).
    /// Хеш att_data лежит в blockInfo->att_data_hash — посчитан в execute_tx.
    /// Комитет и не-комитет подписывают ОДИН BlockInfo, поэтому в субблоке одна мапа accepted.
    /// Кворум: >67% стейка комитета И >67% всего стейка по одному и тому же хешу.
    struct ValidateBlockCERT: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        ValidateBlockCERT()
            : Base(msgid::ValidateBlockCERT),
            blockInfo(new BlockInfo)
        {
        }

        static Base* construct()
        {
            return new ValidateBlockCERT();
        }
        REF_getter<BlockInfo> blockInfo;
        std::map<NODE_id,uint32_t> node_validators;
        blst_cpp::AggregateSignature agg_sig;
        void update(Blake2bHasher& h) const;
        void pack(outBuffer& b) const final;
        void unpack(inBuffer& b) final;

    };

}
inline void MsgData::ValidateBlockCERT::pack(outBuffer &b) const
{
    XTRY;
    MUTEX_INSPECTOR;
    Base::pack(b);
    b << blockInfo;
    b << node_validators << agg_sig;
    XPASS;
}
inline void MsgData::ValidateBlockCERT::unpack(inBuffer &b)
{
    XTRY;
    MUTEX_INSPECTOR;
    Base::unpack(b);
    b >> blockInfo;
    b >> node_validators >> agg_sig;
    XPASS;
}

inline void MsgData::ValidateBlockCERT::update(Blake2bHasher &h) const
{
    blockInfo->update(h);
    for (auto &z : node_validators)
    {
        h.update(z.first.container); h.update(std::to_string(z.second));
    }
}

inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::ValidateBlockCERT> &s)
{
    MUTEX_INSPECTOR;
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::ValidateBlockCERT> &s)
{
    MUTEX_INSPECTOR;
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::ValidateBlockCERT();
    s->unpack2(b);
    return b;
}