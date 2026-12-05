#include "LccSvgIconProvider.hpp"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

static void initBundledResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

void registerBundledFonts() {
    initBundledResources();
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

class QuickTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit QuickTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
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
    }
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_base_components, QuickTestSetup)

#include "tst_base_components.moc"
