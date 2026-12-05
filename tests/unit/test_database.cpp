#include "lcc/services/Database.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace lcc::detail {

struct DatabaseTestAccess {
    static Result<void> openWithMigrations(Database& db, std::span<const SchemaMigration> migrations) {
        return db.openWithMigrations(migrations);
    }

    static void setFileOps(Database& db, DatabaseFileOps ops) {
        db.setFileOpsForTesting(std::move(ops));
    }

    static const std::vector<SchemaMigration>& builtinMigrations() {
        return Database::builtinMigrations();
    }
};

} // namespace lcc::detail

namespace {

std::atomic<uint64_t> g_tempCounter{0};

std::filesystem::path makeUniqueTempDir(const std::wstring& prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto seq = g_tempCounter.fetch_add(1, std::memory_order_relaxed);
    auto dir = std::filesystem::temp_directory_path() /
               (prefix + L"_" + std::to_wstring(stamp) + L"_" + std::to_wstring(seq));
    std::filesystem::create_directories(dir);
    return dir;
}

struct TempDirGuard {
    std::filesystem::path path;

    explicit TempDirGuard(const std::wstring& prefix) : path(makeUniqueTempDir(prefix)) {}

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void writeBytes(const std::filesystem::path& filePath, std::string_view bytes) {
    std::filesystem::create_directories(filePath.parent_path());
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.is_open());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    ASSERT_TRUE(out.good());
}

std::string readBytes(const std::filesystem::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    EXPECT_TRUE(in.is_open());
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::filesystem::path withSuffix(const std::filesystem::path& base, const wchar_t* suffix) {
    auto p = base;
    p += suffix;
    return p;
}

} // namespace

TEST(DatabaseTest, OpenCreatesMissingDirectoryInitialSchemaAndPragmas) {
    TempDirGuard temp(L"lcc_db_fresh");
    const auto dbPath = temp.path / L"nested" / L"data" / L"lcc.db";

    lcc::Database db(dbPath);
    EXPECT_FALSE(db.isOpen());

    auto openRes = db.open();
    ASSERT_TRUE(openRes.hasValue()) << openRes.error().message << " | " << openRes.error().context;
    EXPECT_TRUE(db.isOpen());
    EXPECT_FALSE(db.recoveredFromCorrupt());
    EXPECT_EQ(db.schemaVersion(), lcc::Database::kCurrentSchemaVersion);
    EXPECT_TRUE(std::filesystem::exists(dbPath));

    auto statusRes = db.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue()) << statusRes.error().message;
    const auto& status = statusRes.value();

    EXPECT_EQ(status.journalMode, "wal");
    EXPECT_EQ(status.synchronous, 1); // NORMAL == 1
    EXPECT_TRUE(status.foreignKeys);
    EXPECT_EQ(status.busyTimeoutMs, lcc::Database::kDefaultBusyTimeoutMs);
    EXPECT_EQ(status.schemaVersion, 1);
    EXPECT_EQ(status.userVersion, 1);

    const std::vector<std::string> expectedTables = {
        "audit_log",
        "game_sessions",
        "launcher_frecency",
        "pre_game_snapshot",
        "schema_version"
    };
    EXPECT_EQ(status.tables, expectedTables);
}

TEST(DatabaseTest, CloseIsIdempotentAndReopenPreservesSchema) {
    TempDirGuard temp(L"lcc_db_reopen");
    const auto dbPath = temp.path / L"lcc.db";

    {
        lcc::Database db(dbPath);
        ASSERT_TRUE(db.open().hasValue());
        db.close();
        EXPECT_FALSE(db.isOpen());

        db.close();
        EXPECT_FALSE(db.isOpen());

        auto closedStatus = db.inspectStatus();
        EXPECT_FALSE(closedStatus.hasValue());
        EXPECT_EQ(closedStatus.error().code, lcc::ErrorCode::StorageError);
    }

    lcc::Database reopened(dbPath);
    auto reopenRes = reopened.open();
    ASSERT_TRUE(reopenRes.hasValue()) << reopenRes.error().message;
    EXPECT_TRUE(reopened.isOpen());
    EXPECT_FALSE(reopened.recoveredFromCorrupt());
    EXPECT_EQ(reopened.schemaVersion(), 1);
}

