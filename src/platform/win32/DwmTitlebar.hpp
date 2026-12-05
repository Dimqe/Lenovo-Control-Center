#pragma once

#include <QAbstractNativeEventFilter>
#include <QHash>
#include <QObject>
#include <QRectF>
#include <QSize>
#include <QString>

#include <cstdint>

class QQuickWindow;

namespace lcc::platform::win32 {

/// Normalized hit-test classification used both by WM_NCHITTEST and deterministic unit tests.
enum class TitlebarHitArea {
    Client,
    Caption,
    MaximizeButton,
    ResizeLeft,
    ResizeRight,
    ResizeTop,
    ResizeBottom,
    ResizeTopLeft,
    ResizeTopRight,
    ResizeBottomLeft,
    ResizeBottomRight
};

/// Input geometry (physical screen pixels) for pure hit-test evaluation.
struct HitTestGeometry {
    int winLeft{0};
    int winTop{0};
    int winRight{0};
    int winBottom{0};
    int cursorX{0};
    int cursorY{0};
    int resizeBorderX{8};
    int resizeBorderY{8};
    int titlebarHeightPx{38};
    bool maximized{false};
    QRectF maximizeButtonRectPx;
    QList<QRectF> interactiveRectsPx;
};

/// Native Windows 11 DWM frameless titlebar adapter using QAbstractNativeEventFilter
/// (chosen in RS-05 over QWindowKit to avoid Qt Private APIs and preserve LGPLv3 ABI safety).
///
/// Features:
/// - Preserves Win11 native rounded corners, shadows, animations, Aero Snap, and Snap Layouts
///   via WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU + HTMAXBUTTON.
/// - Handles WM_NCCALCSIZE (DPI-aware maximized frame insets + auto-hide taskbar clearance),
///   WM_NCHITTEST, WM_NCLBUTTONDOWN/UP/NCMOUSEMOVE/NCMOUSELEAVE for HTMAXBUTTON,
///   WM_NCRBUTTONUP (native system menu), WM_GETMINMAXINFO (960x620 logical floor),
///   WM_DPICHANGED (PerMonitorV2 PassThrough), WM_SETTINGCHANGE (SPI_GETCLIENTAREAANIMATION),
///   and SingleInstanceGuard window activation messages.
/// - Public header contains zero <windows.h> and zero Qt Private headers.
class DwmTitlebar final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(int titlebarHeight READ titlebarHeight WRITE setTitlebarHeight NOTIFY titlebarHeightChanged)
    Q_PROPERTY(bool maximized READ isMaximized NOTIFY maximizedChanged)
    Q_PROPERTY(bool maximizeButtonHovered READ isMaximizeButtonHovered NOTIFY maximizeButtonHoveredChanged)
    Q_PROPERTY(bool maximizeButtonPressed READ isMaximizeButtonPressed NOTIFY maximizeButtonPressedChanged)
    Q_PROPERTY(bool systemAnimationsEnabled READ systemAnimationsEnabled NOTIFY systemAnimationsEnabledChanged)
    Q_PROPERTY(int effectiveDpi READ effectiveDpi NOTIFY effectiveDpiChanged)

public:
    static constexpr int kMinWidthLogical = 960;
    static constexpr int kMinHeightLogical = 620;
    static constexpr int kDefaultWidthLogical = 1200;
    static constexpr int kDefaultHeightLogical = 760;
    static constexpr int kDefaultTitlebarHeightLogical = 38;

    explicit DwmTitlebar(QObject* parent = nullptr);
    ~DwmTitlebar() override;

    DwmTitlebar(const DwmTitlebar&) = delete;
    DwmTitlebar& operator=(const DwmTitlebar&) = delete;

    /// Attaches DWM frameless styling and installs the native event filter on QGuiApplication.
    /// Must be called after the QQuickWindow has created its native HWND.
    bool attach(QQuickWindow* window, uint32_t activationMessageId = 0);

    /// Removes the native event filter cleanly. Idempotent.
    void detach();

    /// Computes initial logical window size (default 1200x760, clamped to <= 90% of work area,
    /// respecting the 960x620 logical minimum floor when work area permits).
    [[nodiscard]] static QSize computeInitialLogicalSize(const QSize& availableWorkAreaLogical) noexcept;

    /// Pure hit-test classification for WM_NCHITTEST (fully testable without an HWND).
    [[nodiscard]] static TitlebarHitArea evaluateHitTest(const HitTestGeometry& geom) noexcept;

    /// Queries Windows SPI_GETCLIENTAREAANIMATION directly.
    [[nodiscard]] static bool querySystemAnimationsEnabled() noexcept;

    [[nodiscard]] int titlebarHeight() const noexcept;
    void setTitlebarHeight(int logicalPx);

    [[nodiscard]] bool isMaximized() const noexcept;
    [[nodiscard]] bool isMaximizeButtonHovered() const noexcept;
    [[nodiscard]] bool isMaximizeButtonPressed() const noexcept;
    [[nodiscard]] bool systemAnimationsEnabled() const noexcept;
    [[nodiscard]] int effectiveDpi() const noexcept;

    Q_INVOKABLE void setMaximizeButtonRect(qreal x, qreal y, qreal width, qreal height);
    Q_INVOKABLE void setInteractiveRect(const QString& key, qreal x, qreal y, qreal width, qreal height);
    Q_INVOKABLE void clearInteractiveRect(const QString& key);

    Q_INVOKABLE void minimizeWindow();
    Q_INVOKABLE void toggleMaximizeRestore();
    Q_INVOKABLE void closeWindow();
    Q_INVOKABLE void showSystemMenu(qreal logicalX, qreal logicalY);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

signals:
    void titlebarHeightChanged();
    void maximizedChanged();
    void maximizeButtonHoveredChanged();
    void maximizeButtonPressedChanged();
    void systemAnimationsEnabledChanged(bool enabled);
    void effectiveDpiChanged(int dpi);
    void activationRequested();

private:
    void setMaximizedState(bool value);
    void setMaximizeButtonHovered(bool value);
    void setMaximizeButtonPressed(bool value);
    void setEffectiveDpi(int dpi);
    void refreshSystemAnimations();

    QQuickWindow* window_{nullptr};
    uintptr_t hwnd_{0};
    uint32_t activationMessageId_{0};
    bool filterInstalled_{false};

    int titlebarHeightLogical_{kDefaultTitlebarHeightLogical};
    bool maximized_{false};
    bool maximizeButtonHovered_{false};
    bool maximizeButtonPressed_{false};
    bool systemAnimationsEnabled_{true};
    int effectiveDpi_{96};

    QRectF maximizeButtonRectLogical_;
    QHash<QString, QRectF> interactiveRectsLogical_;
};

} // namespace lcc::platform::win32
