#pragma once
#include "md_Base.h"
#include "md_TX.h"

#include "ADDRESS_id.h"
#include "NODE_id.h"
struct EmitNode {
    std::vector<std::pair<std::string,std::string>> emits;                    // события на этом уровне
    std::map<std::string, EmitNode> children;          // дочерние узлы
    void update(Blake2bHasher &b) const
    {
        for(auto &z:emits)
        {
            b.update(z.first);
            b.update(z.second);
        }
        for(auto &z:children)
        {
            b.update(z.first);
            z.second.update(b);
        }
    }
};
inline outBuffer & operator<< (outBuffer& b,const EmitNode &s)
{
    b<<s.emits;
    b<<s.children;
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  EmitNode &s)
{
    b>>s.emits;
    b>>s.children;
    return b;
}

namespace MsgData
{
    struct attachment_data: public Base
    {
        THASH_id getHash() const override { return hashPacked(); }
        attachment_data():Base(msgid::attachment_data)
        {

        }
        EmitNode blockRoot;
        std::map<ADDRESS_id,int64_t> fees;
        std::map<NODE_id,int64_t> rewards;
        std::vector<THASH_id> tx_hashes;
        std::map<std::string,std::string> diffs;
        // Tree granules removed by deterministic pruning (compact/GC).  They
        // are not diffs, but non-committee nodes must replay them to get the
        // same state root.
        std::vector<std::string> deletes;

        static Base* construct() { return new attachment_data(); }

        void pack(outBuffer& b) const final
        {
            MUTEX_INSPECTOR;
            Base::pack(b);
            b<<fees<<rewards<<blockRoot;
            b<<tx_hashes<<diffs<<deletes;

        }
        void unpack(inBuffer& b) final
        {
            MUTEX_INSPECTOR;
            Base::unpack(b);
            b>>fees>>rewards>>blockRoot;
            b>>tx_hashes>>diffs>>deletes;
        }

        void update(Blake2bHasher &h) const
        {
            blockRoot.update(h);
            for(auto &z: fees)
            {
                h.update(z.first.addr);
                h.update(std::to_string(z.second));
            }
            for(auto &z: rewards)
            {
                h.update(z.first.container);
                h.update(std::to_string(z.second));
            }
            for(auto& t: tx_hashes)
            {
                h.update(t.container);
            }
            for(auto& t:diffs)
            {
                h.update(t.first);
                h.update(t.second);
            }
            for(auto& z:deletes)
                h.update(z);

        }
    };


}
inline outBuffer & operator<< (outBuffer& b,const REF_getter<MsgData::attachment_data> &s)
{
    b<<1;
    s->pack(b);
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  REF_getter<MsgData::attachment_data> &s)
{
    auto ver=b.get_PN();
    if(!s.valid())
        s=new MsgData::attachment_data();
    s->unpack2(b);
    return b;
}