TEST(DatabaseTest, SupportsWindowsUnicodeCyrillicPaths) {
    TempDirGuard temp(L"lcc_db_unicode");
    const auto unicodePath = temp.path / L"Користувач_Їжак_Європа" / L"дані" / L"база_lcc.db";

    lcc::Database db(unicodePath);
    auto openRes = db.open();
    ASSERT_TRUE(openRes.hasValue()) << openRes.error().message << " | " << openRes.error().context;
    EXPECT_TRUE(std::filesystem::exists(unicodePath));

    auto statusRes = db.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_EQ(statusRes.value().journalMode, "wal");
    EXPECT_EQ(statusRes.value().schemaVersion, 1);
}

TEST(DatabaseTest, EmptyPathReturnsInvalidArgument) {
    lcc::Database db(std::filesystem::path{});
    auto res = db.open();
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_FALSE(db.isOpen());
}

TEST(DatabaseTest, MigrationUpgradesFromOlderVersionAtomically) {
    TempDirGuard temp(L"lcc_db_migrate_v2");
    const auto dbPath = temp.path / L"lcc.db";

    {
        lcc::Database dbV1(dbPath);
        ASSERT_TRUE(dbV1.open().hasValue());
        EXPECT_EQ(dbV1.schemaVersion(), 1);
    }

    auto migrations = lcc::detail::DatabaseTestAccess::builtinMigrations();
    migrations.push_back(lcc::SchemaMigration{
        2,
        "Add synthetic test_meta table",
        {
            "CREATE TABLE test_meta (key TEXT PRIMARY KEY, val TEXT NOT NULL);",
            "INSERT INTO test_meta (key, val) VALUES ('migrated', 'yes');"
        }
    });

    lcc::Database dbV2(dbPath);
    auto res = lcc::detail::DatabaseTestAccess::openWithMigrations(dbV2, migrations);
    ASSERT_TRUE(res.hasValue()) << res.error().message << " | " << res.error().context;
    EXPECT_EQ(dbV2.schemaVersion(), 2);

    auto statusRes = dbV2.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_EQ(statusRes.value().schemaVersion, 2);
    EXPECT_EQ(statusRes.value().userVersion, 2);
    EXPECT_NE(
        std::find(statusRes.value().tables.begin(), statusRes.value().tables.end(), "test_meta"),
        statusRes.value().tables.end());
}

TEST(DatabaseTest, FailingMigrationRollsBackTransactionAndPreservesSqliteError) {
    TempDirGuard temp(L"lcc_db_migrate_rollback");
    const auto dbPath = temp.path / L"lcc.db";

    {
        lcc::Database dbV1(dbPath);
        ASSERT_TRUE(dbV1.open().hasValue());
    }

    auto migrations = lcc::detail::DatabaseTestAccess::builtinMigrations();
    migrations.push_back(lcc::SchemaMigration{
        2,
        "Broken v2 migration to verify rollback",
        {
            "CREATE TABLE should_be_rolled_back (id INTEGER PRIMARY KEY);",
            "THIS IS NOT VALID SQL SYNTAX;"
        }
    });

    {
        lcc::Database dbFail(dbPath);
        auto res = lcc::detail::DatabaseTestAccess::openWithMigrations(dbFail, migrations);
        ASSERT_FALSE(res.hasValue());
        EXPECT_FALSE(dbFail.isOpen());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::StorageError);
        EXPECT_NE(res.error().context.find("sqlite_rc="), std::string::npos);
        EXPECT_NE(res.error().message.find("syntax error"), std::string::npos);
    }

    lcc::Database verifyV1(dbPath);
    ASSERT_TRUE(verifyV1.open().hasValue());
    EXPECT_FALSE(verifyV1.recoveredFromCorrupt());
    EXPECT_EQ(verifyV1.schemaVersion(), 1);

    auto statusRes = verifyV1.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_EQ(statusRes.value().schemaVersion, 1);
    EXPECT_EQ(statusRes.value().userVersion, 1);
    EXPECT_EQ(
        std::find(statusRes.value().tables.begin(), statusRes.value().tables.end(), "should_be_rolled_back"),
        statusRes.value().tables.end());
}

