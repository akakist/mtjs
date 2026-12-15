#pragma once
#include "md_Base.h"

#include "md_BlockInfo.h"
#include "md_ValidateBlockCERT.h"
#include "md_TX.h"
#include "blst_cp.h"
#include "NODE_id.h"
#include "md_attachment_data.h"
namespace MsgData
{
    struct ValidateBlockRSP: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        static Base* construct()
        {
            return new ValidateBlockRSP();
        }
        ValidateBlockRSP(): Base(msgid::ValidateBlockRSP), blockInfo(new BlockInfo())
        {

        }
        REF_getter<BlockInfo> blockInfo;
        blst_cpp::Signature sig;
        NODE_id node_validator;
        // keyId: версия ключа ноды, которой подписан голос. Подпись по-прежнему
        // только над blockInfo->getHash(); key_id нужен, чтобы проверять голос
        // по нужной версии ключа (в т.ч. после ротации и в SlashEvidence).
        uint32_t key_id = 0;


        void update(Blake2bHasher& h) const
        {
            blockInfo->update(h);
            h.update(sig.serialize());
            h.update(node_validator.container);
            h.update(std::to_string(key_id));


        }
        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;

            Base::pack(b);
            b<<blockInfo;
            b<<sig;
            b<<node_validator;
            b<<key_id;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>blockInfo;
            b>>sig;
            b>>node_validator;
            b>>key_id;
        }
        void sign(const blst_cpp::SecretKey &sk)
        {
            sig.sign(sk, blockInfo->getHash().container);
        }
        bool verify(const blst_cpp::PublicKey &pk) const
        {
            return sig.verify(pk, blockInfo->getHash().container);
        }

    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::ValidateBlockRSP> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::ValidateBlockRSP> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::ValidateBlockRSP();
    s->unpack2(b);
    return b;
}
