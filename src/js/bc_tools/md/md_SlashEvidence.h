#pragma once
// SlashEvidence — доказательство эквивокации: >=2 голоса (ValidateBlockRSP)
// одной и той же ноды (одной версии ключа) в одной эпохе на разные BlockInfo.
// Голосов может быть больше двух (все хранимые конфликтующие голоса).
// Content-addressed: хеш от pack(); в оффере едет только хеш.
#include "md_Base.h"
#include "md_ValidateBlockRSP.h"

namespace MsgData
{
    struct SlashEvidence : public Base
    {
        SlashEvidence() : Base(msgid::SlashEvidence) {}
        static Base* construct() { return new SlashEvidence(); }

        std::vector<REF_getter<ValidateBlockRSP>> votes;   // не менее 2 голосов

        THASH_id getHash() const override { return hashPacked(); }

        void pack(outBuffer& b) const final
        {
            Base::pack(b);
            b << votes;
        }
        void unpack(inBuffer& b) final
        {
            Base::unpack(b);
            b >> votes;
        }
    };
}
