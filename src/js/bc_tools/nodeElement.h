#pragma once
#include "blake2bHasher.h"
#include "NODE_id.h"
#include "i128.h"
struct NodeElement {
    NODE_id name;
    i128 stake_A;
    std::string ip;
    void hash(Blake2bHasher&h)
    {
        h.update(name.container);
        h.update(stake_A.str());
        h.update(ip);
    }
};