TEST(DatabaseTest, RejectsNewerUnsupportedSchemaVersionWithoutDestroyingDb) {
    TempDirGuard temp(L"lcc_db_future_schema");
    const auto dbPath = temp.path / L"lcc.db";

    auto migrations = lcc::detail::DatabaseTestAccess::builtinMigrations();
    migrations.push_back(lcc::SchemaMigration{
        2,
        "Future schema v2",
        {"CREATE TABLE future_table (id INTEGER PRIMARY KEY);"}
    });
    {
        lcc::Database dbV2(dbPath);
        ASSERT_TRUE(lcc::detail::DatabaseTestAccess::openWithMigrations(dbV2, migrations).hasValue());
        EXPECT_EQ(dbV2.schemaVersion(), 2);
    }

    lcc::Database dbV1(dbPath);
    auto res = dbV1.open();
    ASSERT_FALSE(res.hasValue());
    EXPECT_FALSE(dbV1.isOpen());
    EXPECT_FALSE(dbV1.recoveredFromCorrupt());
    EXPECT_TRUE(dbV1.lastCorruptBackupPath().empty());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(res.error().context.find("unsupported_future_schema"), std::string::npos);

    lcc::Database reopenV2(dbPath);
    ASSERT_TRUE(lcc::detail::DatabaseTestAccess::openWithMigrations(reopenV2, migrations).hasValue());
    EXPECT_EQ(reopenV2.schemaVersion(), 2);
}

TEST(DatabaseTest, CorruptDatabaseQuarantinesMainAndWalShmSidecarsIntoUniqueDirAndRecovers) {
    TempDirGuard temp(L"lcc_db_corrupt_sidecars");
    const auto dbPath = temp.path / L"lcc.db";
    const auto walPath = withSuffix(dbPath, L"-wal");
    const auto shmPath = withSuffix(dbPath, L"-shm");

    const std::string corruptMain = "NOT A VALID SQLITE DATABASE HEADER — CORRUPT PAYLOAD 001";
    const std::string corruptWal = "CORRUPT WAL SIDECAR BYTES";
    const std::string corruptShm = "CORRUPT SHM SIDECAR BYTES";

    writeBytes(dbPath, corruptMain);
    writeBytes(walPath, corruptWal);
    writeBytes(shmPath, corruptShm);

    lcc::Database db(dbPath);
    auto openRes = db.open();
    ASSERT_TRUE(openRes.hasValue()) << openRes.error().message << " | " << openRes.error().context;
    EXPECT_TRUE(db.isOpen());
    EXPECT_TRUE(db.recoveredFromCorrupt());
    EXPECT_EQ(db.schemaVersion(), 1);

    const auto backupDir = db.lastCorruptBackupPath();
    ASSERT_FALSE(backupDir.empty());
    ASSERT_TRUE(std::filesystem::is_directory(backupDir));
    ASSERT_TRUE(std::filesystem::exists(backupDir / L"lcc.db"));
    ASSERT_TRUE(std::filesystem::exists(backupDir / L"lcc.db-wal"));
    ASSERT_TRUE(std::filesystem::exists(backupDir / L"lcc.db-shm"));
    EXPECT_EQ(readBytes(backupDir / L"lcc.db"), corruptMain);
    EXPECT_EQ(readBytes(backupDir / L"lcc.db-wal"), corruptWal);
    EXPECT_EQ(readBytes(backupDir / L"lcc.db-shm"), corruptShm);

    auto statusRes = db.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_EQ(statusRes.value().journalMode, "wal");
    EXPECT_EQ(statusRes.value().schemaVersion, 1);
}

