#pragma once

#include <QColor>
#include <QPointF>
#include <QQuickItem>
#include <QVariantList>
#include <QVector>
#include <qqmlregistration.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace lcc::ui {

/// Hardware-accelerated multi-series line chart (up to 4 series, up to 600 points each)
/// backed by QSGGeometryNode + QSGFlatColorMaterial (no Qt Charts / Qt Graphs).
class LccLineChart : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QVariantList series READ series WRITE setSeries NOTIFY seriesChanged)
    Q_PROPERTY(QColor gridColor READ gridColor WRITE setGridColor NOTIFY gridColorChanged)
    Q_PROPERTY(QColor crosshairColor READ crosshairColor WRITE setCrosshairColor NOTIFY crosshairColorChanged)
    Q_PROPERTY(int gridLines READ gridLines WRITE setGridLines NOTIFY gridLinesChanged)
    Q_PROPERTY(double minValue READ minValue WRITE setMinValue NOTIFY rangeChanged)
    Q_PROPERTY(double maxValue READ maxValue WRITE setMaxValue NOTIFY rangeChanged)
    Q_PROPERTY(bool autoScale READ autoScale WRITE setAutoScale NOTIFY rangeChanged)
    Q_PROPERTY(qreal lineWidth READ lineWidth WRITE setLineWidth NOTIFY lineWidthChanged)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY reducedMotionChanged)
    Q_PROPERTY(bool crosshairVisible READ crosshairVisible WRITE setCrosshairVisible NOTIFY crosshairChanged)
    Q_PROPERTY(qreal crosshairX READ crosshairX WRITE setCrosshairX NOTIFY crosshairChanged)
    Q_PROPERTY(int maxPoints READ maxPoints WRITE setMaxPoints NOTIFY maxPointsChanged)
    Q_PROPERTY(qreal devicePixelRatioOverride READ devicePixelRatioOverride WRITE setDevicePixelRatioOverride NOTIFY dprChanged)
    Q_PROPERTY(qreal effectiveDpr READ effectiveDpr NOTIFY dprChanged)
    Q_PROPERTY(int seriesCount READ seriesCount NOTIFY seriesChanged)
    Q_PROPERTY(int lastVertexCount READ lastVertexCount CONSTANT)
    Q_PROPERTY(quint64 renderRebuildCount READ renderRebuildCount CONSTANT)

public:
    static constexpr int kMaxSeries = 4;
    static constexpr int kMaxPointsLimit = 600;

    explicit LccLineChart(QQuickItem* parent = nullptr);
    ~LccLineChart() override = default;

    [[nodiscard]] QVariantList series() const;
    void setSeries(const QVariantList& seriesList);

    [[nodiscard]] QColor gridColor() const noexcept { return gridColor_; }
    void setGridColor(const QColor& color);

    [[nodiscard]] QColor crosshairColor() const noexcept { return crosshairColor_; }
    void setCrosshairColor(const QColor& color);

    [[nodiscard]] int gridLines() const noexcept { return gridLines_; }
    void setGridLines(int count);

    [[nodiscard]] double minValue() const noexcept { return minValue_; }
    void setMinValue(double value);

    [[nodiscard]] double maxValue() const noexcept { return maxValue_; }
    void setMaxValue(double value);

    [[nodiscard]] bool autoScale() const noexcept { return autoScale_; }
    void setAutoScale(bool enabled);

    [[nodiscard]] qreal lineWidth() const noexcept { return lineWidth_; }
    void setLineWidth(qreal width);

    [[nodiscard]] bool reducedMotion() const noexcept { return reducedMotion_; }
    void setReducedMotion(bool enabled);

    [[nodiscard]] bool crosshairVisible() const noexcept { return crosshairVisible_; }
    void setCrosshairVisible(bool visible);

    [[nodiscard]] qreal crosshairX() const noexcept { return crosshairX_; }
    void setCrosshairX(qreal x);

    [[nodiscard]] int maxPoints() const noexcept { return maxPoints_; }
    void setMaxPoints(int limit);

    [[nodiscard]] qreal devicePixelRatioOverride() const noexcept { return dprOverride_; }
    void setDevicePixelRatioOverride(qreal dpr);

    [[nodiscard]] qreal effectiveDpr() const noexcept;
    [[nodiscard]] int seriesCount() const noexcept { return activeSeriesCount_; }
    [[nodiscard]] int lastVertexCount() const noexcept { return lastVertexCount_.load(std::memory_order_relaxed); }
    [[nodiscard]] quint64 renderRebuildCount() const noexcept { return renderRebuildCount_.load(std::memory_order_relaxed); }

    /// C++ / QML fast-path helpers that avoid reallocating full QVariantLists per sample.
    Q_INVOKABLE void setSeriesData(int index, const QVector<double>& values, const QColor& color, bool visible = true);
    Q_INVOKABLE void appendPoint(int index, double value);
    Q_INVOKABLE void clearSeries();

signals:
    void seriesChanged();
    void gridColorChanged();
    void crosshairColorChanged();
    void gridLinesChanged();
    void rangeChanged();
    void lineWidthChanged();
    void reducedMotionChanged();
    void crosshairChanged();
    void maxPointsChanged();
    void dprChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void releaseResources() override;

private:
    struct SeriesSlot {
        std::vector<double> values;
        QColor color{Qt::transparent};
        bool visible{false};
    };

    void updateWindowDpr();
    void reconnectWindowSignals(QQuickWindow* win);

    std::array<SeriesSlot, kMaxSeries> series_{};
    int activeSeriesCount_{0};

    QColor gridColor_{Qt::transparent};
    QColor crosshairColor_{Qt::transparent};
    int gridLines_{4};
    double minValue_{0.0};
    double maxValue_{100.0};
    bool autoScale_{false};
    qreal lineWidth_{1.5};
    bool reducedMotion_{false};
    bool crosshairVisible_{false};
    qreal crosshairX_{-1.0};
    int maxPoints_{kMaxPointsLimit};

    qreal windowDpr_{1.0};
    qreal dprOverride_{0.0};
    QMetaObject::Connection screenChangedConn_;
    QMetaObject::Connection sceneGraphInvalidatedConn_;

    // Render-thread scratch buffers (owned by item, touched only inside updatePaintNode)
    std::vector<QPointF> decimatedScratch_;
    std::vector<QPointF> mappedScratch_;

    std::atomic<int> lastVertexCount_{0};
    std::atomic<uint64_t> renderRebuildCount_{0};
};

} // namespace lcc::ui
