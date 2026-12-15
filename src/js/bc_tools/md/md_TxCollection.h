#pragma once
#include "md_Base.h"
#include "md_PushOffer.h"
namespace MsgData
{
    // Набор тел транзакций раунда. Рассылается только валидаторам и
    // адресуется хешем содержимого; оффер ссылается на него по txs_hash.
    struct TxCollection: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }
        TxCollection():Base(msgid::TxCollection){}
        static Base* construct() { return new TxCollection();}

        // Никакой привязки к раунду: это чистый контент (набор тел).
        // Связку с раундом задаёт оффер: PushOffer { hb_hash, txs_hash }.
        std::vector<REF_getter<MsgData::TX> > txs;

        void update(Blake2bHasher& h) const
        {
            for(auto& z: txs)
                z->update(h);      // штатный хеш TX
        }
        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << txs;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> txs;
        }
    };
}
