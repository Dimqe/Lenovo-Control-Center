#include "lcc/services/Database.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/SqliteAuditRepository.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace lcc::detail {

struct DatabaseTestAccess {
    static Result<void> openWithMigrations(Database& db, std::span<const SchemaMigration> migrations) {
        return db.openWithMigrations(migrations);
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

struct RepoFixture {
    TempDirGuard temp;
    std::filesystem::path dbPath;
    std::shared_ptr<lcc::Database> db;
    std::unique_ptr<lcc::SqliteAuditRepository> repo;

    explicit RepoFixture(const std::wstring& prefix = L"lcc_audit_test")
        : temp(prefix)
        , dbPath(temp.path / L"lcc.db")
        , db(std::make_shared<lcc::Database>(dbPath))
        , repo(std::make_unique<lcc::SqliteAuditRepository>(db)) {
        auto res = db->open();
        EXPECT_TRUE(res.hasValue()) << (res.hasValue() ? "" : res.error().message + " | " + res.error().context);
    }
};

lcc::AuditEntry makePendingEntry(
    std::string module = "optimizer",
    std::string action = "startup.disable",
    std::string target = R"(HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ExampleApp)",
    int64_t timestampUtcMs = 1765000000000LL) {
    lcc::AuditEntry entry;
    entry.id = 0;
    entry.timestampUtcMs = timestampUtcMs;
    entry.module = std::move(module);
    entry.action = std::move(action);
    entry.target = std::move(target);
    entry.previousStateJson = R"({"enabled":true})";
    entry.newStateJson = R"({"enabled":false})";
    entry.elevated = false;
    entry.reversible = true;
    entry.rolledBack = false;
    entry.resultStatus = lcc::AuditResult::Pending;
    entry.errorMessage.clear();
    return entry;
}

void expectAuditEntriesEqual(const lcc::AuditEntry& actual, const lcc::AuditEntry& expected) {
    EXPECT_EQ(actual.id, expected.id);
    EXPECT_EQ(actual.timestampUtcMs, expected.timestampUtcMs);
    EXPECT_EQ(actual.module, expected.module);
    EXPECT_EQ(actual.action, expected.action);
    EXPECT_EQ(actual.target, expected.target);
    EXPECT_EQ(actual.previousStateJson, expected.previousStateJson);
    EXPECT_EQ(actual.newStateJson, expected.newStateJson);
    EXPECT_EQ(actual.elevated, expected.elevated);
    EXPECT_EQ(actual.reversible, expected.reversible);
    EXPECT_EQ(actual.rolledBack, expected.rolledBack);
    EXPECT_EQ(actual.resultStatus, expected.resultStatus);
    EXPECT_EQ(actual.errorMessage, expected.errorMessage);
}

} // namespace

// 1. Append full AuditEntry.
TEST(SqliteAuditRepositoryTest, AppendStoresFullAuditEntry) {
    RepoFixture f(L"lcc_audit_append_full");

    auto entry = makePendingEntry("optimizer", "setting.apply", "Win11.Transparency", 1765000001234LL);
    entry.previousStateJson = R"({"EnableTransparency":1})";
    entry.newStateJson = R"({"EnableTransparency":0})";
    entry.elevated = true;
    entry.reversible = true;
    entry.errorMessage = "preflight-note";

    auto idRes = f.repo->append(entry);
    ASSERT_TRUE(idRes.hasValue()) << idRes.error().message << " | " << idRes.error().context;
    EXPECT_GT(idRes.value(), 0);

    entry.id = idRes.value();
    auto findRes = f.repo->findById(entry.id);
    ASSERT_TRUE(findRes.hasValue()) << findRes.error().message;
    ASSERT_TRUE(findRes.value().has_value());
    expectAuditEntriesEqual(findRes.value().value(), entry);
}

// 2. Append creates Pending entry and forbids bypassing write-ahead Pending model.
TEST(SqliteAuditRepositoryTest, AppendCreatesPendingAndRejectsNonPendingBypass) {
    RepoFixture f(L"lcc_audit_pending_guard");

    auto pending = makePendingEntry();
    auto idRes = f.repo->append(pending);
    ASSERT_TRUE(idRes.hasValue());

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue());
    ASSERT_TRUE(foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::Pending);
    EXPECT_FALSE(foundRes.value()->rolledBack);

    // Attempt to bypass write-ahead Pending with every terminal status or invalid enum.
    const std::vector<lcc::AuditResult> forbiddenStatuses = {
        lcc::AuditResult::Success,
        lcc::AuditResult::PartialSuccess,
        lcc::AuditResult::Failed,
        lcc::AuditResult::Cancelled,
        lcc::AuditResult::SystemReboot,
        static_cast<lcc::AuditResult>(99)
    };
    for (lcc::AuditResult forbidden : forbiddenStatuses) {
        auto bad = makePendingEntry();
        bad.resultStatus = forbidden;
        auto res = f.repo->append(bad);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    }

    // Attempt to create a brand-new entry already marked rolledBack == true.
    {
        auto badRolledBack = makePendingEntry();
        badRolledBack.rolledBack = true;
        auto res = f.repo->append(badRolledBack);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    }

    // Empty module, empty action, negative id must all be rejected.
    {
        auto emptyModule = makePendingEntry("", "action.run");
        auto res = f.repo->append(emptyModule);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    }
    {
        auto emptyAction = makePendingEntry("optimizer", "");
        auto res = f.repo->append(emptyAction);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    }
    {
        auto negId = makePendingEntry();
        negId.id = -5;
        auto res = f.repo->append(negId);
        ASSERT_FALSE(res.hasValue());
        EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);
    }

    // Only the single valid Pending entry should exist.
    auto recentRes = f.repo->queryRecent(10, std::nullopt);
    ASSERT_TRUE(recentRes.hasValue());
    EXPECT_EQ(recentRes.value().size(), 1u);
}

