#include "AppController.hpp"
#include "DwmTitlebar.hpp"
#include "SingleInstanceGuard.hpp"
#include "TrayController.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSignalSpy>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>

namespace {

std::atomic<uint64_t> g_idCounter{0};

std::string makeUniqueToken(std::string_view prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto seq = g_idCounter.fetch_add(1, std::memory_order_relaxed);
    return std::string(prefix) + "_" + std::to_string(GetCurrentProcessId()) + "_" +
           std::to_string(stamp) + "_" + std::to_string(seq);
}

struct TempDirGuard {
    std::filesystem::path path;

    explicit TempDirGuard(std::string_view prefix) {
        const std::string token = makeUniqueToken(prefix);
        path = std::filesystem::temp_directory_path() / token;
        std::filesystem::create_directories(path);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct HiddenTestWindow {
    static constexpr wchar_t kClassName[] = L"LCC_SingleInstanceTestWindow_v1";
    HWND hwnd{nullptr};
    UINT observedMessage{0};
    bool activationReceived{false};

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        HiddenTestWindow* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<HiddenTestWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<HiddenTestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self && self->observedMessage != 0 && msg == self->observedMessage) {
            self->activationReceived = true;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    explicit HiddenTestWindow(UINT expectedMsg) : observedMessage(expectedMsg) {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(WNDCLASSEXW);
        wc.lpfnWndProc = &wndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = kClassName;
        (void)RegisterClassExW(&wc);

        hwnd = CreateWindowExW(
            0,
            kClassName,
            L"",
            WS_OVERLAPPED,
            0,
            0,
            0,
            0,
            nullptr,
            nullptr,
            hInst,
            this);
    }

    ~HiddenTestWindow() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    void pumpMessages() {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
};

} // namespace

TEST(SingleInstanceGuardTest, FirstInstanceAcquiresAndSecondIsRejectedUntilReleased) {
    const std::string token = makeUniqueToken("lcc_si_basic");
    const std::string mutexName = "Local\\" + token;

    lcc::platform::win32::SingleInstanceGuard first(mutexName, token + "_msg", token + "_prop");
    lcc::platform::win32::SingleInstanceGuard second(mutexName, token + "_msg", token + "_prop");

    auto firstRes = first.acquire();
    ASSERT_TRUE(firstRes.hasValue()) << firstRes.error().message;
    EXPECT_TRUE(firstRes.value());
    EXPECT_TRUE(first.isPrimary());

    auto secondRes = second.acquire();
    ASSERT_TRUE(secondRes.hasValue()) << secondRes.error().message;
    EXPECT_FALSE(secondRes.value());
    EXPECT_FALSE(second.isPrimary());

    first.release();
    EXPECT_FALSE(first.isPrimary());

    auto retrySecondRes = second.acquire();
    ASSERT_TRUE(retrySecondRes.hasValue());
    EXPECT_TRUE(retrySecondRes.value());
    EXPECT_TRUE(second.isPrimary());
}

TEST(SingleInstanceGuardTest, AcquireIsIdempotentAndMoveTransfersOwnership) {
    const std::string token = makeUniqueToken("lcc_si_move");
    const std::string mutexName = "Local\\" + token;

    lcc::platform::win32::SingleInstanceGuard original(mutexName, token + "_msg", token + "_prop");
    auto res1 = original.acquire();
    ASSERT_TRUE(res1.hasValue() && res1.value());
    auto res2 = original.acquire();
    ASSERT_TRUE(res2.hasValue() && res2.value());

    lcc::platform::win32::SingleInstanceGuard moved(std::move(original));
    EXPECT_FALSE(original.isPrimary());
    EXPECT_TRUE(moved.isPrimary());

    // Mutex must still be held by the moved guard.
    lcc::platform::win32::SingleInstanceGuard contender(mutexName, token + "_msg", token + "_prop");
    auto contenderRes = contender.acquire();
    ASSERT_TRUE(contenderRes.hasValue());
    EXPECT_FALSE(contenderRes.value());

    moved.release();
    auto contenderAfterRelease = contender.acquire();
    ASSERT_TRUE(contenderAfterRelease.hasValue());
    EXPECT_TRUE(contenderAfterRelease.value());
}

TEST(SingleInstanceGuardTest, EmptyMutexNameAndInvalidWindowHandleReturnInvalidArgument) {
    lcc::platform::win32::SingleInstanceGuard bad("");
    auto res = bad.acquire();
    ASSERT_FALSE(res.hasValue());
    EXPECT_EQ(res.error().code, lcc::ErrorCode::InvalidArgument);

    auto regNull = bad.registerMainWindow(0);
    ASSERT_FALSE(regNull.hasValue());
    EXPECT_EQ(regNull.error().code, lcc::ErrorCode::InvalidArgument);
}

TEST(SingleInstanceGuardTest, NotifyExistingInstanceDeliversActivationMessageToTaggedHiddenWindow) {
    const std::string token = makeUniqueToken("lcc_si_notify");
    const std::string mutexName = "Local\\" + token;
    const std::string msgName = token + "_activate";
    const std::string propName = token + "_tag";

    lcc::platform::win32::SingleInstanceGuard primary(mutexName, msgName, propName);
    lcc::platform::win32::SingleInstanceGuard secondary(mutexName, msgName, propName);

    ASSERT_NE(primary.activationMessageId(), 0u);
    EXPECT_EQ(primary.activationMessageId(), secondary.activationMessageId());

    ASSERT_TRUE(primary.acquire().value());
    ASSERT_FALSE(secondary.acquire().value());

    // Before registering any window, notify returns ok(false).
    auto notifyBefore = secondary.notifyExistingInstance();
    ASSERT_TRUE(notifyBefore.hasValue());
    EXPECT_FALSE(notifyBefore.value());

    HiddenTestWindow hiddenWin(primary.activationMessageId());
    ASSERT_NE(hiddenWin.hwnd, nullptr);

    auto regRes = primary.registerMainWindow(reinterpret_cast<uintptr_t>(hiddenWin.hwnd));
    ASSERT_TRUE(regRes.hasValue()) << regRes.error().message;

    auto notifyRes = secondary.notifyExistingInstance();
    ASSERT_TRUE(notifyRes.hasValue()) << notifyRes.error().message;
    EXPECT_TRUE(notifyRes.value());

    hiddenWin.pumpMessages();
    EXPECT_TRUE(hiddenWin.activationReceived);

    primary.unregisterMainWindow();
    auto notifyAfter = secondary.notifyExistingInstance();
    ASSERT_TRUE(notifyAfter.hasValue());
    EXPECT_FALSE(notifyAfter.value());
}

TEST(DwmTitlebarTest, InitialSizeClampsToNinetyPercentAndRespectsMinimumFloor) {
    using lcc::platform::win32::DwmTitlebar;

    // QHD 2560x1440 @ 100%, 125%, 150% work areas -> exact default 1200x760.
    EXPECT_EQ(DwmTitlebar::computeInitialLogicalSize(QSize(2560, 1392)), QSize(1200, 760));
    EXPECT_EQ(DwmTitlebar::computeInitialLogicalSize(QSize(2048, 1104)), QSize(1200, 760));
    EXPECT_EQ(DwmTitlebar::computeInitialLogicalSize(QSize(1706, 912)), QSize(1200, 760));

    // FHD 1920x1080 @ 150% (work area 1280x672):
    // 90% width = 1152 (clamped from 1200), 90% height = 604 -> clamped to 620 min floor (fits inside 672).
    const QSize fhd150 = DwmTitlebar::computeInitialLogicalSize(QSize(1280, 672));
    EXPECT_EQ(fhd150, QSize(1152, 620));
    EXPECT_GE(fhd150.width(), DwmTitlebar::kMinWidthLogical);
    EXPECT_GE(fhd150.height(), DwmTitlebar::kMinHeightLogical);
    EXPECT_LE(fhd150.width(), 1280);
    EXPECT_LE(fhd150.height(), 672);

    // Ultra-small work area fallback: never exceeds available screen bounds.
    EXPECT_EQ(DwmTitlebar::computeInitialLogicalSize(QSize(800, 500)), QSize(800, 500));
}

TEST(DwmTitlebarTest, EvaluateHitTestClassifiesBordersCaptionSnapMaxButtonAndClient) {
    using lcc::platform::win32::DwmTitlebar;
    using lcc::platform::win32::HitTestGeometry;
    using lcc::platform::win32::TitlebarHitArea;

    // Simulated 150% DPI window (1200x760 logical -> 1800x1140 physical, 38 logical -> 57 physical titlebar).
    HitTestGeometry base;
    base.winLeft = 100;
    base.winTop = 100;
    base.winRight = 1900;
    base.winBottom = 1240;
    base.resizeBorderX = 12;
    base.resizeBorderY = 12;
    base.titlebarHeightPx = 57;
    base.maximized = false;
    base.maximizeButtonRectPx = QRectF(1800 - 138, 0, 69, 57);
    base.interactiveRectsPx = {
        QRectF(1800 - 207, 0, 69, 57), // minimize
        QRectF(1800 - 69, 0, 69, 57)   // close
    };

    auto testPoint = [&](int x, int y, bool maximized = false) {
        HitTestGeometry g = base;
        g.cursorX = x;
        g.cursorY = y;
        g.maximized = maximized;
        return DwmTitlebar::evaluateHitTest(g);
    };

    // Corners & edges (normal)
    EXPECT_EQ(testPoint(102, 102), TitlebarHitArea::ResizeTopLeft);
    EXPECT_EQ(testPoint(1898, 102), TitlebarHitArea::ResizeTopRight);
    EXPECT_EQ(testPoint(102, 1238), TitlebarHitArea::ResizeBottomLeft);
    EXPECT_EQ(testPoint(1898, 1238), TitlebarHitArea::ResizeBottomRight);
    EXPECT_EQ(testPoint(102, 500), TitlebarHitArea::ResizeLeft);
    EXPECT_EQ(testPoint(1898, 500), TitlebarHitArea::ResizeRight);
    EXPECT_EQ(testPoint(900, 102), TitlebarHitArea::ResizeTop);
    EXPECT_EQ(testPoint(900, 1238), TitlebarHitArea::ResizeBottom);

    // Win11 Snap Layouts maximize button (HTMAXBUTTON)
    EXPECT_EQ(testPoint(100 + 1800 - 100, 100 + 28), TitlebarHitArea::MaximizeButton);
    EXPECT_EQ(testPoint(100 + 1800 - 100, 100 + 5, true), TitlebarHitArea::MaximizeButton);

    // Interactive buttons (minimize & close) -> HTCLIENT
    EXPECT_EQ(testPoint(100 + 1800 - 170, 100 + 28), TitlebarHitArea::Client);
    EXPECT_EQ(testPoint(100 + 1800 - 30, 100 + 28), TitlebarHitArea::Client);

    // Draggable caption area -> HTCAPTION (both normal below top border and maximized at very top edge)
    EXPECT_EQ(testPoint(900, 130), TitlebarHitArea::Caption);
    EXPECT_EQ(testPoint(900, 102, true), TitlebarHitArea::Caption);

    // Maximized window disables edge resize handles
    EXPECT_EQ(testPoint(102, 500, true), TitlebarHitArea::Client);

    // Workspace area below titlebar -> HTCLIENT
    EXPECT_EQ(testPoint(900, 200), TitlebarHitArea::Client);
}

TEST(AppControllerTest, CoreServicesLifecycleReducedMotionAndIdempotentShutdown) {
    TempDirGuard temp("lcc_app_ctrl");
    const auto cfgPath = temp.path / "config.json";
    const auto dbPath = temp.path / "data" / "lcc.db";

    lcc::app::AppController controller;
    EXPECT_FALSE(controller.isInitialized());

    auto initRes = controller.initializeCoreServices(cfgPath, dbPath);
    ASSERT_TRUE(initRes.hasValue()) << initRes.error().message << " | " << initRes.error().context;
    EXPECT_TRUE(controller.isInitialized());
    ASSERT_NE(controller.configManager(), nullptr);
    ASSERT_NE(controller.database(), nullptr);
    EXPECT_TRUE(controller.database()->isOpen());
    EXPECT_EQ(controller.database()->schemaVersion(), lcc::Database::kCurrentSchemaVersion);
    ASSERT_NE(controller.auditRepository(), nullptr);
    ASSERT_NE(controller.eventBus(), nullptr);

    // Two-level Reduced Motion policy (DESIGN_SYSTEM.md §7)
    controller.setReducedMotionMode(static_cast<int>(lcc::app::AppController::ReducedMotionMode::AlwaysOn));
    EXPECT_FALSE(controller.reducedMotion());

    controller.setReducedMotionMode(static_cast<int>(lcc::app::AppController::ReducedMotionMode::AlwaysReduced));
    EXPECT_TRUE(controller.reducedMotion());

    controller.setReducedMotionMode(static_cast<int>(lcc::app::AppController::ReducedMotionMode::SystemDefault));
    EXPECT_EQ(controller.reducedMotion(), !controller.systemAnimationsEnabled());

    // Ordered idempotent shutdown
    QSignalSpy shutdownSpy(&controller, &lcc::app::AppController::shutdownCompleted);
    controller.shutdown();
    EXPECT_TRUE(controller.isShutDown());
    EXPECT_FALSE(controller.isInitialized());
    EXPECT_FALSE(controller.database()->isOpen());
    EXPECT_EQ(shutdownSpy.count(), 1);

    // Second shutdown is a safe no-op
    controller.shutdown();
    EXPECT_EQ(shutdownSpy.count(), 1);
}

TEST(QtQuickBootstrapTest, MainWindowModuleLoadsWithDirect3D11AndAttachesDwmTitlebar) {
    TempDirGuard temp("lcc_qml_boot");
    const auto cfgPath = temp.path / "config.json";
    const auto dbPath = temp.path / "data" / "lcc.db";
    const std::string token = makeUniqueToken("lcc_qml_si");

    lcc::platform::win32::SingleInstanceGuard primary("Local\\" + token, token + "_msg", token + "_prop");
    lcc::platform::win32::SingleInstanceGuard secondary("Local\\" + token, token + "_msg", token + "_prop");
    ASSERT_TRUE(primary.acquire().value());
    ASSERT_FALSE(secondary.acquire().value());

    lcc::app::AppController controller;
    ASSERT_TRUE(controller.initializeCoreServices(cfgPath, dbPath).hasValue());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("appController"), &controller);
    engine.rootContext()->setContextProperty(QStringLiteral("dwmTitlebar"), controller.dwmTitlebar());
    engine.loadFromModule(QStringLiteral("LegionControlCenter.Shell"), QStringLiteral("MainWindow"));

    ASSERT_FALSE(engine.rootObjects().isEmpty());
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    ASSERT_NE(window, nullptr);

    EXPECT_EQ(QQuickWindow::graphicsApi(), QSGRendererInterface::Direct3D11);
    EXPECT_EQ(
        QGuiApplication::highDpiScaleFactorRoundingPolicy(),
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    EXPECT_EQ(window->minimumWidth(), lcc::platform::win32::DwmTitlebar::kMinWidthLogical);
    EXPECT_EQ(window->minimumHeight(), lcc::platform::win32::DwmTitlebar::kMinHeightLogical);

    // Attach DWM titlebar + SingleInstanceGuard without displaying an interactive window.
    ASSERT_TRUE(controller.attachWindow(window, &primary, false));
    EXPECT_GT(controller.dwmTitlebar()->effectiveDpi(), 0);
    EXPECT_GE(window->width(), lcc::platform::win32::DwmTitlebar::kMinWidthLogical);
    EXPECT_GE(window->height(), lcc::platform::win32::DwmTitlebar::kMinHeightLogical);

    // Verify secondary instance activation message routes cleanly through DwmTitlebar native filter.
    QSignalSpy activateSpy(controller.dwmTitlebar(), &lcc::platform::win32::DwmTitlebar::activationRequested);
    auto notifyRes = secondary.notifyExistingInstance();
    ASSERT_TRUE(notifyRes.hasValue());
    EXPECT_TRUE(notifyRes.value());
    QCoreApplication::processEvents();
    EXPECT_GE(activateSpy.count(), 1);

    // Ordered teardown before engine/window destruction.
    controller.shutdown();
    EXPECT_FALSE(controller.database()->isOpen());
    EXPECT_FALSE(primary.isPrimary());
}

int main(int argc, char** argv) {
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QGuiApplication app(argc, argv);
    testing::InitGoogleTest(&argc, argv);
    testing::InitGoogleMock(&argc, argv);
    return RUN_ALL_TESTS();
}
