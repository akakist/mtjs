#pragma once
#include "IDatabase.h"
#include <iostream>
#include <ctime>
#include <filesystem>
#include <rocksdb/db.h>
#include <rocksdb/options.h>
#include <rocksdb/write_batch.h>
#include <rocksdb/table.h>
#include <rocksdb/filter_policy.h>
struct CDatabaseRocksdb: public IDatabase
{

    CDatabaseRocksdb(const std::string& _db_name):db_name(_db_name)
    {
        {
            std::error_code ec;
            auto parent = std::filesystem::path(db_name).parent_path();
            if (!parent.empty()) std::filesystem::create_directories(parent, ec);
        }

        // Восстановленная рабочая конфигурация state-БД (888c460, ноябрь):
        // 256 МБ × 6 memtables, block cache 256 МБ. HourCache рядом
        // ограничен отдельно.
        rocksdb::Options options;
        options.create_if_missing = true;

        options.write_buffer_size = 256 * 1024 * 1024;
        options.max_write_buffer_number = 6;
        options.min_write_buffer_number_to_merge = 2;

        rocksdb::LRUCacheOptions cache_opts;
        cache_opts.capacity = 256 * 1024 * 1024;
        cache_opts.num_shard_bits = 4;
        std::shared_ptr<rocksdb::Cache> block_cache = rocksdb::NewLRUCache(cache_opts);

        rocksdb::BlockBasedTableOptions table_opts;
        table_opts.block_cache = block_cache;
        table_opts.filter_policy.reset(rocksdb::NewBloomFilterPolicy(10, false));
        options.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_opts));

        options.max_total_wal_size = 512 * 1024 * 1024;
        options.level0_file_num_compaction_trigger = 32;
        options.level0_slowdown_writes_trigger = 64;
        options.level0_stop_writes_trigger = 96;
        options.target_file_size_base = 128 * 1024 * 1024;
        options.optimize_filters_for_hits = true;
        options.compaction_pri = rocksdb::kMinOverlappingRatio;
        options.max_background_jobs = 12;
        options.max_background_compactions = 6;
        options.max_background_flushes = 4;



        rocksdb::Status status;
        // RocksDB 10 changed DB::Open to accept std::unique_ptr<DB>*.
        // Keep the internal raw pointer for compatibility with older releases.
#if ROCKSDB_MAJOR >= 10
        std::unique_ptr<rocksdb::DB> opened_db;
        status = rocksdb::DB::Open(options, db_name, &opened_db);
        db_ptr = opened_db.release();
#else
        status = rocksdb::DB::Open(options, db_name, &db_ptr);
#endif

        if (!status.ok()) {
            std::cerr << "Не удалось открыть RocksDB: " << status.ToString() << std::endl;
            exit(1);
        }



    }
    rocksdb::DB* db_ptr = nullptr;

    std::string db_name;

    std::string getDbName() override
    {
        return db_name;
    }


int write_granules_batch(const _db_to_save &v) override
{
    rocksdb::WriteOptions wo;
    wo.disableWAL = false;   // WAL есть (durable при падении процесса)
    wo.sync = false;         // не fsync (быстро)

    // Один WriteBatch на весь блок: RocksDB публикует его атомарно.
    // Раньше батч резался на куски по 10000 клеток; падение между ними
    // оставляло в БД часть состояния при уже сдвинутом prev_block.
    rocksdb::WriteBatch batch;
    for (const auto& key : v.erases) batch.Delete(key);
    for (const auto& [key, data] : v.cells) batch.Put(key, data);
    if (batch.Count() == 0) return 0;

    auto s = db_ptr->Write(wo, &batch);
    if (!s.ok()) {
        std::cerr << "write batch: " << s.ToString() << "\n";
        return 1;
    }
    return 0;
}


/// Удаление гранул батчем
    bool delete_granules_batch(rocksdb::DB* db, const std::vector<std::string>& keys) {
        rocksdb::WriteBatch batch;

        for (const auto& key : keys) {
            batch.Delete(key);
        }

        rocksdb::Status status = db->Write(rocksdb::WriteOptions(), &batch);

        if (!status.ok()) {
            std::cerr << "Ошибка удаления батча: " << status.ToString() << std::endl;
            return 1;
        }

        return 0;
    }

    int getGranule(const std::string& k, std::string* v) override
    {

        rocksdb::Status status = db_ptr->Get(rocksdb::ReadOptions(), k, v);

        if (status.ok()) {
            return 0;
        } else if (status.IsNotFound()) {
            return 1;
        } else {
            std::cerr << "Ошибка чтения гранулы: " << status.ToString() << std::endl;
            return false;
        }
        return 0;
    }
    int eraseGranule(const std::string& k) override {
        auto s = db_ptr->Delete(rocksdb::WriteOptions(), k);
        return s.ok() ? 0 : 1;
    }    
    ~CDatabaseRocksdb() {
        if (db_ptr) {
            delete db_ptr;
            db_ptr = nullptr;
        }
    }


};