// 3. Preservation of optional/empty fields, flags, and explicit IDs.
TEST(SqliteAuditRepositoryTest, PreservesOptionalAndEmptyFieldsAndExplicitId) {
    RepoFixture f(L"lcc_audit_optional_fields");

    lcc::AuditEntry minimal;
    minimal.id = 42;
    minimal.timestampUtcMs = 0;
    minimal.module = "processes";
    minimal.action = "process.terminate";
    minimal.target.clear();
    minimal.previousStateJson.clear();
    minimal.newStateJson.clear();
    minimal.elevated = false;
    minimal.reversible = false;
    minimal.rolledBack = false;
    minimal.resultStatus = lcc::AuditResult::Pending;
    minimal.errorMessage.clear();

    auto idRes = f.repo->append(minimal);
    ASSERT_TRUE(idRes.hasValue()) << idRes.error().message;
    EXPECT_EQ(idRes.value(), 42);

    auto foundRes = f.repo->findById(42);
    ASSERT_TRUE(foundRes.hasValue());
    ASSERT_TRUE(foundRes.value().has_value());
    expectAuditEntriesEqual(foundRes.value().value(), minimal);

    // Also test moduleFilter = std::nullopt vs populated moduleFilter.
    auto allRes = f.repo->queryRecent(10, std::nullopt);
    ASSERT_TRUE(allRes.hasValue());
    ASSERT_EQ(allRes.value().size(), 1u);

    auto matchedRes = f.repo->queryRecent(10, std::string_view("processes"));
    ASSERT_TRUE(matchedRes.hasValue());
    ASSERT_EQ(matchedRes.value().size(), 1u);

    auto unmatchedRes = f.repo->queryRecent(10, std::string_view("gaming"));
    ASSERT_TRUE(unmatchedRes.hasValue());
    EXPECT_TRUE(unmatchedRes.value().empty());
}

// 4. Preservation of UTF-8 / Unicode strings (Ukrainian Cyrillic, paths, JSON).
TEST(SqliteAuditRepositoryTest, PreservesUnicodeUtf8Strings) {
    RepoFixture f(L"lcc_audit_unicode");

    auto entry = makePendingEntry(
        "оптимізатор",
        "очищення.тимчасові",
        R"(C:\Користувачі\Петро\Документи\Ігри — Профіль №1\кеш.tmp)",
        1765000011111LL);
    entry.previousStateJson = R"({"шлях":"C:\\Дані\\Приклад","розмір":"128 МБ","статус":"активний"})";
    entry.newStateJson = R"({"видалено":true,"коментар":"Переміщено у Кошик — успішно"})";

    auto idRes = f.repo->append(entry);
    ASSERT_TRUE(idRes.hasValue()) << idRes.error().message;

    const std::string utf8Err = "Часткове завершення: файл «журнал_їжак_єґ.log» зайнятий іншим процесом";
    ASSERT_TRUE(f.repo->updateResult(idRes.value(), lcc::AuditResult::PartialSuccess, utf8Err).hasValue());

    entry.id = idRes.value();
    entry.resultStatus = lcc::AuditResult::PartialSuccess;
    entry.errorMessage = utf8Err;

    auto foundRes = f.repo->findById(entry.id);
    ASSERT_TRUE(foundRes.hasValue());
    ASSERT_TRUE(foundRes.value().has_value());
    expectAuditEntriesEqual(foundRes.value().value(), entry);

    auto filteredRes = f.repo->queryRecent(5, std::string_view("оптимізатор"));
    ASSERT_TRUE(filteredRes.hasValue());
    ASSERT_EQ(filteredRes.value().size(), 1u);
    expectAuditEntriesEqual(filteredRes.value()[0], entry);
}

// 5. findById returns complete entry.
TEST(SqliteAuditRepositoryTest, FindByIdReturnsFullEntry) {
    RepoFixture f(L"lcc_audit_find_ok");

    auto e1 = makePendingEntry("gaming", "profile.activate", "Cyberpunk2077.exe", 1000);
    auto e2 = makePendingEntry("automation", "powershell.run", "cleanup.ps1", 2000);
    e2.elevated = true;
    e2.reversible = false;
    e2.previousStateJson = R"({"profile":"default"})";
    e2.newStateJson = R"({"profile":"high_perf"})";

    auto id1 = f.repo->append(e1);
    auto id2 = f.repo->append(e2);
    ASSERT_TRUE(id1.hasValue());
    ASSERT_TRUE(id2.hasValue());
    ASSERT_TRUE(f.repo->updateResult(id2.value(), lcc::AuditResult::Success, "").hasValue());

    e2.id = id2.value();
    e2.resultStatus = lcc::AuditResult::Success;

    auto findRes = f.repo->findById(e2.id);
    ASSERT_TRUE(findRes.hasValue());
    ASSERT_TRUE(findRes.value().has_value());
    expectAuditEntriesEqual(findRes.value().value(), e2);
}

// 6. findById for non-existent ID and invalid ID.
TEST(SqliteAuditRepositoryTest, FindByIdMissingAndInvalidId) {
    RepoFixture f(L"lcc_audit_find_missing");

    auto missingRes = f.repo->findById(999999);
    ASSERT_TRUE(missingRes.hasValue());
    EXPECT_FALSE(missingRes.value().has_value());

    auto zeroRes = f.repo->findById(0);
    ASSERT_FALSE(zeroRes.hasValue());
    EXPECT_EQ(zeroRes.error().code, lcc::ErrorCode::InvalidArgument);

    auto negRes = f.repo->findById(-10);
    ASSERT_FALSE(negRes.hasValue());
    EXPECT_EQ(negRes.error().code, lcc::ErrorCode::InvalidArgument);
}

