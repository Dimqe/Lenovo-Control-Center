#include "ConfirmDialogBridge.hpp"

#include <QMetaObject>

#include <utility>

namespace lcc::app {

ConfirmDialogBridge::ConfirmDialogBridge(QObject* parent)
    : QObject(parent) {}

QString ConfirmDialogBridge::normalizeRiskLevel(const QString& raw) {
    const QString lowered = raw.trimmed().toLower();
    if (lowered == QStringLiteral("destructive") || lowered == QStringLiteral("caution")) {
        return lowered;
    }
    return QStringLiteral("safe");
}

bool ConfirmDialogBridge::requestConfirmation(ConfirmDialogRequest request) {
    if (open_) {
        return false;
    }

    activeRequestId_ = nextRequestId_++;
    title_ = request.title.isEmpty() ? QStringLiteral("Confirm Action") : std::move(request.title);
    description_ = std::move(request.description);
    riskLevel_ = normalizeRiskLevel(request.riskLevel);
    requiresElevation_ = request.requiresElevation;
    reversible_ = request.reversible;
    requireIrreversibleAck_ = request.requireIrreversibleAck;
    irreversibleAckText_ = request.irreversibleAckText.isEmpty()
        ? QStringLiteral("I understand this action cannot be undone.")
        : std::move(request.irreversibleAckText);
    targetSummary_ = std::move(request.targetSummary);
    diffItems_ = std::move(request.diffItems);
    confirmText_ = request.confirmText.isEmpty() ? QStringLiteral("Confirm") : std::move(request.confirmText);
    cancelText_ = request.cancelText.isEmpty() ? QStringLiteral("Cancel") : std::move(request.cancelText);
    busy_ = false;
    activeCallback_ = std::move(request.onResolved);
    open_ = true;

    emit dialogStateChanged();
    emit dialogRequested(activeRequestId_);
    return true;
}

bool ConfirmDialogBridge::openDialog(const QVariantMap& params) {
    ConfirmDialogRequest req;
    req.title = params.value(QStringLiteral("title")).toString();
    req.description = params.value(QStringLiteral("description")).toString();
    req.riskLevel = params.value(QStringLiteral("riskLevel"), QStringLiteral("safe")).toString();
    req.requiresElevation = params.value(QStringLiteral("requiresElevation"), false).toBool();
    req.reversible = params.value(QStringLiteral("reversible"), true).toBool();
    req.requireIrreversibleAck = params.value(QStringLiteral("requireIrreversibleAck"), false).toBool();
    req.irreversibleAckText = params.value(
        QStringLiteral("irreversibleAckText"),
        QStringLiteral("I understand this action cannot be undone.")).toString();
    req.targetSummary = params.value(QStringLiteral("targetSummary")).toString();
    req.diffItems = params.value(QStringLiteral("diffItems")).toList();
    req.confirmText = params.value(QStringLiteral("confirmText"), QStringLiteral("Confirm")).toString();
    req.cancelText = params.value(QStringLiteral("cancelText"), QStringLiteral("Cancel")).toString();
    return requestConfirmation(std::move(req));
}

void ConfirmDialogBridge::accept() {
    resolveActive(true);
}

void ConfirmDialogBridge::reject() {
    resolveActive(false);
}

void ConfirmDialogBridge::setBusy(bool busy) {
    if (busy_ == busy) {
        return;
    }
    busy_ = busy;
    emit dialogStateChanged();
}

void ConfirmDialogBridge::cancelActive() {
    resolveActive(false);
}

void ConfirmDialogBridge::resolveActive(bool confirmed) {
    if (!open_) {
        return;
    }

    const qulonglong resolvedId = activeRequestId_;
    auto callback = std::move(activeCallback_);
    activeCallback_ = nullptr;
    open_ = false;
    busy_ = false;

    emit dialogStateChanged();
    emit dialogResolved(resolvedId, confirmed);

    if (callback) {
        // Dispatch on the next event-loop turn so LccConfirmDialog finishes its close()
        // transition before the callback can safely open a follow-up dialog (e.g. RollbackConflict).
        QMetaObject::invokeMethod(
            this,
            [cb = std::move(callback), confirmed]() {
                cb(confirmed);
            },
            Qt::QueuedConnection);
    }
}

} // namespace lcc::app
