#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtQuickTest/quicktest.h>

namespace {

class ChartsQuickTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit ChartsQuickTestSetup(QObject* parent = nullptr)
        : QObject(parent) {
        QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
            Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
        QQuickStyle::setStyle(QStringLiteral("Basic"));
    }

public slots:
    void qmlEngineAvailable(QQmlEngine* engine) {
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
    }
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_charts, ChartsQuickTestSetup)

#include "tst_charts.moc"