// 7. queryRecent returns entries in descending timestamp order and supports module filter.
TEST(SqliteAuditRepositoryTest, QueryRecentReturnsOrderedEntriesAndSupportsModuleFilter) {
    RepoFixture f(L"lcc_audit_query_order");

    auto idMid = f.repo->append(makePendingEntry("optimizer", "act.mid", "t2", 2000));
    auto idOld = f.repo->append(makePendingEntry("processes", "act.old", "t1", 1000));
    auto idNew = f.repo->append(makePendingEntry("optimizer", "act.new", "t3", 3000));
    ASSERT_TRUE(idMid.hasValue());
    ASSERT_TRUE(idOld.hasValue());
    ASSERT_TRUE(idNew.hasValue());

    auto allRes = f.repo->queryRecent(10, std::nullopt);
    ASSERT_TRUE(allRes.hasValue());
    ASSERT_EQ(allRes.value().size(), 3u);
    EXPECT_EQ(allRes.value()[0].id, idNew.value());
    EXPECT_EQ(allRes.value()[1].id, idMid.value());
    EXPECT_EQ(allRes.value()[2].id, idOld.value());

    auto optRes = f.repo->queryRecent(10, std::string_view("optimizer"));
    ASSERT_TRUE(optRes.hasValue());
    ASSERT_EQ(optRes.value().size(), 2u);
    EXPECT_EQ(optRes.value()[0].id, idNew.value());
    EXPECT_EQ(optRes.value()[1].id, idMid.value());
}

// 8. Deterministic ordering when timestamps are identical (timestamp_utc_ms DESC, id DESC).
TEST(SqliteAuditRepositoryTest, QueryRecentDeterministicOrderOnEqualTimestamps) {
    RepoFixture f(L"lcc_audit_equal_ts");

    constexpr int64_t kSameTs = 1765000055555LL;
    std::vector<int64_t> ids;
    for (int i = 0; i < 5; ++i) {
        auto idRes = f.repo->append(makePendingEntry("optimizer", "act." + std::to_string(i), "target", kSameTs));
        ASSERT_TRUE(idRes.hasValue());
        ids.push_back(idRes.value());
    }

    auto res = f.repo->queryRecent(10, std::nullopt);
    ASSERT_TRUE(res.hasValue());
    ASSERT_EQ(res.value().size(), 5u);

    for (size_t i = 0; i < 5; ++i) {
        EXPECT_EQ(res.value()[i].id, ids[4 - i]);
        EXPECT_EQ(res.value()[i].timestampUtcMs, kSameTs);
    }
}

// 9. queryRecent with zero and boundary limits.
TEST(SqliteAuditRepositoryTest, QueryRecentZeroAndBoundaryLimits) {
    RepoFixture f(L"lcc_audit_limits");

    auto id1 = f.repo->append(makePendingEntry("optimizer", "a1", "t1", 100));
    auto id2 = f.repo->append(makePendingEntry("optimizer", "a2", "t2", 200));
    auto id3 = f.repo->append(makePendingEntry("optimizer", "a3", "t3", 300));
    ASSERT_TRUE(id1.hasValue() && id2.hasValue() && id3.hasValue());

    // Zero limit -> empty result.
    auto zeroRes = f.repo->queryRecent(0, std::nullopt);
    ASSERT_TRUE(zeroRes.hasValue());
    EXPECT_TRUE(zeroRes.value().empty());

    // Limit == 1 -> newest single item.
    auto oneRes = f.repo->queryRecent(1, std::nullopt);
    ASSERT_TRUE(oneRes.hasValue());
    ASSERT_EQ(oneRes.value().size(), 1u);
    EXPECT_EQ(oneRes.value()[0].id, id3.value());

    // Limit == exact count.
    auto exactRes = f.repo->queryRecent(3, std::nullopt);
    ASSERT_TRUE(exactRes.hasValue());
    EXPECT_EQ(exactRes.value().size(), 3u);

    // Boundary limit == size_t::max() (clamped safely to INT64_MAX for SQLite bind).
    auto maxRes = f.repo->queryRecent(std::numeric_limits<size_t>::max(), std::nullopt);
    ASSERT_TRUE(maxRes.hasValue());
    ASSERT_EQ(maxRes.value().size(), 3u);
    EXPECT_EQ(maxRes.value()[0].id, id3.value());
    EXPECT_EQ(maxRes.value()[2].id, id1.value());
}

// 10. Pending -> Success.
TEST(SqliteAuditRepositoryTest, UpdateResultPendingToSuccess) {
    RepoFixture f(L"lcc_audit_to_success");

    auto idRes = f.repo->append(makePendingEntry());
    ASSERT_TRUE(idRes.hasValue());

    auto updRes = f.repo->updateResult(idRes.value(), lcc::AuditResult::Success, "");
    ASSERT_TRUE(updRes.hasValue()) << updRes.error().message;

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::Success);
    EXPECT_TRUE(foundRes.value()->errorMessage.empty());
}

// 11. Pending -> PartialSuccess.
TEST(SqliteAuditRepositoryTest, UpdateResultPendingToPartialSuccess) {
    RepoFixture f(L"lcc_audit_to_partial");

    auto idRes = f.repo->append(makePendingEntry("optimizer", "cleaner.purge_temp", "%TEMP%"));
    ASSERT_TRUE(idRes.hasValue());

    auto updRes = f.repo->updateResult(idRes.value(), lcc::AuditResult::PartialSuccess, "Skipped 2 locked files");
    ASSERT_TRUE(updRes.hasValue()) << updRes.error().message;

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::PartialSuccess);
    EXPECT_EQ(foundRes.value()->errorMessage, "Skipped 2 locked files");
}

// 12. Pending -> Failed.
TEST(SqliteAuditRepositoryTest, UpdateResultPendingToFailed) {
    RepoFixture f(L"lcc_audit_to_failed");

    auto idRes = f.repo->append(makePendingEntry("processes", "process.terminate_elevated", "pid:4242"));
    ASSERT_TRUE(idRes.hasValue());

    auto updRes = f.repo->updateResult(idRes.value(), lcc::AuditResult::Failed, "Helper disconnected (ERROR_BROKEN_PIPE)");
    ASSERT_TRUE(updRes.hasValue()) << updRes.error().message;

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::Failed);
    EXPECT_EQ(foundRes.value()->errorMessage, "Helper disconnected (ERROR_BROKEN_PIPE)");
}