TEST(DatabaseTest, RepeatedCorruptionCreatesUniqueBackupDirsWithoutOverwritingPrevious) {
    TempDirGuard temp(L"lcc_db_corrupt_unique");
    const auto dbPath = temp.path / L"lcc.db";

    const std::string firstCorrupt = "FIRST CORRUPT DATABASE IMAGE";
    const std::string secondCorrupt = "SECOND CORRUPT DATABASE IMAGE";

    std::filesystem::path firstBackupDir;
    {
        writeBytes(dbPath, firstCorrupt);
        lcc::Database db(dbPath);
        ASSERT_TRUE(db.open().hasValue());
        ASSERT_TRUE(db.recoveredFromCorrupt());
        firstBackupDir = db.lastCorruptBackupPath();
        db.close();
    }

    std::filesystem::path secondBackupDir;
    {
        writeBytes(dbPath, secondCorrupt);
        lcc::Database db(dbPath);
        ASSERT_TRUE(db.open().hasValue());
        ASSERT_TRUE(db.recoveredFromCorrupt());
        secondBackupDir = db.lastCorruptBackupPath();
        db.close();
    }

    EXPECT_NE(firstBackupDir, secondBackupDir);
    ASSERT_TRUE(std::filesystem::is_directory(firstBackupDir));
    ASSERT_TRUE(std::filesystem::is_directory(secondBackupDir));
    EXPECT_EQ(readBytes(firstBackupDir / L"lcc.db"), firstCorrupt);
    EXPECT_EQ(readBytes(secondBackupDir / L"lcc.db"), secondCorrupt);
}

