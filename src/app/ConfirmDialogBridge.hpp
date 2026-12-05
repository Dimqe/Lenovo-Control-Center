#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>

namespace lcc::app {

/// Structured confirmation dialog request presented through MainWindow's global LccConfirmDialog.
/// Presentation-only bridge: never executes privileged operations directly.
struct ConfirmDialogRequest {
    QString title;
    QString description;
    QString riskLevel{QStringLiteral("safe")}; // "safe" | "caution" | "destructive"
    bool requiresElevation{false};
    bool reversible{true};
    bool requireIrreversibleAck{false};
    QString irreversibleAckText{QStringLiteral("I understand this action cannot be undone.")};
    QString targetSummary;
    QVariantList diffItems; // Array of { target, oldValue, newValue }
    QString confirmText{QStringLiteral("Confirm")};
    QString cancelText{QStringLiteral("Cancel")};
    std::function<void(bool confirmed)> onResolved;
};

/// Global UI-thread bridge connecting C++ ViewModels and QML pages to MainWindow's LccConfirmDialog.
///
/// Guarantees:
/// - Single active modal request at a time; concurrent requests are rejected cleanly (returns false).
/// - Callbacks are dispatched asynchronously on the UI event loop after dialog state resets to closed,
///   allowing chained confirmations (e.g. Rollback -> RollbackConflict Overwrite) without popup close races.
class ConfirmDialogBridge final : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool open READ isOpen NOTIFY dialogStateChanged)
    Q_PROPERTY(qulonglong activeRequestId READ activeRequestId NOTIFY dialogStateChanged)
    Q_PROPERTY(QString title READ title NOTIFY dialogStateChanged)
    Q_PROPERTY(QString description READ description NOTIFY dialogStateChanged)
    Q_PROPERTY(QString riskLevel READ riskLevel NOTIFY dialogStateChanged)
    Q_PROPERTY(bool requiresElevation READ requiresElevation NOTIFY dialogStateChanged)
    Q_PROPERTY(bool reversible READ reversible NOTIFY dialogStateChanged)
    Q_PROPERTY(bool requireIrreversibleAck READ requireIrreversibleAck NOTIFY dialogStateChanged)
    Q_PROPERTY(QString irreversibleAckText READ irreversibleAckText NOTIFY dialogStateChanged)
    Q_PROPERTY(QString targetSummary READ targetSummary NOTIFY dialogStateChanged)
    Q_PROPERTY(QVariantList diffItems READ diffItems NOTIFY dialogStateChanged)
    Q_PROPERTY(QString confirmText READ confirmText NOTIFY dialogStateChanged)
    Q_PROPERTY(QString cancelText READ cancelText NOTIFY dialogStateChanged)
    Q_PROPERTY(bool busy READ isBusy WRITE setBusy NOTIFY dialogStateChanged)

public:
    explicit ConfirmDialogBridge(QObject* parent = nullptr);
    ~ConfirmDialogBridge() override = default;

    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] qulonglong activeRequestId() const noexcept { return activeRequestId_; }
    [[nodiscard]] QString title() const { return title_; }
    [[nodiscard]] QString description() const { return description_; }
    [[nodiscard]] QString riskLevel() const { return riskLevel_; }
    [[nodiscard]] bool requiresElevation() const noexcept { return requiresElevation_; }
    [[nodiscard]] bool reversible() const noexcept { return reversible_; }
    [[nodiscard]] bool requireIrreversibleAck() const noexcept { return requireIrreversibleAck_; }
    [[nodiscard]] QString irreversibleAckText() const { return irreversibleAckText_; }
    [[nodiscard]] QString targetSummary() const { return targetSummary_; }
    [[nodiscard]] QVariantList diffItems() const { return diffItems_; }
    [[nodiscard]] QString confirmText() const { return confirmText_; }
    [[nodiscard]] QString cancelText() const { return cancelText_; }
    [[nodiscard]] bool isBusy() const noexcept { return busy_; }

    /// Opens the global confirmation dialog with the given request.
    /// Returns false if another confirmation dialog is already open.
    [[nodiscard]] bool requestConfirmation(ConfirmDialogRequest request);

    /// QML-callable helper accepting a JS object map with request fields.
    Q_INVOKABLE bool openDialog(const QVariantMap& params);

    /// Called by MainWindow's LccConfirmDialog when the user confirms.
    Q_INVOKABLE void accept();

    /// Called by MainWindow's LccConfirmDialog when the user cancels or presses Escape.
    Q_INVOKABLE void reject();

    /// Updates busy state while an operation is executing.
    Q_INVOKABLE void setBusy(bool busy);

    /// Cancels any active confirmation dialog cleanly (e.g. on shutdown).
    Q_INVOKABLE void cancelActive();

signals:
    void dialogStateChanged();
    void dialogRequested(qulonglong requestId);
    void dialogResolved(qulonglong requestId, bool confirmed);

private:
    static QString normalizeRiskLevel(const QString& raw);
    void resolveActive(bool confirmed);

    bool open_{false};
    qulonglong nextRequestId_{1};
    qulonglong activeRequestId_{0};
    QString title_;
    QString description_;
    QString riskLevel_{QStringLiteral("safe")};
    bool requiresElevation_{false};
    bool reversible_{true};
    bool requireIrreversibleAck_{false};
    QString irreversibleAckText_{QStringLiteral("I understand this action cannot be undone.")};
    QString targetSummary_;
    QVariantList diffItems_;
    QString confirmText_{QStringLiteral("Confirm")};
    QString cancelText_{QStringLiteral("Cancel")};
    bool busy_{false};
    std::function<void(bool)> activeCallback_;
};

} // namespace lcc::app