// 13. Pending -> Cancelled.
TEST(SqliteAuditRepositoryTest, UpdateResultPendingToCancelled) {
    RepoFixture f(L"lcc_audit_to_cancelled");

    auto idRes = f.repo->append(makePendingEntry("optimizer", "startup.disable_hklm", "App"));
    ASSERT_TRUE(idRes.hasValue());

    auto updRes = f.repo->updateResult(idRes.value(), lcc::AuditResult::Cancelled, "User declined UAC prompt");
    ASSERT_TRUE(updRes.hasValue()) << updRes.error().message;

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::Cancelled);
    EXPECT_EQ(foundRes.value()->errorMessage, "User declined UAC prompt");
}

// 14. Pending -> SystemReboot.
TEST(SqliteAuditRepositoryTest, UpdateResultPendingToSystemReboot) {
    RepoFixture f(L"lcc_audit_to_reboot");

    auto idRes = f.repo->append(makePendingEntry("gaming", "profile.restore", "session:12"));
    ASSERT_TRUE(idRes.hasValue());

    auto updRes = f.repo->updateResult(idRes.value(), lcc::AuditResult::SystemReboot, "Interrupted by OS reboot");
    ASSERT_TRUE(updRes.hasValue()) << updRes.error().message;

    auto foundRes = f.repo->findById(idRes.value());
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::SystemReboot);
    EXPECT_EQ(foundRes.value()->errorMessage, "Interrupted by OS reboot");
}

// 15. Re-finalizing an already terminal entry is forbidden and preserves original data.
TEST(SqliteAuditRepositoryTest, UpdateResultRejectsReFinalizingTerminalEntry) {
    RepoFixture f(L"lcc_audit_no_refinalize");

    const std::vector<lcc::AuditResult> terminalStates = {
        lcc::AuditResult::Success,
        lcc::AuditResult::PartialSuccess,
        lcc::AuditResult::Failed,
        lcc::AuditResult::Cancelled,
        lcc::AuditResult::SystemReboot
    };

    for (lcc::AuditResult initialTerminal : terminalStates) {
        auto idRes = f.repo->append(makePendingEntry());
        ASSERT_TRUE(idRes.hasValue());
        const int64_t id = idRes.value();

        const std::string originalMsg = "original-" + std::to_string(static_cast<int>(initialTerminal));
        ASSERT_TRUE(f.repo->updateResult(id, initialTerminal, originalMsg).hasValue());

        // Attempt to overwrite with same or different terminal status.
        for (lcc::AuditResult nextTerminal : terminalStates) {
            auto retryRes = f.repo->updateResult(id, nextTerminal, "overwritten");
            ASSERT_FALSE(retryRes.hasValue());
            EXPECT_EQ(retryRes.error().code, lcc::ErrorCode::InvalidArgument);
        }

        // Verify original terminal state and error message remained intact.
        auto foundRes = f.repo->findById(id);
        ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
        EXPECT_EQ(foundRes.value()->resultStatus, initialTerminal);
        EXPECT_EQ(foundRes.value()->errorMessage, originalMsg);
    }
}

// 16. Invalid status transitions (Pending -> Pending, Terminal -> Pending, out-of-range enum).
TEST(SqliteAuditRepositoryTest, UpdateResultRejectsInvalidStatusTransitions) {
    RepoFixture f(L"lcc_audit_invalid_transitions");

    auto idRes = f.repo->append(makePendingEntry());
    ASSERT_TRUE(idRes.hasValue());
    const int64_t id = idRes.value();

    // Pending -> Pending is rejected.
    auto pendingToPending = f.repo->updateResult(id, lcc::AuditResult::Pending, "still pending");
    ASSERT_FALSE(pendingToPending.hasValue());
    EXPECT_EQ(pendingToPending.error().code, lcc::ErrorCode::InvalidArgument);

    // Out-of-range enum is rejected.
    auto invalidEnum = f.repo->updateResult(id, static_cast<lcc::AuditResult>(42), "bad enum");
    ASSERT_FALSE(invalidEnum.hasValue());
    EXPECT_EQ(invalidEnum.error().code, lcc::ErrorCode::InvalidArgument);

    // Finalize to Success, then reject Success -> Pending.
    ASSERT_TRUE(f.repo->updateResult(id, lcc::AuditResult::Success, "").hasValue());

    auto terminalToPending = f.repo->updateResult(id, lcc::AuditResult::Pending, "revert");
    ASSERT_FALSE(terminalToPending.hasValue());
    EXPECT_EQ(terminalToPending.error().code, lcc::ErrorCode::InvalidArgument);

    auto foundRes = f.repo->findById(id);
    ASSERT_TRUE(foundRes.hasValue() && foundRes.value().has_value());
    EXPECT_EQ(foundRes.value()->resultStatus, lcc::AuditResult::Success);
}

// 17. Finalizing a non-existent or invalid ID fails cleanly.
TEST(SqliteAuditRepositoryTest, UpdateResultRejectsMissingAndInvalidId) {
    RepoFixture f(L"lcc_audit_update_missing");

    auto missingRes = f.repo->updateResult(123456, lcc::AuditResult::Success, "");
    ASSERT_FALSE(missingRes.hasValue());
    EXPECT_EQ(missingRes.error().code, lcc::ErrorCode::NotFound);

    auto zeroRes = f.repo->updateResult(0, lcc::AuditResult::Failed, "err");
    ASSERT_FALSE(zeroRes.hasValue());
    EXPECT_EQ(zeroRes.error().code, lcc::ErrorCode::InvalidArgument);

    auto negRes = f.repo->updateResult(-3, lcc::AuditResult::Failed, "err");
    ASSERT_FALSE(negRes.hasValue());
    EXPECT_EQ(negRes.error().code, lcc::ErrorCode::InvalidArgument);
}

