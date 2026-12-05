#include "AuditViewModel.hpp"
#include "ConfirmDialogBridge.hpp"
#include "LccSvgIconProvider.hpp"
#include "NavigationController.hpp"

#include "lcc/contracts/AuditTypes.hpp"
#include "lcc/contracts/Error.hpp"
#include "lcc/contracts/IAuditRepository.hpp"
#include "lcc/contracts/IRollbackHandler.hpp"
#include "lcc/services/EventBus.hpp"
#include "lcc/services/RollbackEngine.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QtQuickTest/quicktest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

static void initAuditPageResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

void registerBundledFonts() {
    initAuditPageResources();
    static constexpr const char* kFontPaths[] = {
        ":/fonts/Inter-Regular.ttf",
        ":/fonts/Inter-Medium.ttf",
        ":/fonts/Inter-SemiBold.ttf",
        ":/fonts/JetBrainsMono-Regular.ttf",
        ":/fonts/JetBrainsMono-Medium.ttf",
        ":/fonts/JetBrainsMono-SemiBold.ttf",
    };
    for (const char* path : kFontPaths) {
        (void)QFontDatabase::addApplicationFont(QString::fromLatin1(path));
    }
}

class InMemoryAuditRepository final : public lcc::IAuditRepository {
public:
    void reset(std::vector<lcc::AuditEntry> entries) {
        std::scoped_lock lock(mutex_);
        entries_ = std::move(entries);
    }

    lcc::Result<int64_t> append(const lcc::AuditEntry& entry) override {
        std::scoped_lock lock(mutex_);
        lcc::AuditEntry copy = entry;
        if (copy.id <= 0) {
            int64_t maxId = 0;
            for (const auto& e : entries_) {
                if (e.id > maxId) {
                    maxId = e.id;
                }
            }
            copy.id = maxId + 1;
        }
        entries_.push_back(copy);
        return lcc::Result<int64_t>::ok(copy.id);
    }

    lcc::Result<void> updateResult(int64_t auditId, lcc::AuditResult status, std::string_view errorMessage) override {
        std::scoped_lock lock(mutex_);
        for (auto& e : entries_) {
            if (e.id == auditId) {
                e.resultStatus = status;
                e.errorMessage = std::string(errorMessage);
                return lcc::Result<void>::ok();
            }
        }
        return lcc::Result<void>::err({lcc::ErrorCode::NotFound, "Entry not found", 0, "InMemoryAuditRepository::updateResult"});
    }

    lcc::Result<std::vector<lcc::AuditEntry>> queryRecent(size_t limit, std::optional<std::string_view> moduleFilter) override {
        std::scoped_lock lock(mutex_);
        std::vector<lcc::AuditEntry> out;
        for (const auto& e : entries_) {
            if (moduleFilter.has_value() && e.module != *moduleFilter) {
                continue;
            }
            out.push_back(e);
            if (out.size() >= limit) {
                break;
            }
        }
        return lcc::Result<std::vector<lcc::AuditEntry>>::ok(std::move(out));
    }

    lcc::Result<std::optional<lcc::AuditEntry>> findById(int64_t auditId) override {
        std::scoped_lock lock(mutex_);
        for (const auto& e : entries_) {
            if (e.id == auditId) {
                return lcc::Result<std::optional<lcc::AuditEntry>>::ok(std::optional<lcc::AuditEntry>(e));
            }
        }
        return lcc::Result<std::optional<lcc::AuditEntry>>::ok(std::optional<lcc::AuditEntry>(std::nullopt));
    }

    lcc::Result<void> markRolledBack(int64_t auditId) override {
        std::scoped_lock lock(mutex_);
        for (auto& e : entries_) {
            if (e.id == auditId) {
                if (e.rolledBack) {
                    return lcc::Result<void>::err({lcc::ErrorCode::InvalidArgument, "Already rolled back", 0, "InMemoryAuditRepository::markRolledBack"});
                }
                e.rolledBack = true;
                return lcc::Result<void>::ok();
            }
        }
        return lcc::Result<void>::err({lcc::ErrorCode::NotFound, "Entry not found", 0, "InMemoryAuditRepository::markRolledBack"});
    }

private:
    std::mutex mutex_;
    std::vector<lcc::AuditEntry> entries_;
};

class ConfigurableRollbackHandler final : public lcc::IRollbackHandler {
public:
    explicit ConfigurableRollbackHandler(std::string actionName)
        : actionName_(std::move(actionName)) {}

