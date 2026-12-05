#pragma once

#include <QColor>
#include <QPointF>
#include <QQuickItem>
#include <QVariantList>
#include <QVector>
#include <qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <vector>

namespace lcc::ui {

/// Compact hardware-accelerated single-series sparkline backed by
/// QSGGeometryNode + QSGFlatColorMaterial (no Qt Charts / Qt Graphs).
class LccSparklineChart : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QVariantList values READ values WRITE setValues NOTIFY valuesChanged)
    Q_PROPERTY(QColor lineColor READ lineColor WRITE setLineColor NOTIFY lineColorChanged)
    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY fillColorChanged)
    Q_PROPERTY(bool showFill READ showFill WRITE setShowFill NOTIFY showFillChanged)
    Q_PROPERTY(double minValue READ minValue WRITE setMinValue NOTIFY rangeChanged)
    Q_PROPERTY(double maxValue READ maxValue WRITE setMaxValue NOTIFY rangeChanged)
    Q_PROPERTY(bool autoScale READ autoScale WRITE setAutoScale NOTIFY rangeChanged)
    Q_PROPERTY(qreal lineWidth READ lineWidth WRITE setLineWidth NOTIFY lineWidthChanged)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY reducedMotionChanged)
    Q_PROPERTY(int maxPoints READ maxPoints WRITE setMaxPoints NOTIFY maxPointsChanged)
    Q_PROPERTY(qreal devicePixelRatioOverride READ devicePixelRatioOverride WRITE setDevicePixelRatioOverride NOTIFY dprChanged)
    Q_PROPERTY(qreal effectiveDpr READ effectiveDpr NOTIFY dprChanged)
    Q_PROPERTY(int pointCount READ pointCount NOTIFY valuesChanged)
    Q_PROPERTY(int lastVertexCount READ lastVertexCount CONSTANT)
    Q_PROPERTY(quint64 renderRebuildCount READ renderRebuildCount CONSTANT)

public:
    static constexpr int kMaxPointsLimit = 600;

    explicit LccSparklineChart(QQuickItem* parent = nullptr);
    ~LccSparklineChart() override = default;

    [[nodiscard]] QVariantList values() const;
    void setValues(const QVariantList& list);

    [[nodiscard]] QColor lineColor() const noexcept { return lineColor_; }
    void setLineColor(const QColor& color);

    [[nodiscard]] QColor fillColor() const noexcept { return fillColor_; }
    void setFillColor(const QColor& color);

    [[nodiscard]] bool showFill() const noexcept { return showFill_; }
    void setShowFill(bool enabled);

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

    [[nodiscard]] int maxPoints() const noexcept { return maxPoints_; }
    void setMaxPoints(int limit);

    [[nodiscard]] qreal devicePixelRatioOverride() const noexcept { return dprOverride_; }
    void setDevicePixelRatioOverride(qreal dpr);

    [[nodiscard]] qreal effectiveDpr() const noexcept;
    [[nodiscard]] int pointCount() const noexcept { return static_cast<int>(values_.size()); }
    [[nodiscard]] int lastVertexCount() const noexcept { return lastVertexCount_.load(std::memory_order_relaxed); }
    [[nodiscard]] quint64 renderRebuildCount() const noexcept { return renderRebuildCount_.load(std::memory_order_relaxed); }

    Q_INVOKABLE void setValuesVector(const QVector<double>& values);
    Q_INVOKABLE void appendValue(double value);
    Q_INVOKABLE void clear();

signals:
    void valuesChanged();
    void lineColorChanged();
    void fillColorChanged();
    void showFillChanged();
    void rangeChanged();
    void lineWidthChanged();
    void reducedMotionChanged();
    void maxPointsChanged();
    void dprChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;
    void releaseResources() override;

private:
    void updateWindowDpr();
    void reconnectWindowSignals(QQuickWindow* win);

    std::vector<double> values_;
    QColor lineColor_{Qt::transparent};
    QColor fillColor_{Qt::transparent};
    bool showFill_{true};
    double minValue_{0.0};
    double maxValue_{100.0};
    bool autoScale_{true};
    qreal lineWidth_{1.5};
    bool reducedMotion_{false};
    int maxPoints_{kMaxPointsLimit};

    qreal windowDpr_{1.0};
    qreal dprOverride_{0.0};
    QMetaObject::Connection screenChangedConn_;
    QMetaObject::Connection sceneGraphInvalidatedConn_;

    std::vector<QPointF> decimatedScratch_;
    std::vector<QPointF> mappedScratch_;

    std::atomic<int> lastVertexCount_{0};
    std::atomic<uint64_t> renderRebuildCount_{0};
};

/// Alias matching TASKS.md naming (`LccSparkline`) alongside `LccSparklineChart`.
class LccSparkline : public LccSparklineChart {
    Q_OBJECT
    QML_ELEMENT
public:
    using LccSparklineChart::LccSparklineChart;
};

} // namespace lcc::ui