TEST(DatabaseTest, QuickCheckDetectsMidFilePageCorruptionAndRecovers) {
    TempDirGuard temp(L"lcc_db_midpage_corrupt");
    const auto dbPath = temp.path / L"lcc.db";

    {
        lcc::Database db(dbPath);
        ASSERT_TRUE(db.open().hasValue());
        db.close();
    }

    {
        std::fstream file(dbPath, std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(file.is_open());
        file.seekp(0, std::ios::end);
        ASSERT_GT(file.tellp(), 4096);

        std::string garbage(2048, '\xFF');
        file.seekp(4096, std::ios::beg);
        file.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
        file.flush();
        ASSERT_TRUE(file.good());
    }

    lcc::Database recovered(dbPath);
    auto res = recovered.open();
    ASSERT_TRUE(res.hasValue()) << res.error().message << " | " << res.error().context;
    EXPECT_TRUE(recovered.isOpen());
    EXPECT_TRUE(recovered.recoveredFromCorrupt());
    ASSERT_TRUE(std::filesystem::exists(recovered.lastCorruptBackupPath() / L"lcc.db"));

    auto statusRes = recovered.inspectStatus();
    ASSERT_TRUE(statusRes.hasValue());
    EXPECT_EQ(statusRes.value().schemaVersion, 1);
    EXPECT_EQ(statusRes.value().journalMode, "wal");
}

// --- R1 / R2 / R3 Deterministic Fault-Injection Recovery Tests ---

TEST(DatabaseTest, QuarantineRollsBackMainWhenWalMoveFails) {
    TempDirGuard temp(L"lcc_db_rb_wal_fail");
    const auto dbPath = temp.path / L"lcc.db";
    const auto walPath = withSuffix(dbPath, L"-wal");
    const auto shmPath = withSuffix(dbPath, L"-shm");

    const std::string corruptMain = "CORRUPT MAIN DATA FOR WAL-FAIL TEST";
    const std::string corruptWal = "CORRUPT WAL DATA FOR WAL-FAIL TEST";
    const std::string corruptShm = "CORRUPT SHM DATA FOR WAL-FAIL TEST";
    writeBytes(dbPath, corruptMain);
    writeBytes(walPath, corruptWal);
    writeBytes(shmPath, corruptShm);

    lcc::Database db(dbPath);
    lcc::detail::DatabaseFileOps ops;
    ops.rename = [&](const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
        if (from == walPath) {
            ec = std::make_error_code(std::errc::permission_denied);
            return;
        }
        std::filesystem::rename(from, to, ec);
    };
    lcc::detail::DatabaseTestAccess::setFileOps(db, std::move(ops));

    auto res = db.open();
    ASSERT_FALSE(res.hasValue());
    EXPECT_FALSE(db.isOpen());
    EXPECT_FALSE(db.recoveredFromCorrupt());
    EXPECT_TRUE(db.lastCorruptBackupPath().empty());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(res.error().message.find("WAL"), std::string::npos);
    EXPECT_NE(res.error().context.find("rollback=succeeded"), std::string::npos);

    // Main file must be rolled back to its original path and all sidecars preserved intact.
    ASSERT_TRUE(std::filesystem::exists(dbPath));
    ASSERT_TRUE(std::filesystem::exists(walPath));
    ASSERT_TRUE(std::filesystem::exists(shmPath));
    EXPECT_EQ(readBytes(dbPath), corruptMain);
    EXPECT_EQ(readBytes(walPath), corruptWal);
    EXPECT_EQ(readBytes(shmPath), corruptShm);

    // Retry after fault clears must recover cleanly and preserve all 3 files in backup dir.
    lcc::detail::DatabaseTestAccess::setFileOps(db, {});
    auto retryRes = db.open();
    ASSERT_TRUE(retryRes.hasValue()) << retryRes.error().message;
    EXPECT_TRUE(db.isOpen());
    EXPECT_TRUE(db.recoveredFromCorrupt());
    EXPECT_EQ(readBytes(db.lastCorruptBackupPath() / L"lcc.db"), corruptMain);
    EXPECT_EQ(readBytes(db.lastCorruptBackupPath() / L"lcc.db-wal"), corruptWal);
    EXPECT_EQ(readBytes(db.lastCorruptBackupPath() / L"lcc.db-shm"), corruptShm);
}

TEST(DatabaseTest, QuarantineRollsBackWalAndMainInReverseOrderWhenShmMoveFails) {
    TempDirGuard temp(L"lcc_db_rb_shm_fail");
    const auto dbPath = temp.path / L"lcc.db";
    const auto walPath = withSuffix(dbPath, L"-wal");
    const auto shmPath = withSuffix(dbPath, L"-shm");

    const std::string corruptMain = "CORRUPT MAIN DATA FOR SHM-FAIL TEST";
    const std::string corruptWal = "CORRUPT WAL DATA FOR SHM-FAIL TEST";
    const std::string corruptShm = "CORRUPT SHM DATA FOR SHM-FAIL TEST";
    writeBytes(dbPath, corruptMain);
    writeBytes(walPath, corruptWal);
    writeBytes(shmPath, corruptShm);

    std::vector<std::wstring> rollbackTargets;

    lcc::Database db(dbPath);
    lcc::detail::DatabaseFileOps ops;
    ops.rename = [&](const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
        if (from == shmPath) {
            ec = std::make_error_code(std::errc::permission_denied);
            return;
        }
        if (to == walPath || to == dbPath) {
            rollbackTargets.push_back(to.filename().wstring());
        }
        std::filesystem::rename(from, to, ec);
    };
    lcc::detail::DatabaseTestAccess::setFileOps(db, std::move(ops));

    auto res = db.open();
    ASSERT_FALSE(res.hasValue());
    EXPECT_FALSE(db.isOpen());
    EXPECT_FALSE(db.recoveredFromCorrupt());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(res.error().message.find("SHM"), std::string::npos);
    EXPECT_NE(res.error().context.find("rollback=succeeded"), std::string::npos);

    // Rollback order must restore -wal first, then main lcc.db.
    EXPECT_EQ(rollbackTargets, (std::vector<std::wstring>{L"lcc.db-wal", L"lcc.db"}));

    // All 3 original files must remain intact at their original locations.
    ASSERT_TRUE(std::filesystem::exists(dbPath));
    ASSERT_TRUE(std::filesystem::exists(walPath));
    ASSERT_TRUE(std::filesystem::exists(shmPath));
    EXPECT_EQ(readBytes(dbPath), corruptMain);
    EXPECT_EQ(readBytes(walPath), corruptWal);
    EXPECT_EQ(readBytes(shmPath), corruptShm);
}

TEST(DatabaseTest, RetryOpenRefusesToOverwriteOrphanedSidecarsAfterFailedRollback) {
    TempDirGuard temp(L"lcc_db_orphan_guard");
    const auto dbPath = temp.path / L"lcc.db";
    const auto walPath = withSuffix(dbPath, L"-wal");
    const auto shmPath = withSuffix(dbPath, L"-shm");

    const std::string corruptMain = "CORRUPT MAIN WITH FAILED ROLLBACK";
    const std::string corruptWal = "ORPHANED WAL THAT MUST NOT BE OVERWRITTEN";
    const std::string corruptShm = "ORPHANED SHM THAT MUST NOT BE OVERWRITTEN";
    writeBytes(dbPath, corruptMain);
    writeBytes(walPath, corruptWal);
    writeBytes(shmPath, corruptShm);

    // Fault injection: WAL move fails AND rollback of main DB back to dbPath ALSO fails.
    lcc::Database db(dbPath);
    lcc::detail::DatabaseFileOps ops;
    ops.rename = [&](const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
        if (from == walPath) {
            ec = std::make_error_code(std::errc::permission_denied);
            return;
        }
        if (to == dbPath) {
            ec = std::make_error_code(std::errc::device_or_resource_busy);
            return;
        }
        std::filesystem::rename(from, to, ec);
    };
    lcc::detail::DatabaseTestAccess::setFileOps(db, std::move(ops));

    auto firstRes = db.open();
    ASSERT_FALSE(firstRes.hasValue());
    EXPECT_FALSE(db.isOpen());
    EXPECT_FALSE(db.recoveredFromCorrupt());
    EXPECT_EQ(firstRes.error().code, lcc::ErrorCode::StorageError);
    // Must report both the original WAL failure and the rollback failure without hiding either.
    EXPECT_NE(firstRes.error().context.find("rollback_main_failed="), std::string::npos);
    EXPECT_NE(firstRes.error().context.find("rollback=incomplete"), std::string::npos);
    EXPECT_NE(firstRes.error().context.find("backup_dir="), std::string::npos);

    // Main DB is no longer at dbPath (preserved in backup dir), while -wal and -shm are orphaned.
    EXPECT_FALSE(std::filesystem::exists(dbPath));
    ASSERT_TRUE(std::filesystem::exists(walPath));
    ASSERT_TRUE(std::filesystem::exists(shmPath));

    // A subsequent open() (even on a brand-new Database instance with normal file ops)
    // MUST refuse to create a new DB over orphaned sidecars and must preserve them untouched.
    lcc::Database retryDb(dbPath);
    auto retryRes = retryDb.open();
    ASSERT_FALSE(retryRes.hasValue());
    EXPECT_FALSE(retryDb.isOpen());
    EXPECT_FALSE(retryDb.recoveredFromCorrupt());
    EXPECT_EQ(retryRes.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(retryRes.error().context.find("orphaned_sidecar_files"), std::string::npos);

    EXPECT_FALSE(std::filesystem::exists(dbPath));
    EXPECT_EQ(readBytes(walPath), corruptWal);
    EXPECT_EQ(readBytes(shmPath), corruptShm);
}

TEST(DatabaseTest, ConcurrentBackupNameCollisionNeverOverwritesExistingBackup) {
    TempDirGuard temp(L"lcc_db_collision");
    const auto dbPath = temp.path / L"lcc.db";
    const std::string corruptMain = "CORRUPT MAIN WITH CONCURRENT COLLISION";
    writeBytes(dbPath, corruptMain);

    std::filesystem::path collidingDir;
    int createAttempts = 0;

    lcc::Database db(dbPath);
    lcc::detail::DatabaseFileOps ops;
    ops.createDirectory = [&](const std::filesystem::path& dir, std::error_code& ec) -> bool {
        if (createAttempts++ == 0) {
            // Simulate another process winning the race for attempt 0 right before our call.
            std::filesystem::create_directory(dir, ec);
            EXPECT_FALSE(ec);
            writeBytes(dir / L"sentinel.txt", "PRE-EXISTING CONCURRENT BACKUP");
            collidingDir = dir;
            // Calling create_directory again on an existing directory returns false with !ec.
            return std::filesystem::create_directory(dir, ec);
        }
        return std::filesystem::create_directory(dir, ec);
    };
    lcc::detail::DatabaseTestAccess::setFileOps(db, std::move(ops));

    auto res = db.open();
    ASSERT_TRUE(res.hasValue()) << res.error().message << " | " << res.error().context;
    EXPECT_TRUE(db.isOpen());
    EXPECT_TRUE(db.recoveredFromCorrupt());
    EXPECT_GE(createAttempts, 2);

    const auto reservedDir = db.lastCorruptBackupPath();
    EXPECT_NE(reservedDir, collidingDir);

    // The colliding backup directory and its contents must remain 100% untouched.
    ASSERT_TRUE(std::filesystem::exists(collidingDir / L"sentinel.txt"));
    EXPECT_EQ(readBytes(collidingDir / L"sentinel.txt"), "PRE-EXISTING CONCURRENT BACKUP");
    EXPECT_FALSE(std::filesystem::exists(collidingDir / L"lcc.db"));

    // Our corrupt DB was safely moved to the newly reserved sequence directory.
    ASSERT_TRUE(std::filesystem::exists(reservedDir / L"lcc.db"));
    EXPECT_EQ(readBytes(reservedDir / L"lcc.db"), corruptMain);
}

TEST(DatabaseTest, RecreateFailureAfterQuarantineExposesBackupPathAndDoesNotClaimSuccess) {
    TempDirGuard temp(L"lcc_db_recreate_fail");
    const auto dbPath = temp.path / L"lcc.db";
    const auto walPath = withSuffix(dbPath, L"-wal");
    const auto shmPath = withSuffix(dbPath, L"-shm");

    const std::string corruptMain = "CORRUPT MAIN FOR RECREATE FAILURE";
    const std::string corruptWal = "CORRUPT WAL FOR RECREATE FAILURE";
    const std::string corruptShm = "CORRUPT SHM FOR RECREATE FAILURE";
    writeBytes(dbPath, corruptMain);
    writeBytes(walPath, corruptWal);
    writeBytes(shmPath, corruptShm);

    // Use a broken v1 migration so quarantine succeeds, then fresh DB recreation fails.
    const std::vector<lcc::SchemaMigration> brokenMigrations = {
        lcc::SchemaMigration{
            1,
            "Deliberately failing v1 migration",
            {"THIS IS INVALID SQL FOR RECREATE FAILURE TEST;"}
        }
    };

    lcc::Database db(dbPath);
    auto res = lcc::detail::DatabaseTestAccess::openWithMigrations(db, brokenMigrations);
    ASSERT_FALSE(res.hasValue());
    EXPECT_FALSE(db.isOpen());
    EXPECT_FALSE(db.recoveredFromCorrupt());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::StorageError);

    // Backup directory must still be reported via lastCorruptBackupPath() and Error::context.
    const auto backupDir = db.lastCorruptBackupPath();
    ASSERT_FALSE(backupDir.empty());
    EXPECT_NE(res.error().context.find("backup_path="), std::string::npos);

    ASSERT_TRUE(std::filesystem::is_directory(backupDir));
    EXPECT_EQ(readBytes(backupDir / L"lcc.db"), corruptMain);
    EXPECT_EQ(readBytes(backupDir / L"lcc.db-wal"), corruptWal);
    EXPECT_EQ(readBytes(backupDir / L"lcc.db-shm"), corruptShm);
}

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    testing::InitGoogleMock(&argc, argv);
    return RUN_ALL_TESTS();
}