    void setConflictIds(std::unordered_set<int64_t> ids) {
        std::scoped_lock lock(mutex_);
        conflictIds_ = std::move(ids);
        verifyCalls_ = 0;
        verifyFirstRollbackCalls_ = 0;
        overwriteRollbackCalls_ = 0;
    }

    int verifyCalls() const noexcept { return verifyCalls_.load(); }
    int verifyFirstRollbackCalls() const noexcept { return verifyFirstRollbackCalls_.load(); }
    int overwriteRollbackCalls() const noexcept { return overwriteRollbackCalls_.load(); }

    std::string supportedAction() const override { return actionName_; }

    lcc::Result<void> verifyCanRollback(const lcc::AuditEntry& entry) const override {
        ++verifyCalls_;
        std::scoped_lock lock(mutex_);
        if (conflictIds_.contains(entry.id)) {
            return lcc::Result<void>::err({
                lcc::ErrorCode::RollbackConflict,
                "Target value was modified outside Legion Control Center.",
                0,
                "ConfigurableRollbackHandler::verifyCanRollback"
            });
        }
        return lcc::Result<void>::ok();
    }

    lcc::Result<void> rollback(const lcc::AuditEntry& entry, lcc::RollbackMode mode) override {
        if (mode == lcc::RollbackMode::VerifyFirst) {
            ++verifyFirstRollbackCalls_;
            std::scoped_lock lock(mutex_);
            if (conflictIds_.contains(entry.id)) {
                return lcc::Result<void>::err({
                    lcc::ErrorCode::RollbackConflict,
                    "Target value was modified outside Legion Control Center.",
                    0,
                    "ConfigurableRollbackHandler::rollback"
                });
            }
            return lcc::Result<void>::ok();
        }
        ++overwriteRollbackCalls_;
        return lcc::Result<void>::ok();
    }

private:
    std::string actionName_;
    mutable std::mutex mutex_;
    std::unordered_set<int64_t> conflictIds_;
    mutable std::atomic<int> verifyCalls_{0};
    std::atomic<int> verifyFirstRollbackCalls_{0};
    std::atomic<int> overwriteRollbackCalls_{0};
};

class AuditTestHarness final : public QObject {
    Q_OBJECT

public:
    AuditTestHarness(
        std::shared_ptr<InMemoryAuditRepository> repo,
        std::shared_ptr<ConfigurableRollbackHandler> startupHandler,
        std::shared_ptr<ConfigurableRollbackHandler> settingHandler,
        lcc::app::AuditViewModel* viewModel,
        lcc::app::ConfirmDialogBridge* confirmBridge,
        lcc::app::NavigationController* navController,
        QObject* parent = nullptr)
        : QObject(parent),
          repo_(std::move(repo)),
          startupHandler_(std::move(startupHandler)),
          settingHandler_(std::move(settingHandler)),
          viewModel_(viewModel),
          confirmBridge_(confirmBridge),
          navController_(navController) {}

    Q_INVOKABLE void resetFixture() {
        confirmBridge_->cancelActive();
        viewModel_->clearFilters();
        viewModel_->clearSelection();
        viewModel_->dismissConflict();
        navController_->navigateTo(QStringLiteral("dashboard"));

        startupHandler_->setConflictIds({});
        settingHandler_->setConflictIds({2});

        std::vector<lcc::AuditEntry> entries;

        // #1: Reversible, not rolled back, elevated (normal rollback success)
        entries.push_back(lcc::AuditEntry{
            1,
            1735689600000LL,
            "optimizer",
            "startup.disable",
            "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run\\ExampleApp",
            R"({"enabled":true,"source":"HKLM"})",
            R"({"enabled":false,"source":"HKLM"})",
            true,
            true,
            false,
            lcc::AuditResult::Success,
            ""
        });

        // #2: Reversible, not rolled back, triggers RollbackConflict on VerifyFirst
        entries.push_back(lcc::AuditEntry{
            2,
            1735689660000LL,
            "optimizer",
            "setting.apply",
            "HKCU\\Software\\Microsoft\\GameBar\\AllowAutoGameMode",
            R"({"AllowAutoGameMode":0})",
            R"({"AllowAutoGameMode":1})",
            false,
            true,
            false,
            lcc::AuditResult::Success,
            ""
        });

        // #3: Irreversible, PartialSuccess
        entries.push_back(lcc::AuditEntry{
            3,
            1735689720000LL,
            "processes",
            "process.terminate",
            "PID 4820 (worker.exe)",
            R"({"running":true,"pid":4820})",
            R"({"running":false,"pid":4820})",
            false,
            false,
            false,
            lcc::AuditResult::PartialSuccess,
            "1 child process had already exited"
        });

        // #4: Irreversible, SystemReboot
        entries.push_back(lcc::AuditEntry{
            4,
            1735689780000LL,
            "gaming",
            "profile.restore",
            "PowerPlan\\UltimatePerformance",
            R"({"plan":"Balanced"})",
            R"({"plan":"Ultimate"})",
            true,
            false,
            false,
            lcc::AuditResult::SystemReboot,
            "Pending operation finalized after unexpected system reboot"
        });

        // #5: Reversible, already rolled back
        entries.push_back(lcc::AuditEntry{
            5,
            1735689840000LL,
            "optimizer",
            "startup.disable",
            "HKCU\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run\\Updater",
            R"({"enabled":true})",
            R"({"enabled":false})",
            false,
            true,
            true,
            lcc::AuditResult::Success,
            ""
        });

        repo_->reset(std::move(entries));
        viewModel_->refresh();
    }