// 18. markRolledBack succeeds for reversible completed entries without mutating resultStatus.
TEST(SqliteAuditRepositoryTest, MarkRolledBackSucceedsForReversibleCompletedEntryWithoutMutatingStatus) {
    RepoFixture f(L"lcc_audit_rollback_ok");

    // Case A: reversible + Success
    auto eSuccess = makePendingEntry("optimizer", "setting.apply", "SettingA");
    eSuccess.reversible = true;
    auto idSuccess = f.repo->append(eSuccess);
    ASSERT_TRUE(idSuccess.hasValue());
    ASSERT_TRUE(f.repo->updateResult(idSuccess.value(), lcc::AuditResult::Success, "").hasValue());

    auto rbSuccess = f.repo->markRolledBack(idSuccess.value());
    ASSERT_TRUE(rbSuccess.hasValue()) << rbSuccess.error().message;

    auto foundSuccess = f.repo->findById(idSuccess.value());
    ASSERT_TRUE(foundSuccess.hasValue() && foundSuccess.value().has_value());
    EXPECT_TRUE(foundSuccess.value()->rolledBack);
    EXPECT_EQ(foundSuccess.value()->resultStatus, lcc::AuditResult::Success);

    // Case B: reversible + PartialSuccess
    auto ePartial = makePendingEntry("optimizer", "setting.apply_batch", "BatchB");
    ePartial.reversible = true;
    auto idPartial = f.repo->append(ePartial);
    ASSERT_TRUE(idPartial.hasValue());
    ASSERT_TRUE(f.repo->updateResult(idPartial.value(), lcc::AuditResult::PartialSuccess, "1 item skipped").hasValue());

    auto rbPartial = f.repo->markRolledBack(idPartial.value());
    ASSERT_TRUE(rbPartial.hasValue()) << rbPartial.error().message;

    auto foundPartial = f.repo->findById(idPartial.value());
    ASSERT_TRUE(foundPartial.hasValue() && foundPartial.value().has_value());
    EXPECT_TRUE(foundPartial.value()->rolledBack);
    EXPECT_EQ(foundPartial.value()->resultStatus, lcc::AuditResult::PartialSuccess);
    EXPECT_EQ(foundPartial.value()->errorMessage, "1 item skipped");
}

// 19. Duplicate rollback, non-reversible entry, pending entry, and missing/invalid IDs are rejected.
TEST(SqliteAuditRepositoryTest, MarkRolledBackRejectsDuplicateNonReversiblePendingAndMissing) {
    RepoFixture f(L"lcc_audit_rollback_guards");

    // Duplicate rollback rejected.
    auto revEntry = makePendingEntry();
    revEntry.reversible = true;
    auto revId = f.repo->append(revEntry);
    ASSERT_TRUE(revId.hasValue());
    ASSERT_TRUE(f.repo->updateResult(revId.value(), lcc::AuditResult::Success, "").hasValue());
    ASSERT_TRUE(f.repo->markRolledBack(revId.value()).hasValue());

    auto dupRb = f.repo->markRolledBack(revId.value());
    ASSERT_FALSE(dupRb.hasValue());
    EXPECT_EQ(dupRb.error().code, lcc::ErrorCode::InvalidArgument);

    // Non-reversible entry rejected.
    auto nonRevEntry = makePendingEntry("processes", "process.terminate", "pid:100");
    nonRevEntry.reversible = false;
    auto nonRevId = f.repo->append(nonRevEntry);
    ASSERT_TRUE(nonRevId.hasValue());
    ASSERT_TRUE(f.repo->updateResult(nonRevId.value(), lcc::AuditResult::Success, "").hasValue());

    auto nonRevRb = f.repo->markRolledBack(nonRevId.value());
    ASSERT_FALSE(nonRevRb.hasValue());
    EXPECT_EQ(nonRevRb.error().code, lcc::ErrorCode::InvalidArgument);

    auto foundNonRev = f.repo->findById(nonRevId.value());
    ASSERT_TRUE(foundNonRev.hasValue() && foundNonRev.value().has_value());
    EXPECT_FALSE(foundNonRev.value()->rolledBack);

    // Pending entry cannot be marked rolled back.
    auto pendingEntry = makePendingEntry();
    pendingEntry.reversible = true;
    auto pendingId = f.repo->append(pendingEntry);
    ASSERT_TRUE(pendingId.hasValue());

    auto pendingRb = f.repo->markRolledBack(pendingId.value());
    ASSERT_FALSE(pendingRb.hasValue());
    EXPECT_EQ(pendingRb.error().code, lcc::ErrorCode::InvalidArgument);

    auto foundPending = f.repo->findById(pendingId.value());
    ASSERT_TRUE(foundPending.hasValue() && foundPending.value().has_value());
    EXPECT_FALSE(foundPending.value()->rolledBack);
    EXPECT_EQ(foundPending.value()->resultStatus, lcc::AuditResult::Pending);

    // Missing and invalid IDs.
    auto missingRb = f.repo->markRolledBack(777777);
    ASSERT_FALSE(missingRb.hasValue());
    EXPECT_EQ(missingRb.error().code, lcc::ErrorCode::NotFound);

    auto zeroRb = f.repo->markRolledBack(0);
    ASSERT_FALSE(zeroRb.hasValue());
    EXPECT_EQ(zeroRb.error().code, lcc::ErrorCode::InvalidArgument);
}

