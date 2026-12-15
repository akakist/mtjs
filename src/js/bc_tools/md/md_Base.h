#pragma once
#include "REF.h"
#include "blake2bHasher.h"
#include "commonError.h"
#include "THASH_id.h"
#include "msg.h"
namespace MsgData
{

    struct Base: public Refcountable
    {
        int type;
        Base(int type_):Refcountable("MsgData::Base"),
            type(type_) {}
        virtual ~Base() {}
        virtual void pack(outBuffer& b) const
        {
            MUTEX_INSPECTOR;
            b<<type;

        }
        virtual void unpack(inBuffer& b)
        {
        }
        void unpack2(inBuffer& b)
        {
            MUTEX_INSPECTOR;
            auto t=b.get_PN();
            if(t!=type)
                throw CommonError("if(type!=mtype) %s %s", msgName(t), msgName(type));
            unpack(b);
        }
        std::string getBuffer() const
        {
            outBuffer o;
            XTRY;
            MUTEX_INSPECTOR;
            pack(o);
            XPASS;
            return o.asString()->container;
        }
        virtual THASH_id getHash() const = 0;   // идентичность объекта; каждый тип реализует явно

    protected:
        // Канонический хеш: хеш упакованной гранулы. pack() пишет длины (put_PSTR)
        // и type (домен-тег), поэтому сериализация инъективна, а подпись нельзя
        // перенести между типами сообщений.
        THASH_id hashPacked() const
        {
            outBuffer b;
            pack(b);
            Blake2bHasher h;
            h.update(b.data(), b.size());
            THASH_id r;
            r.container=h.final();
            return r;
        }

    };
}

inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::Base> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::Base> &s)
{
    auto ver=b.get_PN();
    int t=b.get_PN();
    if(!s.valid())
        s=msgFactory.create(t);;
    s->unpack(b);
    return b;
}