    Q_INVOKABLE int startupVerifyFirstCalls() const noexcept {
        return startupHandler_->verifyFirstRollbackCalls();
    }

    Q_INVOKABLE int settingOverwriteCalls() const noexcept {
        return settingHandler_->overwriteRollbackCalls();
    }

private:
    std::shared_ptr<InMemoryAuditRepository> repo_;
    std::shared_ptr<ConfigurableRollbackHandler> startupHandler_;
    std::shared_ptr<ConfigurableRollbackHandler> settingHandler_;
    lcc::app::AuditViewModel* viewModel_{nullptr};
    lcc::app::ConfirmDialogBridge* confirmBridge_{nullptr};
    lcc::app::NavigationController* navController_{nullptr};
};

class AuditPageQuickTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit AuditPageQuickTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        repo_ = std::make_shared<InMemoryAuditRepository>();
        eventBus_ = std::make_shared<lcc::EventBus>();
        rollbackEngine_ = std::make_shared<lcc::RollbackEngine>(repo_, eventBus_);
        startupHandler_ = std::make_shared<ConfigurableRollbackHandler>("startup.disable");
        settingHandler_ = std::make_shared<ConfigurableRollbackHandler>("setting.apply");
        (void)rollbackEngine_->registerHandler(startupHandler_);
        (void)rollbackEngine_->registerHandler(settingHandler_);

        confirmBridge_ = std::make_unique<lcc::app::ConfirmDialogBridge>();
        navController_ = std::make_unique<lcc::app::NavigationController>();
        auditViewModel_ = std::make_unique<lcc::app::AuditViewModel>(
            repo_, rollbackEngine_, eventBus_, confirmBridge_.get());
        harness_ = std::make_unique<AuditTestHarness>(
            repo_, startupHandler_, settingHandler_,
            auditViewModel_.get(), confirmBridge_.get(), navController_.get());
    }

public slots:
    void applicationAvailable() {
        registerBundledFonts();
    }

    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        engine->addImageProvider(
            QStringLiteral("lcc-icons"),
            new lcc::app::LccSvgIconProvider());
        engine->rootContext()->setContextProperty(QStringLiteral("auditViewModel"), auditViewModel_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("confirmDialogBridge"), confirmBridge_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("navigationController"), navController_.get());
        engine->rootContext()->setContextProperty(QStringLiteral("auditHarness"), harness_.get());
    }

private:
    std::shared_ptr<InMemoryAuditRepository> repo_;
    std::shared_ptr<lcc::EventBus> eventBus_;
    std::shared_ptr<lcc::RollbackEngine> rollbackEngine_;
    std::shared_ptr<ConfigurableRollbackHandler> startupHandler_;
    std::shared_ptr<ConfigurableRollbackHandler> settingHandler_;
    std::unique_ptr<lcc::app::ConfirmDialogBridge> confirmBridge_;
    std::unique_ptr<lcc::app::NavigationController> navController_;
    std::unique_ptr<lcc::app::AuditViewModel> auditViewModel_;
    std::unique_ptr<AuditTestHarness> harness_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_audit_page, AuditPageQuickTestSetup)

#include "tst_audit_page.moc"
