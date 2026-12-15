#pragma once
#include "md_Base.h"
#include "md_HeartBeatREQ.h"
#include "md_attachment_data.h"
#include "blst_cp.h"
#include "i128.h"
namespace MsgData
{
    struct Node
    {
        NODE_id name_;
        ADDRESS_id owner_address;
        blst_cpp::PublicKey bls_pk;
        std::string ed_pk;
        std::string ip;
        std::map<ADDRESS_id /*user*/, i128> stakes;
        bool enabled=true;
        TIME_mks create_time; // если now-create_time > 1 day && stake==0, then clean.
        void update(Blake2bHasher& h) const
        {
            h.update(name_.container);
            h.update(owner_address.addr);
            h.update(bls_pk.serialize());
            h.update(ed_pk);
            h.update(ip);
            for(auto& z: stakes)
            {
                h.update(z.first.addr);
                h.update(z.second.str());
            }
            h.update(std::to_string(enabled));
            h.update(create_time.str());
        }


    };
    inline outBuffer & operator<< (outBuffer& b,const Node &s)
    {
        b<<1;
        b << s.name_ << s.owner_address << s.bls_pk << s.ed_pk << s.ip << s.stakes << s.enabled << s.create_time;
        return b;
    }
    inline inBuffer & operator>> (inBuffer& b,  Node &s)
    {
        auto ver=b.get_PN();
        b >> s.name_ >> s.owner_address >> s.bls_pk >> s.ed_pk >> s.ip >> s.stakes >> s.enabled >> s.create_time;
        return b;
    }
    struct NodeSet: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }

        static Base* construct()
        {
            return new NodeSet();
        }
        NodeSet():Base(msgid::NodeSet)
        {

        }

        std::map<NODE_id, Node> container;

        std::string dump()
        {
            std::string s;
            return s;
          
        }

        void update(Blake2bHasher& h) const
        {
            MUTEX_INSPECTOR;
            
            for(auto& z: container)
            {
                h.update(z.first.container);
                z.second.update(h);
            }
        }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b<<container;
        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>container;
        }

    };

}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::NodeSet> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::NodeSet> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::NodeSet();
    s->unpack2(b);
    return b;
}
