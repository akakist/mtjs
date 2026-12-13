#pragma once
#include "cellable.h"
#include "md_Base.h"
struct bc_md:  public data_base
{

    bc_md(Cellable *p):data_base(hsh::bc_md,p) {}
    REF_getter<MsgData::Base> container = nullptr;
    size_t size() const
    {

        return  0;
    }
    void pack(outBuffer&b) const final
    {
        data_base::pack(b);
        b<<1;
        b<<container;

    }
    void unpack(inBuffer&b) final
    {
        data_base::unpack(b);
        auto v=b.get_PN();
        b>>container;

    }
};
