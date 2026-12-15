#pragma once
#include "md_Base.h"

#include "md_BlockInfo.h"
#include <set>
#include "blst_cp.h"
namespace MsgData
{
    struct BlockStartREQ: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        BlockStartREQ()
            : Base(msgid::BlockStartREQ),
            hb(new HeartBeatREQ)
        {
        }

        static Base* construct()
        {
            return new BlockStartREQ();
        }
        REF_getter<HeartBeatREQ> hb;
        void pack(outBuffer &b) const final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << hb;
            XPASS;
        }
        void unpack(inBuffer &b) final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> hb;
            XPASS;
        }
    };
    struct BlockStartRSP: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        BlockStartRSP()
            : Base(msgid::BlockStartRSP)
        {

        }

        static Base* construct()
        {
            return new BlockStartRSP();
        }
        THASH_id hb_hash;
        blst_cpp::Signature sig;
        // keyId: версия ключа ноды, которой подписан ответ.
        uint32_t key_id = 0;
        void pack(outBuffer &b) const final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << hb_hash << sig << key_id;
            XPASS;
        }
        void unpack(inBuffer &b) final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> hb_hash >>sig >> key_id;
            XPASS;
        }
    };
    struct BlockStartCERT: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        BlockStartCERT()
            : Base(msgid::BlockStartCERT)
        {

        }

        static Base* construct()
        {
            return new BlockStartCERT();
        }
        THASH_id hb_hash;
        blst_cpp::AggregateSignature sig;
        std::map<NODE_id,uint32_t> nodes;
        void pack(outBuffer &b) const final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::pack(b);
            b << hb_hash << sig << nodes;
            XPASS;
        }
        void unpack(inBuffer &b) final
        {
            XTRY;
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b >> hb_hash >>sig >> nodes;
            XPASS;
        }
    };

}


inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockStartREQ> &s)
{
    MUTEX_INSPECTOR;
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockStartREQ> &s)
{
    MUTEX_INSPECTOR;
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockStartREQ();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockStartRSP> &s)
{
    MUTEX_INSPECTOR;
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockStartRSP> &s)
{
    MUTEX_INSPECTOR;
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockStartRSP();
    s->unpack2(b);
    return b;
}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::BlockStartCERT> &s)
{
    MUTEX_INSPECTOR;
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::BlockStartCERT> &s)
{
    MUTEX_INSPECTOR;
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::BlockStartCERT();
    s->unpack2(b);
    return b;
}
