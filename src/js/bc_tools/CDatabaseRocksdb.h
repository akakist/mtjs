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

        rocksdb::Options options;
        options.create_if_missing = true;
        // rocksdb::Options options;

        // 1. Memtable (буфер записи) — минимизируем
        options.write_buffer_size = 128 * 1024 * 1024; // 16 MB (вместо 64 MB)
        options.max_write_buffer_number = 2; // Максимум 2 memtable = 32 MB

        // 2. Block cache (кэш чтения) — основной потребитель
        rocksdb::LRUCacheOptions cache_opts;
        cache_opts.capacity = 256 * 1024 * 1024; // 256 MB (вместо 512 MB)
        cache_opts.num_shard_bits = 4; // Меньше шардов = меньше оверхед
        std::shared_ptr<rocksdb::Cache> block_cache = rocksdb::NewLRUCache(cache_opts);

        rocksdb::BlockBasedTableOptions table_opts;
        table_opts.block_cache = block_cache;
        table_opts.filter_policy.reset(rocksdb::NewBloomFilterPolicy(10, false)); // Bloom filter
        options.table_factory.reset(rocksdb::NewBlockBasedTableFactory(table_opts));

        // 3. WAL — минимизируем
        options.max_total_wal_size = 256 * 1024 * 1024; // 32 MB (вместо 128 MB)

        // 4. Compaction — агрессивнее сбрасываем на диск
        options.level0_file_num_compaction_trigger = 8; // Начинаем compaction раньше
        options.target_file_size_base = 64 * 1024 * 1024; // 32 MB файлы (вместо 64 MB)

        // 5. Дополнительные оптимизации для экономии памяти
        options.optimize_filters_for_hits = true; // Меньше памяти на фильтры
        options.compaction_pri = rocksdb::kMinOverlappingRatio; // Эффективнее compaction

////////////
// ── Memtable ──
options.write_buffer_size = 256 * 1024 * 1024;   // 128 MB (было 64)
options.max_write_buffer_number = 6;              // 6 memtable = 768 MB (было 384)
options.min_write_buffer_number_to_merge = 2;

// ── Block cache ──
cache_opts.capacity = 256 * 1024 * 1024;          // 256 MB (было 128)

// ── WAL ── (на диске, не память)
options.max_total_wal_size = 512 * 1024 * 1024;   // 512 MB (было 256)

// ── Compaction ──
options.level0_file_num_compaction_trigger = 32;   // было 24
options.level0_slowdown_writes_trigger = 64;       // было 48
options.level0_stop_writes_trigger = 96;           // было 72
options.target_file_size_base = 128 * 1024 * 1024; // 128 MB (было 64)

// ── Background ──
options.max_background_jobs = 12;                  // было 8
options.max_background_compactions = 6;            // было 4
options.max_background_flushes = 4;                // было 2
///////////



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
    const size_t CHUNK = 10000;

    rocksdb::WriteOptions wo;
    wo.disableWAL = false;   // WAL есть (durable при падении процесса)
    wo.sync = false;         // не fsync (быстро)

    size_t n = 0;
    rocksdb::WriteBatch batch;
    auto flush = [&]() -> bool {
        if (batch.Count() == 0) return true;
        auto s = db_ptr->Write(wo, &batch);
        if (!s.ok()) {
            std::cerr << "write batch: " << s.ToString() << "\n";
            return false;
        }
        batch.Clear();
        return true;
    };

    for (const auto& key : v.erases) {
        batch.Delete(key);
        if (++n % CHUNK == 0 && !flush()) return 1;
    }
    for (const auto& [key, data] : v.cells) {
        batch.Put(key, data);
        if (++n % CHUNK == 0 && !flush()) return 1;
    }
    return flush() ? 0 : 1;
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