// 20. SQLite errors roll back atomically without partial mutation and preserve SQLite diagnostics.
TEST(SqliteAuditRepositoryTest, SqliteErrorRollsBackAtomicallyWithoutPartialUpdate) {
    TempDirGuard temp(L"lcc_audit_sqlite_error");
    const auto dbPath = temp.path / L"lcc.db";

    auto db = std::make_shared<lcc::Database>(dbPath);
    ASSERT_TRUE(db->open().hasValue());

    lcc::SqliteAuditRepository repo(db);

    // Seed two valid entries (one Pending, one reversible Success).
    auto e1 = makePendingEntry("optimizer", "setting.apply", "Target1", 1000);
    e1.id = 10;
    auto id1 = repo.append(e1);
    ASSERT_TRUE(id1.hasValue());
    EXPECT_EQ(id1.value(), 10);

    auto e2 = makePendingEntry("optimizer", "setting.apply", "Target2", 2000);
    e2.id = 20;
    e2.reversible = true;
    auto id2 = repo.append(e2);
    ASSERT_TRUE(id2.hasValue());
    ASSERT_TRUE(repo.updateResult(20, lcc::AuditResult::Success, "").hasValue());

    // 20a. Duplicate explicit ID triggers real SQLITE_CONSTRAINT_PRIMARYKEY without altering row 10.
    auto dup = makePendingEntry("processes", "other.action", "OtherTarget", 9999);
    dup.id = 10;
    auto dupRes = repo.append(dup);
    ASSERT_FALSE(dupRes.hasValue());
    EXPECT_EQ(dupRes.error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_NE(dupRes.error().context.find("sqlite_rc="), std::string::npos);
    EXPECT_NE(dupRes.error().context.find("extended_rc="), std::string::npos);
    EXPECT_NE(dupRes.error().context.find("detail="), std::string::npos);

    auto row10AfterDup = repo.findById(10);
    ASSERT_TRUE(row10AfterDup.hasValue() && row10AfterDup.value().has_value());
    expectAuditEntriesEqual(row10AfterDup.value().value(), e1);

    // 20b. Install an AFTER UPDATE trigger raising ABORT to simulate a mid-transaction SQLite failure
    // after the UPDATE has already modified the row inside the transaction.
    db->close();
    std::vector<lcc::SchemaMigration> migrationsWithTrigger = lcc::detail::DatabaseTestAccess::builtinMigrations();
    migrationsWithTrigger.push_back(lcc::SchemaMigration{
        2,
        "Test trigger failing audit_log updates",
        {
            "CREATE TRIGGER fail_audit_update AFTER UPDATE ON audit_log "
            "BEGIN SELECT RAISE(ABORT, 'simulated sqlite update failure'); END;"
        }
    });
    ASSERT_TRUE(lcc::detail::DatabaseTestAccess::openWithMigrations(*db, migrationsWithTrigger).hasValue());

    // Failing updateResult must roll back cleanly and preserve SQLite error context.
    auto updFail = repo.updateResult(10, lcc::AuditResult::Failed, "should be rolled back");
    ASSERT_FALSE(updFail.hasValue());
    EXPECT_EQ(updFail.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(updFail.error().context.find("sqlite_rc="), std::string::npos);
    EXPECT_NE(updFail.error().context.find("extended_rc="), std::string::npos);
    EXPECT_NE(updFail.error().context.find("simulated sqlite update failure"), std::string::npos);

    auto row10AfterUpdFail = repo.findById(10);
    ASSERT_TRUE(row10AfterUpdFail.hasValue() && row10AfterUpdFail.value().has_value());
    EXPECT_EQ(row10AfterUpdFail.value()->resultStatus, lcc::AuditResult::Pending);
    EXPECT_TRUE(row10AfterUpdFail.value()->errorMessage.empty());

    // Failing markRolledBack must also roll back cleanly and leave rolledBack == false.
    auto rbFail = repo.markRolledBack(20);
    ASSERT_FALSE(rbFail.hasValue());
    EXPECT_EQ(rbFail.error().code, lcc::ErrorCode::StorageError);
    EXPECT_NE(rbFail.error().context.find("simulated sqlite update failure"), std::string::npos);

    auto row20AfterRbFail = repo.findById(20);
    ASSERT_TRUE(row20AfterRbFail.hasValue() && row20AfterRbFail.value().has_value());
    EXPECT_FALSE(row20AfterRbFail.value()->rolledBack);
    EXPECT_EQ(row20AfterRbFail.value()->resultStatus, lcc::AuditResult::Success);

    // 20c. Operations against a closed Database fail cleanly with StorageError.
    db->close();
    EXPECT_EQ(repo.append(makePendingEntry()).error().code, lcc::ErrorCode::StorageError);
    EXPECT_EQ(repo.updateResult(10, lcc::AuditResult::Success, "").error().code, lcc::ErrorCode::StorageError);
    EXPECT_EQ(repo.queryRecent(5, std::nullopt).error().code, lcc::ErrorCode::StorageError);
    EXPECT_EQ(repo.queryRecent(0, std::nullopt).error().code, lcc::ErrorCode::StorageError);
    EXPECT_EQ(repo.findById(10).error().code, lcc::ErrorCode::StorageError);
    EXPECT_EQ(repo.markRolledBack(20).error().code, lcc::ErrorCode::StorageError);
}

// 21. Concurrent repository operations across multiple threads preserve data integrity.
TEST(SqliteAuditRepositoryTest, ConcurrentRepositoryOperationsPreserveDataIntegrity) {
    RepoFixture f(L"lcc_audit_concurrent");

    constexpr int kThreads = 6;
    constexpr int kEntriesPerThread = 15;

    std::mutex gateMutex;
    std::condition_variable gateCv;
    int readyCount = 0;
    bool go = false;

    std::atomic<int> failures{0};
    std::vector<std::vector<int64_t>> threadIds(kThreads);
    std::vector<std::thread> workers;
    workers.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            {
                std::unique_lock<std::mutex> lock(gateMutex);
                ++readyCount;
                if (readyCount == kThreads) {
                    gateCv.notify_all();
                }
                gateCv.wait(lock, [&]() { return go; });
            }

            for (int i = 0; i < kEntriesPerThread; ++i) {
                auto entry = makePendingEntry(
                    "mod_" + std::to_string(t),
                    "op_" + std::to_string(i),
                    "target_" + std::to_string(t) + "_" + std::to_string(i),
                    1765001000000LL + (t * 1000) + i);
                entry.reversible = (i % 2 == 0);

                auto idRes = f.repo->append(entry);
                if (!idRes.hasValue()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                const int64_t id = idRes.value();
                threadIds[t].push_back(id);

                auto updRes = f.repo->updateResult(id, lcc::AuditResult::Success, "");
                if (!updRes.hasValue()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }

                if (entry.reversible) {
                    auto rbRes = f.repo->markRolledBack(id);
                    if (!rbRes.hasValue()) {
                        failures.fetch_add(1, std::memory_order_relaxed);
                    }
                }

                auto findRes = f.repo->findById(id);
                if (!findRes.hasValue() || !findRes.value().has_value()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }

                auto recentRes = f.repo->queryRecent(5, std::string_view("mod_" + std::to_string(t)));
                if (!recentRes.hasValue() || recentRes.value().empty()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }

    {
        std::unique_lock<std::mutex> lock(gateMutex);
        gateCv.wait(lock, [&]() { return readyCount == kThreads; });
        go = true;
    }
    gateCv.notify_all();

    for (auto& w : workers) {
        w.join();
    }

    EXPECT_EQ(failures.load(), 0);

    std::set<int64_t> uniqueIds;
    for (const auto& ids : threadIds) {
        EXPECT_EQ(ids.size(), static_cast<size_t>(kEntriesPerThread));
        for (int64_t id : ids) {
            EXPECT_TRUE(uniqueIds.insert(id).second);
        }
    }
    EXPECT_EQ(uniqueIds.size(), static_cast<size_t>(kThreads * kEntriesPerThread));

    auto allRes = f.repo->queryRecent(kThreads * kEntriesPerThread + 10, std::nullopt);
    ASSERT_TRUE(allRes.hasValue());
    EXPECT_EQ(allRes.value().size(), static_cast<size_t>(kThreads * kEntriesPerThread));
}

// 22. Reopening Database preserves all persisted audit entries, terminal states, and rollback flags.
TEST(SqliteAuditRepositoryTest, ReopeningDatabasePreservesPersistedAuditEntries) {
    TempDirGuard temp(L"lcc_audit_reopen");
    const auto dbPath = temp.path / L"lcc.db";

    lcc::AuditEntry expectedPending = makePendingEntry("processes", "process.priority", "pid:900", 1000);
    lcc::AuditEntry expectedRolledBack = makePendingEntry("optimizer", "startup.disable", "OneDrive", 2000);
    expectedRolledBack.elevated = true;
    expectedRolledBack.reversible = true;

    {
        auto db = std::make_shared<lcc::Database>(dbPath);
        ASSERT_TRUE(db->open().hasValue());
        lcc::SqliteAuditRepository repo(db);

        auto id1 = repo.append(expectedPending);
        auto id2 = repo.append(expectedRolledBack);
        ASSERT_TRUE(id1.hasValue() && id2.hasValue());
        expectedPending.id = id1.value();
        expectedRolledBack.id = id2.value();

        ASSERT_TRUE(repo.updateResult(expectedRolledBack.id, lcc::AuditResult::Success, "").hasValue());
        ASSERT_TRUE(repo.markRolledBack(expectedRolledBack.id).hasValue());
        expectedRolledBack.resultStatus = lcc::AuditResult::Success;
        expectedRolledBack.rolledBack = true;

        db->close();
    }

    {
        auto db = std::make_shared<lcc::Database>(dbPath);
        ASSERT_TRUE(db->open().hasValue());
        EXPECT_FALSE(db->recoveredFromCorrupt());
        lcc::SqliteAuditRepository repo(db);

        auto f1 = repo.findById(expectedPending.id);
        ASSERT_TRUE(f1.hasValue() && f1.value().has_value());
        expectAuditEntriesEqual(f1.value().value(), expectedPending);

        auto f2 = repo.findById(expectedRolledBack.id);
        ASSERT_TRUE(f2.hasValue() && f2.value().has_value());
        expectAuditEntriesEqual(f2.value().value(), expectedRolledBack);

        auto recent = repo.queryRecent(10, std::nullopt);
        ASSERT_TRUE(recent.hasValue());
        ASSERT_EQ(recent.value().size(), 2u);
        EXPECT_EQ(recent.value()[0].id, expectedRolledBack.id);
        EXPECT_EQ(recent.value()[1].id, expectedPending.id);
    }
}

// 23. SQL injection payloads in any field or filter are stored/queried literally.
TEST(SqliteAuditRepositoryTest, SqlInjectionPayloadsStoredAndFilteredLiterally) {
    RepoFixture f(L"lcc_audit_sqli");

    const std::string payload = "'; DROP TABLE audit_log; --";
    auto entry = makePendingEntry(payload, "action' OR '1'='1", payload, 1765000099999LL);
    entry.previousStateJson = R"({"q":"'); DELETE FROM audit_log; --"})";
    entry.newStateJson = R"({"q":"' UNION SELECT * FROM sqlite_master --"})";

    auto idRes = f.repo->append(entry);
    ASSERT_TRUE(idRes.hasValue()) << idRes.error().message;
    ASSERT_TRUE(f.repo->updateResult(idRes.value(), lcc::AuditResult::Failed, payload).hasValue());

    entry.id = idRes.value();
    entry.resultStatus = lcc::AuditResult::Failed;
    entry.errorMessage = payload;

    auto filtered = f.repo->queryRecent(10, std::string_view(payload));
    ASSERT_TRUE(filtered.hasValue());
    ASSERT_EQ(filtered.value().size(), 1u);
    expectAuditEntriesEqual(filtered.value()[0], entry);

    auto badFilter = f.repo->queryRecent(10, std::string_view("' OR 1=1 --"));
    ASSERT_TRUE(badFilter.hasValue());
    EXPECT_TRUE(badFilter.value().empty());
}

// 24. Corrupt rows are never returned as partial success; NULL optional text columns decode safely.
TEST(SqliteAuditRepositoryTest, CorruptRowDecodingFailsAndNullOptionalColumnsDecodeSafely) {
    TempDirGuard temp(L"lcc_audit_decode_safety");
    const auto dbPath = temp.path / L"lcc.db";

    auto db = std::make_shared<lcc::Database>(dbPath);
    const std::vector<lcc::SchemaMigration> customMigrations = {
        lcc::SchemaMigration{
            1,
            "Relaxed audit_log table for decode safety testing",
            {
                "CREATE TABLE audit_log ("
                "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "  timestamp_utc_ms INTEGER NOT NULL,"
                "  module TEXT,"
                "  action TEXT,"
                "  target TEXT,"
                "  previous_state_json TEXT,"
                "  new_state_json TEXT,"
                "  elevated INTEGER,"
                "  reversible INTEGER,"
                "  rolled_back INTEGER,"
                "  result_status TEXT,"
                "  error_message TEXT"
                ");",
                // Row 1: valid row with NULL optional text columns.
                "INSERT INTO audit_log (id, timestamp_utc_ms, module, action, target, "
                "  previous_state_json, new_state_json, elevated, reversible, rolled_back, "
                "  result_status, error_message) "
                "VALUES (1, 1000, 'optimizer', 'null.test', NULL, NULL, NULL, 0, 1, 0, 'success', NULL);",
                // Row 2: corrupt unrecognized result_status.
                "INSERT INTO audit_log (id, timestamp_utc_ms, module, action, target, "
                "  previous_state_json, new_state_json, elevated, reversible, rolled_back, "
                "  result_status, error_message) "
                "VALUES (2, 2000, 'corrupt_mod', 'bad.status', '', '', '', 0, 0, 0, 'invalid_status', '');"
            }
        }
    };
    ASSERT_TRUE(lcc::detail::DatabaseTestAccess::openWithMigrations(*db, customMigrations).hasValue());

    lcc::SqliteAuditRepository repo(db);

    // Row 1 with NULL optional text columns decodes cleanly to empty strings.
    auto row1 = repo.findById(1);
    ASSERT_TRUE(row1.hasValue()) << row1.error().message;
    ASSERT_TRUE(row1.value().has_value());
    EXPECT_EQ(row1.value()->id, 1);
    EXPECT_TRUE(row1.value()->target.empty());
    EXPECT_TRUE(row1.value()->previousStateJson.empty());
    EXPECT_TRUE(row1.value()->newStateJson.empty());
    EXPECT_TRUE(row1.value()->errorMessage.empty());
    EXPECT_EQ(row1.value()->resultStatus, lcc::AuditResult::Success);

    // Row 2 with corrupt result_status MUST fail with StorageError (never silently decode).
    auto row2 = repo.findById(2);
    ASSERT_FALSE(row2.hasValue());
    EXPECT_EQ(row2.error().code, lcc::ErrorCode::StorageError);

    // queryRecent touching the corrupt row MUST fail instead of returning partial results.
    auto recentAll = repo.queryRecent(10, std::nullopt);
    ASSERT_FALSE(recentAll.hasValue());
    EXPECT_EQ(recentAll.error().code, lcc::ErrorCode::StorageError);

    // Null database handle guard.
    lcc::SqliteAuditRepository nullRepo(nullptr);
    EXPECT_EQ(nullRepo.append(makePendingEntry()).error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_EQ(nullRepo.updateResult(1, lcc::AuditResult::Success, "").error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_EQ(nullRepo.queryRecent(1, std::nullopt).error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_EQ(nullRepo.findById(1).error().code, lcc::ErrorCode::InvalidArgument);
    EXPECT_EQ(nullRepo.markRolledBack(1).error().code, lcc::ErrorCode::InvalidArgument);
}

// 25. End-to-end interoperability: Database + SqliteAuditRepository + EventBus + shutdown order.
TEST(SqliteAuditRepositoryTest, DatabaseAuditRepositoryAndEventBusCooperateEndToEnd) {
    struct AuditLifecycleEvent {
        int64_t auditId{0};
        std::string stage;
    };

    TempDirGuard temp(L"lcc_audit_e2e_bus");
    const auto dbPath = temp.path / L"lcc.db";

    lcc::SubscriptionHandle lateHandle;
    std::vector<std::string> observedStages;
    std::vector<lcc::AuditResult> observedStatuses;
    std::vector<bool> observedRolledBack;

    {
        auto db = std::make_shared<lcc::Database>(dbPath);
        ASSERT_TRUE(db->open().hasValue());
        lcc::SqliteAuditRepository repo(db);
        lcc::EventBus bus;

        lateHandle = bus.subscribe<AuditLifecycleEvent>([&](const AuditLifecycleEvent& ev) {
            observedStages.push_back(ev.stage);
            auto found = repo.findById(ev.auditId);
            ASSERT_TRUE(found.hasValue() && found.value().has_value());
            observedStatuses.push_back(found.value()->resultStatus);
            observedRolledBack.push_back(found.value()->rolledBack);
        });

        auto entry = makePendingEntry("optimizer", "setting.apply", "Win11.GameMode", 1765002000000LL);
        entry.reversible = true;

        auto idRes = repo.append(entry);
        ASSERT_TRUE(idRes.hasValue());
        const int64_t id = idRes.value();
        bus.publish(AuditLifecycleEvent{id, "appended"});

        ASSERT_TRUE(repo.updateResult(id, lcc::AuditResult::Success, "").hasValue());
        bus.publish(AuditLifecycleEvent{id, "finalized"});

        ASSERT_TRUE(repo.markRolledBack(id).hasValue());
        bus.publish(AuditLifecycleEvent{id, "rolled_back"});

        // Documented shutdown order (ARCHITECTURE.md §4.3): stop EventBus before Database::close().
        bus.shutdown();
        bus.publish(AuditLifecycleEvent{id, "after_shutdown_ignored"});
        db->close();
    }

    // Late handle destruction after EventBus and Database destruction is safe.
    lateHandle.reset();

    const std::vector<std::string> expectedStages = {"appended", "finalized", "rolled_back"};
    const std::vector<lcc::AuditResult> expectedStatuses = {
        lcc::AuditResult::Pending,
        lcc::AuditResult::Success,
        lcc::AuditResult::Success
    };
    const std::vector<bool> expectedRolledBack = {false, false, true};

    EXPECT_EQ(observedStages, expectedStages);
    EXPECT_EQ(observedStatuses, expectedStatuses);
    EXPECT_EQ(observedRolledBack, expectedRolledBack);
}

int main(int argc, char** argv) {
    testing::InitGoogleTest(&argc, argv);
    testing::InitGoogleMock(&argc, argv);
    return RUN_ALL_TESTS();
}
