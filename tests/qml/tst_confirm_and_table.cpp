#include "LccSvgIconProvider.hpp"
#include "NavigationController.hpp"

#include <QAbstractTableModel>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QVariant>
#include <QtQuickTest/quicktest.h>

static void initConfirmAndTableResources() {
    Q_INIT_RESOURCE(resources);
}

namespace {

void registerBundledFonts() {
    initConfirmAndTableResources();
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

/// Deterministic QAbstractTableModel fixture supporting dynamic row counts (0..1000+)
/// to verify LccDataTable virtualization, scrolling, selection, and empty states.
class SyntheticTableModel final : public QAbstractTableModel {
    Q_OBJECT
    Q_PROPERTY(int rowCountValue READ rowCountValue WRITE setRowCountValue NOTIFY rowCountValueChanged)

public:
    explicit SyntheticTableModel(int initialRows = 0, QObject* parent = nullptr)
        : QAbstractTableModel(parent),
          rows_(initialRows) {}

    [[nodiscard]] int rowCountValue() const noexcept { return rows_; }

    Q_INVOKABLE void setRowCountValue(int newCount) {
        const int clamped = newCount < 0 ? 0 : newCount;
        if (clamped == rows_) {
            return;
        }
        beginResetModel();
        rows_ = clamped;
        endResetModel();
        emit rowCountValueChanged();
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : rows_;
    }

    int columnCount(const QModelIndex& parent = QModelIndex()) const override {
        return parent.isValid() ? 0 : 4;
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || index.row() < 0 || index.row() >= rows_
            || index.column() < 0 || index.column() >= 4) {
            return {};
        }
        if (role != Qt::DisplayRole) {
            return {};
        }
        const int r = index.row();
        switch (index.column()) {
            case 0:
                return QStringLiteral("item-%1").arg(r, 4, 10, QLatin1Char('0'));
            case 1:
                return QString::number(1000 + r);
            case 2:
                return QStringLiteral("%1.%2%").arg(r % 100).arg(r % 10);
            case 3:
                return (r % 2 == 0) ? QStringLiteral("Running") : QStringLiteral("Idle");
            default:
                return {};
        }
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
            return {};
        }
        switch (section) {
            case 0: return QStringLiteral("Name");
            case 1: return QStringLiteral("PID");
            case 2: return QStringLiteral("CPU");
            case 3: return QStringLiteral("Status");
            default: return {};
        }
    }

signals:
    void rowCountValueChanged();

private:
    int rows_{0};
};

/// Minimal QObject mock exposing reducedMotion for testing MainWindow -> Theme.reducedMotion binding
/// without touching real AppController or SQLite/Config files.
class MockShellAppController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY reducedMotionChanged)

public:
    explicit MockShellAppController(QObject* parent = nullptr)
        : QObject(parent) {}

    [[nodiscard]] bool reducedMotion() const noexcept { return reducedMotion_; }

    Q_INVOKABLE void setReducedMotion(bool value) {
        if (reducedMotion_ == value) {
            return;
        }
        reducedMotion_ = value;
        emit reducedMotionChanged();
    }

    Q_INVOKABLE bool shouldHideOnClose() const noexcept { return false; }

signals:
    void reducedMotionChanged();

private:
    bool reducedMotion_{false};
};

class ConfirmAndTableQuickTestSetup final : public QObject {
    Q_OBJECT

public:
    explicit ConfirmAndTableQuickTestSetup(QObject* parent = nullptr)
        : QObject(parent),
          emptyModel_(0),
          thousandRowModel_(1000) {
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
        engine->rootContext()->setContextProperty(QStringLiteral("emptyTableModel"), &emptyModel_);
        engine->rootContext()->setContextProperty(QStringLiteral("thousandRowModel"), &thousandRowModel_);
        engine->rootContext()->setContextProperty(QStringLiteral("shellNavController"), &navController_);
        engine->rootContext()->setContextProperty(QStringLiteral("mockAppController"), &mockAppController_);
    }

private:
    SyntheticTableModel emptyModel_;
    SyntheticTableModel thousandRowModel_;
    lcc::app::NavigationController navController_;
    MockShellAppController mockAppController_;
};

} // namespace

QUICK_TEST_MAIN_WITH_SETUP(tst_confirm_and_table, ConfirmAndTableQuickTestSetup)

#include "tst_confirm_and_table.moc"
