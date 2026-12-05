#pragma once

#include <QObject>
#include <QString>

#include <memory>

namespace lcc::app {

/// Pure Win32 System Tray controller backed by Shell_NotifyIconW and a message-only HWND.
///
/// Guarantees:
/// - Zero dependency on Qt6Widgets.dll (no QSystemTrayIcon).
/// - Automatically restores tray icon on Explorer restart (TaskbarCreated).
/// - Removes tray icon cleanly on hide() / destruction so no ghost icons remain.
/// - Public header contains zero <windows.h>.
class TrayController final : public QObject {
    Q_OBJECT

public:
    explicit TrayController(QObject* parent = nullptr);
    ~TrayController() override;

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;

    /// Creates the message-only tray window and registers the Shell_NotifyIconW icon.
    bool show(const QString& tooltip = QStringLiteral("Legion Control Center"));

    /// Removes the Shell_NotifyIconW icon and destroys the helper HWND. Idempotent.
    void hide();

    /// Updates the hover tooltip of the tray icon.
    void setTooltip(const QString& tooltip);

    [[nodiscard]] bool isVisible() const noexcept;

signals:
    void toggleWindowRequested();
    void exitRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lcc::app
