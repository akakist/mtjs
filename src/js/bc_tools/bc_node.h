#pragma once
#include <optional>
#include "cellable.h"
#include "NODE_id.h"
#include "ADDRESS_id.h"
#include "blst_cp.h"
#include "nodeElement.h"
#include "i128.h"
struct bc_node: public data_base
{


    bc_node(Cellable *p):data_base(hsh::bc_node,p) {
    }
private:
    NODE_id name_;
    ADDRESS_id owner_address;
    // Ключи ноды по версиям: индекс = версия (последний — текущий, им и подписываем).
    // 0 = не наказана; иначе эпоха, за которую применён слеш (идемпотентность).
    int64_t slashed_epoch = 0;
    std::vector<blst_cpp::PublicKey> bls_keys;
    std::vector<std::string> ed_keys;
    blst_cpp::PublicKey bls_pk;    // == bls_keys.back()
    std::string ed_pk;             // == ed_keys.back()
    std::string ip;
    std::map<ADDRESS_id /*user*/, i128> stakes;
    bool enabled=true;
public:
    size_t size() const
    {
        
        size_t r=size_();
        r+=name_.container.size();
        r+=owner_address.addr.size();
        r+=48;
        r+=ed_pk.size();
        r+=ip.size();
        for(auto& z: stakes)
        {
            r+=z.first.addr.size();
            r+=sizeof(int64_t);
        }
        return r;
    }
    void setEnabled(bool _enabled)
    {
        
        enabled=_enabled;
    }
    bool isEnabled() const
    {
        
        return enabled;
    }
    int64_t get_slashed_epoch() const { return slashed_epoch; }
    void set_slashed_epoch(int64_t e) { slashed_epoch = e; }
    NodeElement getElement() const
    {
        NodeElement n;
        
        n.ip=ip;
        n.name=name_;
        n.stake_A=i128(0);
        for(auto &z: stakes)
        {
            n.stake_A+=z.second;
        }
        return n;
    }
    uint32_t bls_key_version() const { return bls_keys.empty()?0:(uint32_t)(bls_keys.size()-1); }
    size_t bls_keys_count() const { return bls_keys.size(); }
    const blst_cpp::PublicKey& get_bls_key(uint32_t v) const { return bls_keys.at(v); }
    /// keyId ключа по его публичному значению (для голосов и SlashEvidence).
    std::optional<uint32_t> find_bls_key_version(const blst_cpp::PublicKey& pk) const
    {
        const std::string want = pk.serialize();
        // Ищем с конца: latest-версия важнее, если один и тот же BLS-ключ
        // встречается в нескольких версиях (например, менялся только ed-ключ).
        for (size_t i = bls_keys.size(); i-- > 0; )
            if (bls_keys[i].serialize() == want)
                return (uint32_t)i;
        return std::nullopt;
    }
    std::string get_ed_key(uint32_t v) const { return ed_keys.at(v); }
    size_t ed_keys_count() const { return ed_keys.size(); }
    void add_keys(const blst_cpp::PublicKey& b, const std::string& e)
    {
        bls_keys.push_back(b); ed_keys.push_back(e);
        bls_pk=b; ed_pk=e;
    }
    std::string get_ed_pk() const
    {
        
        return ed_pk;
    }
    std::string get_ip() const
    {
        
        return ip;
    }
    void set_ip(const std::string& _ip)
    {
        
        ip=_ip;
    }
    ADDRESS_id get_owner() const
    {
        
        return owner_address;
    }
    std::string ip_port() const
    {
        
        return ip;
    }
    NODE_id getName() const
    {
        
        return name_;
    }
    i128 get_full_stake() const
    {
        i128 ret=i128(0);
        
        for(auto &z: stakes)
        {
            ret+=z.second;
        }
        return ret;
    }
    i128 get_user_stake(const ADDRESS_id& user) const
    {
        
        auto it = stakes.find(user);
        if (it != stakes.end())
        {
            return it->second;
        }
        return i128(0);
    }
    blst_cpp::PublicKey get_bls_pk() const
    {
        
        return bls_pk;
    }
    std::map<ADDRESS_id, i128> getStakes() const
    {
        
        return stakes;
    }
    void init(const NODE_id& name, const ADDRESS_id &_owner_address, const blst_cpp::PublicKey &_bls_pk,
              const std::string &_ed_pk, const std::string& _ip)
    {
        
        name_=name;
        owner_address=_owner_address;
        bls_pk=_bls_pk;
        ed_pk=_ed_pk;
        bls_keys.push_back(_bls_pk);
        ed_keys.push_back(_ed_pk);
        ip=_ip;
        enabled=true;
    }
    void add_stake(const ADDRESS_id& user, const int64_t &amount)
    {
        
        stakes[user]+=amount;
    }
    void sub_stake(const ADDRESS_id& user, const int64_t &amount)
    {
        
        stakes[user]-=amount;
    }
    /// Слэш: полностью сжечь стейк ноды (не возвращая стейкерам).
    /// Возвращает сожжённую сумму, чтобы вычесть её из total_stake.
    i128 burn_all_stake()
    {
        i128 total=get_full_stake();
        stakes.clear();
        return total;
    }


    void pack(outBuffer& o)  const final
    {
        data_base::pack(o);
        o<<1;
        o<<name_<<owner_address<<bls_pk<<ed_pk<<ip<<stakes<<enabled<<bls_keys<<ed_keys<<slashed_epoch;
    }
    void unpack(inBuffer& o) final
    {
        data_base::unpack(o);
        auto v=o.get_PN();

        o>>name_>>owner_address>>bls_pk>>ed_pk>>ip>>stakes>>enabled>>bls_keys>>ed_keys>>slashed_epoch;
    }

};
