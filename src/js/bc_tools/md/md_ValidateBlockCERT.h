#pragma once
#include "md_Base.h"

#include "md_BlockInfo.h"
#include "md_Abort.h"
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
        // v2: an abort block is carried as a normal (synthetic) BlockInfo plus
        // the abort-target certificate.  Normal blocks leave this null.
        REF_getter<AbortTargetCERT> abort_cert;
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
    b << (int)(abort_cert.valid() ? 1 : 0);
    if(abort_cert.valid())
        b << abort_cert;
    XPASS;
}
inline void MsgData::ValidateBlockCERT::unpack(inBuffer &b)
{
    XTRY;
    MUTEX_INSPECTOR;
    Base::unpack(b);
    b >> blockInfo;
    b >> node_validators >> agg_sig;
    int has_abort=0;
    b >> has_abort;
    if(has_abort)
        b >> abort_cert;
    XPASS;
}

inline void MsgData::ValidateBlockCERT::update(Blake2bHasher &h) const
{
    blockInfo->update(h);
    for (auto &z : node_validators)
    {
        h.update(z.first.container); h.update(std::to_string(z.second));
    }
    h.update(std::string(abort_cert.valid() ? "1" : "0"));
    if(abort_cert.valid())
        h.update(abort_cert->getHash().container);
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