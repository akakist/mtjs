#pragma once
#include "md_Base.h"
#include "md_ValidateBlockCERT.h"
#include <map>
#include "IUtils.h"
#include "blockMeta.h"
#include "blockMeta.h"
#include "QUORUM.h"
#define ROUND_DURATION 5000000

namespace MsgData
{
    struct Integer: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }
        Integer(int64_t v):Base(msgid::Integer),value(v) {}
        Integer():Base(msgid::Integer),value(0) {}
        static Base* construct() { return new Integer(); }
        int64_t value;
        void pack(outBuffer& o){
            o<<value;
        }
        void unpack(inBuffer& o){
            o>>value;

        }
        void update(Blake2bHasher& h)const {
            h.update(std::to_string(value));
        }
    };
    // Единая шина статуса: мапы агрегированных сертов по вариантам.
    // Ходит broadcast'ом (NodeMsg), ответы — отдельные события по route.
}
