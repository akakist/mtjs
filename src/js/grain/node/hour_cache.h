#pragma once
// HourCache — content-addressed кеш на отдельном rocksdb::DB.
// Ключ = хеш объекта, значение = тело. Семейства столбцов — часовые бакеты
// с именем unixtime/3600 (просто число, без префикса).
// Чтение: текущий час, затем предыдущие (keep штук). Старые бакеты дропаются.
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/cache.h>
#include <rocksdb/table.h>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <stdexcept>
#include <sys/stat.h>
#include "commonError.h"
#include "time_types.h"

class HourCache
{
public:
    ~HourCache() { close(); }

    // keep_hours: сколько последних часов держать (смотрим в текущем и предыдущих).
    void open(const std::string &path_, int keep_hours = 3)
    {
        close();
        path = path_;
        keep = keep_hours;

        // На одну ноду приходится две БД (state + этот кеш), поэтому лимиты
        // на один HourCache должны быть небольшими. Block cache общий на все CF.
        rocksdb::Options opt;
        opt.create_if_missing = true;
        opt.create_missing_column_families = true;
        opt.max_open_files = 64;
        opt.max_background_jobs = 1;

        rocksdb::LRUCacheOptions cache_opts;
        cache_opts.capacity = 8 * 1024 * 1024;
        cache_opts.num_shard_bits = 4;
        block_cache = rocksdb::NewLRUCache(cache_opts);

        // собираем существующие семейства
        std::vector<std::string> names;
        // На ещё не созданной БД ListColumnFamilies возвращает IOError (нет CURRENT),
        // поэтому сначала проверяем, что каталог существует.
        struct stat st;
        if (::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
        {
            rocksdb::Status s = rocksdb::DB::ListColumnFamilies(rocksdb::DBOptions(opt), path, &names);
            if (!s.ok() && !s.IsNotFound())
                throw CommonError("HourCache open list %s", s.ToString().c_str());
        }

        auto cf_opts = make_cf_options();
        std::vector<rocksdb::ColumnFamilyDescriptor> desc;
        desc.push_back(rocksdb::ColumnFamilyDescriptor(rocksdb::kDefaultColumnFamilyName, cf_opts));
        std::vector<std::string> numeric_names;
        for (auto &n : names)
        {
            if (n == rocksdb::kDefaultColumnFamilyName) continue;
            // только числовые имена (это часовые бакеты)
            try { std::stoll(n); } catch (...) { continue; }
            numeric_names.push_back(n);
            desc.push_back(rocksdb::ColumnFamilyDescriptor(n, cf_opts));
        }
        // Permanent (INFINITE) family: never dropped by cleanup().  It stores
        // own votes / abort records that must survive restarts.
        desc.push_back(rocksdb::ColumnFamilyDescriptor("infinite", cf_opts));

        std::vector<rocksdb::ColumnFamilyHandle*> handles;
        rocksdb::Status s = rocksdb::DB::Open(rocksdb::DBOptions(opt), path, desc, &handles, &db);
        if (!s.ok())
            throw CommonError("HourCache open %s", s.ToString().c_str());

        for (auto *h : handles)
        {
            if (h->GetName() == rocksdb::kDefaultColumnFamilyName)
            { default_cf = h; continue; }
            if (h->GetName() == "infinite")
            { infinite_cf = h; continue; }
            // только числовые имена (часовые бакеты), default уже отложен
            cfs.emplace(std::stoll(h->GetName()), h);
        }
        if (!default_cf || !infinite_cf)
            throw CommonError("HourCache: missing default/infinite cf");

        hour(now_hour(), true);   // убедиться, что текущий час есть
    }

    void close()
    {
        for (auto &z : cfs) delete z.second;
        cfs.clear();
        delete infinite_cf;
        infinite_cf = nullptr;
        default_cf = nullptr;
        delete db;
        db = nullptr;
        block_cache.reset();
    }

    void put(const std::string &hash, const std::string &body)
    {
        auto *cf = hour(now_hour(), true);
        rocksdb::Status s = db->Put(rocksdb::WriteOptions(), cf, hash, body);
        if (!s.ok()) throw CommonError("HourCache put %s", s.ToString().c_str());
    }

    // Permanent store (INFINITE).  No cleanup; used for own vote records.
    void put_inf(const std::string &key, const std::string &body)
    {
        if (!infinite_cf)
            throw CommonError("HourCache: infinite cf not open");
        rocksdb::Status s = db->Put(rocksdb::WriteOptions(), infinite_cf, key, body);
        if (!s.ok()) throw CommonError("HourCache put_inf %s", s.ToString().c_str());
    }
    bool get_inf(const std::string &key, std::string &body)
    {
        if (!infinite_cf)
            return false;
        return db->Get(rocksdb::ReadOptions(), infinite_cf, key, &body).ok();
    }
    void erase_inf(const std::string &key)
    {
        if (!infinite_cf)
            return;
        rocksdb::Status s = db->Delete(rocksdb::WriteOptions(), infinite_cf, key);
        (void)s;
    }

    bool get(const std::string &hash, std::string &body)
    {
        const int64_t h = now_hour();
        for (int i = 0; i < keep; i++)
        {
            auto *cf = hour(h - i, false);
            if (!cf) continue;
            if (db->Get(rocksdb::ReadOptions(), cf, hash, &body).ok())
                return true;
        }
        return false;
    }

    // Pin support: the current bucket already holds a current copy.
    bool get_current(const std::string &hash, std::string &body)
    {
        auto *cf = hour(now_hour(), false);
        if (!cf) return false;
        return db->Get(rocksdb::ReadOptions(), cf, hash, &body).ok();
    }

    // Pin support: look in every open bucket, including those already older
    // than keep (a node may have been offline while the clock moved).
    bool get_any(const std::string &hash, std::string &body)
    {
        for (auto &z : cfs)
            if (db->Get(rocksdb::ReadOptions(), z.second, hash, &body).ok())
                return true;
        return false;
    }

    // удалить объект из всех открытых бакетов (точечная чистка по известному хешу)
    void erase(const std::string &hash)
    {
        for (auto &z : cfs)
        {
            rocksdb::Status s = db->Delete(rocksdb::WriteOptions(), z.second, hash);
            (void)s;
        }
    }

    // дропает бакеты старше keep
    void cleanup()
    {
        const int64_t h = now_hour();
        const int64_t oldest = h - keep + 1;
        std::vector<int64_t> del;
        for (auto &z : cfs)
            if (z.first < oldest) del.push_back(z.first);
        for (auto id : del)
        {
            auto *cf = cfs[id];
            db->DropColumnFamily(cf);
            delete cf;
            cfs.erase(id);
        }
    }

    bool opened() const { return db != nullptr; }
    size_t cf_count() const { return cfs.size(); }
    bool get_property(const char* name, std::string& out) const
    {
        if (!db) return false;
        return db->GetProperty(name, &out);
    }

private:
    rocksdb::ColumnFamilyOptions make_cf_options() const
    {
        rocksdb::ColumnFamilyOptions o;
        o.write_buffer_size = 8 * 1024 * 1024;
        o.max_write_buffer_number = 2;
        o.min_write_buffer_number_to_merge = 1;
        rocksdb::BlockBasedTableOptions table_opts;
        table_opts.block_cache = block_cache;
        o.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_opts));
        return o;
    }

    int64_t now_hour() const
    {
        return (int64_t)time(nullptr) / 3600;
    }

    rocksdb::ColumnFamilyHandle *hour(int64_t id, bool create)
    {
        auto it = cfs.find(id);
        if (it != cfs.end()) return it->second;
        if (!create) return nullptr;
        rocksdb::ColumnFamilyHandle *h = nullptr;
        rocksdb::Status s = db->CreateColumnFamily(make_cf_options(),
                                                   std::to_string(id), &h);
        if (!s.ok()) throw CommonError("HourCache create cf %lld: %s", (long long)id, s.ToString().c_str());
        cfs[id] = h;
        return h;
    }

    std::string path;
    int keep = 3;
    rocksdb::DB *db = nullptr;
    rocksdb::ColumnFamilyHandle *default_cf = nullptr;
    rocksdb::ColumnFamilyHandle *infinite_cf = nullptr;
    std::map<int64_t, rocksdb::ColumnFamilyHandle*> cfs;
    std::shared_ptr<rocksdb::Cache> block_cache;
};
