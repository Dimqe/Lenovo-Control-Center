#include "LccLineChart.hpp"

#include <QQuickWindow>
#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGNode>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace lcc::ui {

namespace {

[[nodiscard]] float snapToDevicePixel(double coord, double dpr) noexcept {
    const double safeDpr = (dpr > 0.0 && std::isfinite(dpr)) ? dpr : 1.0;
    return static_cast<float>(std::round(coord * safeDpr) / safeDpr);
}

[[nodiscard]] double computeClampedLineWidth(qreal logicalWidth, double dpr) noexcept {
    const double safeDpr = (dpr > 0.0 && std::isfinite(dpr)) ? dpr : 1.0;
    const double minWidth = 1.0 / safeDpr;
    return std::max(minWidth, static_cast<double>(logicalWidth));
}

/// Min-max bucket decimation preserving first/last samples and local extrema.
/// Output size is strictly <= 2 * maxBuckets + 2 (i.e. <= 2 * pixelWidth).
void decimateSeries(
    const std::vector<double>& input,
    double widthPx,
    std::vector<QPointF>& out) {
    out.clear();
    if (input.empty()) {
        return;
    }

    const size_t n = input.size();
    const size_t maxOutputPoints = std::max<size_t>(
        2, static_cast<size_t>(std::floor(std::max(1.0, widthPx) * 2.0)));

    if (n <= maxOutputPoints) {
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(input[i])) {
                out.emplace_back(static_cast<double>(i), input[i]);
            }
        }
        return;
    }

    const size_t buckets = std::max<size_t>(1, (maxOutputPoints - 2) / 2);
    out.reserve(buckets * 2 + 2);

    if (std::isfinite(input.front())) {
        out.emplace_back(0.0, input.front());
    }

    const double bucketSpan = static_cast<double>(n - 2) / static_cast<double>(buckets);
    for (size_t b = 0; b < buckets; ++b) {
        const size_t start = 1 + static_cast<size_t>(std::floor(static_cast<double>(b) * bucketSpan));
        const size_t end = std::min<size_t>(
            n - 1, 1 + static_cast<size_t>(std::floor(static_cast<double>(b + 1) * bucketSpan)));
        if (start >= end) {
            continue;
        }

        size_t minIdx = start;
        size_t maxIdx = start;
        double minVal = 0.0;
        double maxVal = 0.0;
        bool hasFinite = false;

        for (size_t i = start; i < end; ++i) {
            const double v = input[i];
            if (!std::isfinite(v)) {
                continue;
            }
            if (!hasFinite) {
                minVal = v;
                maxVal = v;
                minIdx = i;
                maxIdx = i;
                hasFinite = true;
            } else {
                if (v < minVal) {
                    minVal = v;
                    minIdx = i;
                }
                if (v > maxVal) {
                    maxVal = v;
                    maxIdx = i;
                }
            }
        }

        if (!hasFinite) {
            continue;
        }

        if (minIdx == maxIdx) {
            out.emplace_back(static_cast<double>(minIdx), minVal);
        } else if (minIdx < maxIdx) {
            out.emplace_back(static_cast<double>(minIdx), minVal);
            out.emplace_back(static_cast<double>(maxIdx), maxVal);
        } else {
            out.emplace_back(static_cast<double>(maxIdx), maxVal);
            out.emplace_back(static_cast<double>(minIdx), minVal);
        }
    }

    if (std::isfinite(input.back())) {
        out.emplace_back(static_cast<double>(n - 1), input.back());
    }
}

void writeRibbonGeometry(
    QSGGeometryNode* node,
    const std::vector<QPointF>& pts,
    double strokeWidth,
    double dpr) {
    QSGGeometry* geom = node->geometry();
    if (pts.empty()) {
        if (geom->vertexCount() != 0) {
            geom->allocate(0);
        }
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    const double halfW = strokeWidth * 0.5;
    if (pts.size() == 1) {
        // Render a crisp pixel-aligned marker quad for single-point data.
        const double radius = std::max(halfW * 1.5, 2.0 / std::max(1.0, dpr));
        if (geom->vertexCount() != 4) {
            geom->allocate(4);
        }
        auto* v = geom->vertexDataAsPoint2D();
        const float x0 = snapToDevicePixel(pts[0].x() - radius, dpr);
        const float x1 = snapToDevicePixel(pts[0].x() + radius, dpr);
        const float y0 = snapToDevicePixel(pts[0].y() - radius, dpr);
        const float y1 = snapToDevicePixel(pts[0].y() + radius, dpr);
        v[0].set(x0, y0);
        v[1].set(x0, y1);
        v[2].set(x1, y0);
        v[3].set(x1, y1);
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    const int needed = static_cast<int>(pts.size() * 2);
    if (geom->vertexCount() != needed) {
        geom->allocate(needed);
    }
    auto* v = geom->vertexDataAsPoint2D();

    for (size_t i = 0; i < pts.size(); ++i) {
        double dx = 0.0;
        double dy = 0.0;
        if (i == 0) {
            dx = pts[1].x() - pts[0].x();
            dy = pts[1].y() - pts[0].y();
        } else if (i + 1 == pts.size()) {
            dx = pts[i].x() - pts[i - 1].x();
            dy = pts[i].y() - pts[i - 1].y();
        } else {
            dx = pts[i + 1].x() - pts[i - 1].x();
            dy = pts[i + 1].y() - pts[i - 1].y();
        }

        const double len = std::hypot(dx, dy);
        double nx = 0.0;
        double ny = -1.0;
        if (len > 1e-6) {
            nx = -dy / len;
            ny = dx / len;
        }

        const float xTop = snapToDevicePixel(pts[i].x() + nx * halfW, dpr);
        const float yTop = snapToDevicePixel(pts[i].y() + ny * halfW, dpr);
        const float xBot = snapToDevicePixel(pts[i].x() - nx * halfW, dpr);
        const float yBot = snapToDevicePixel(pts[i].y() - ny * halfW, dpr);

        v[i * 2].set(xTop, yTop);
        v[i * 2 + 1].set(xBot, yBot);
    }
    node->markDirty(QSGNode::DirtyGeometry);
}

QSGGeometryNode* createFlatNode(unsigned int drawingMode, const QColor& color) {
    auto* node = new QSGGeometryNode();
    auto* geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
    geom->setDrawingMode(drawingMode);
    node->setGeometry(geom);
    node->setFlag(QSGNode::OwnsGeometry, true);

    auto* mat = new QSGFlatColorMaterial();
    mat->setColor(color);
    node->setMaterial(mat);
    node->setFlag(QSGNode::OwnsMaterial, true);
    node->setFlag(QSGNode::OwnedByParent, true);
    return node;
}

void updateFlatColor(QSGGeometryNode* node, const QColor& color) {
    auto* mat = static_cast<QSGFlatColorMaterial*>(node->material());
    if (mat->color() != color) {
        mat->setColor(color);
        node->markDirty(QSGNode::DirtyMaterial);
    }
}

} // namespace

LccLineChart::LccLineChart(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setClip(true);
    decimatedScratch_.reserve(kMaxPointsLimit);
    mappedScratch_.reserve(kMaxPointsLimit);
}

QVariantList LccLineChart::series() const {
    QVariantList result;
    result.reserve(activeSeriesCount_);
    for (int i = 0; i < activeSeriesCount_; ++i) {
        QVariantList vals;
        vals.reserve(static_cast<qsizetype>(series_[static_cast<size_t>(i)].values.size()));
        for (double v : series_[static_cast<size_t>(i)].values) {
            vals.append(v);
        }
        QVariantMap entry;
        entry.insert(QStringLiteral("values"), vals);
        entry.insert(QStringLiteral("color"), series_[static_cast<size_t>(i)].color);
        entry.insert(QStringLiteral("visible"), series_[static_cast<size_t>(i)].visible);
        result.append(entry);
    }
    return result;
}

void LccLineChart::setSeries(const QVariantList& seriesList) {
    const int count = std::min<int>(static_cast<int>(seriesList.size()), kMaxSeries);
    activeSeriesCount_ = count;

    for (int i = 0; i < kMaxSeries; ++i) {
        auto& slot = series_[static_cast<size_t>(i)];
        if (i >= count) {
            slot.values.clear();
            slot.color = Qt::transparent;
            slot.visible = false;
            continue;
        }

        const QVariantMap map = seriesList[i].toMap();
        slot.color = map.value(QStringLiteral("color")).value<QColor>();
        slot.visible = map.value(QStringLiteral("visible"), true).toBool();

        const QVariantList vals = map.value(QStringLiteral("values")).toList();
        const int total = static_cast<int>(vals.size());
        const int start = std::max(0, total - maxPoints_);
        const int keep = total - start;

        slot.values.clear();
        slot.values.reserve(static_cast<size_t>(keep));
        for (int j = start; j < total; ++j) {
            slot.values.push_back(vals[j].toDouble());
        }
    }

    emit seriesChanged();
    update();
}

void LccLineChart::setSeriesData(int index, const QVector<double>& values, const QColor& color, bool visible) {
    if (index < 0 || index >= kMaxSeries) {
        return;
    }

    auto& slot = series_[static_cast<size_t>(index)];
    const int total = static_cast<int>(values.size());
    const int start = std::max(0, total - maxPoints_);
    const int keep = total - start;

    slot.values.clear();
    slot.values.reserve(static_cast<size_t>(keep));
    for (int j = start; j < total; ++j) {
        slot.values.push_back(values[j]);
    }
    slot.color = color;
    slot.visible = visible;
    activeSeriesCount_ = std::max(activeSeriesCount_, index + 1);

    emit seriesChanged();
    update();
}

void LccLineChart::appendPoint(int index, double value) {
    if (index < 0 || index >= kMaxSeries) {
        return;
    }

    auto& slot = series_[static_cast<size_t>(index)];
    if (static_cast<int>(slot.values.size()) >= maxPoints_) {
        const size_t excess = slot.values.size() - static_cast<size_t>(maxPoints_) + 1u;
        slot.values.erase(slot.values.begin(), slot.values.begin() + static_cast<std::ptrdiff_t>(excess));
    }
    slot.values.push_back(value);
    activeSeriesCount_ = std::max(activeSeriesCount_, index + 1);

    emit seriesChanged();
    update();
}

void LccLineChart::clearSeries() {
    for (auto& slot : series_) {
        slot.values.clear();
        slot.color = Qt::transparent;
        slot.visible = false;
    }
    activeSeriesCount_ = 0;
    emit seriesChanged();
    update();
}

void LccLineChart::setGridColor(const QColor& color) {
    if (gridColor_ == color) {
        return;
    }
    gridColor_ = color;
    emit gridColorChanged();
    update();
}

void LccLineChart::setCrosshairColor(const QColor& color) {
    if (crosshairColor_ == color) {
        return;
    }
    crosshairColor_ = color;
    emit crosshairColorChanged();
    update();
}

void LccLineChart::setGridLines(int count) {
    const int clamped = std::clamp(count, 0, 12);
    if (gridLines_ == clamped) {
        return;
    }
    gridLines_ = clamped;
    emit gridLinesChanged();
    update();
}

void LccLineChart::setMinValue(double value) {
    if (!std::isfinite(value) || minValue_ == value) {
        return;
    }
    minValue_ = value;
    emit rangeChanged();
    update();
}

void LccLineChart::setMaxValue(double value) {
    if (!std::isfinite(value) || maxValue_ == value) {
        return;
    }
    maxValue_ = value;
    emit rangeChanged();
    update();
}

void LccLineChart::setAutoScale(bool enabled) {
    if (autoScale_ == enabled) {
        return;
    }
    autoScale_ = enabled;
    emit rangeChanged();
    update();
}

void LccLineChart::setLineWidth(qreal width) {
    const qreal clamped = std::clamp<qreal>(width, 0.5, 6.0);
    if (qFuzzyCompare(lineWidth_, clamped)) {
        return;
    }
    lineWidth_ = clamped;
    emit lineWidthChanged();
    update();
}

void LccLineChart::setReducedMotion(bool enabled) {
    if (reducedMotion_ == enabled) {
        return;
    }
    reducedMotion_ = enabled;
    emit reducedMotionChanged();
    update();
}

void LccLineChart::setCrosshairVisible(bool visible) {
    if (crosshairVisible_ == visible) {
        return;
    }
    crosshairVisible_ = visible;
    emit crosshairChanged();
    update();
}

void LccLineChart::setCrosshairX(qreal x) {
    if (qFuzzyCompare(crosshairX_, x)) {
        return;
    }
    crosshairX_ = x;
    emit crosshairChanged();
    if (crosshairVisible_) {
        update();
    }
}

void LccLineChart::setMaxPoints(int limit) {
    const int clamped = std::clamp(limit, 2, kMaxPointsLimit);
    if (maxPoints_ == clamped) {
        return;
    }
    maxPoints_ = clamped;
    for (auto& slot : series_) {
        if (static_cast<int>(slot.values.size()) > maxPoints_) {
            const size_t excess = slot.values.size() - static_cast<size_t>(maxPoints_);
            slot.values.erase(slot.values.begin(), slot.values.begin() + static_cast<std::ptrdiff_t>(excess));
        }
    }
    emit maxPointsChanged();
    update();
}

void LccLineChart::setDevicePixelRatioOverride(qreal dpr) {
    const qreal sanitized = (std::isfinite(dpr) && dpr > 0.0) ? dpr : 0.0;
    if (qFuzzyCompare(dprOverride_, sanitized)) {
        return;
    }
    dprOverride_ = sanitized;
    emit dprChanged();
    update();
}

qreal LccLineChart::effectiveDpr() const noexcept {
    if (dprOverride_ > 0.0) {
        return dprOverride_;
    }
    return windowDpr_ > 0.0 ? windowDpr_ : 1.0;
}

void LccLineChart::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        update();
    }
}

void LccLineChart::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        reconnectWindowSignals(value.window);
        updateWindowDpr();
    } else if (change == ItemDevicePixelRatioHasChanged) {
        updateWindowDpr();
    }
}

void LccLineChart::releaseResources() {
    // No raw QSGNode pointers are cached on this item; scene graph owns and
    // deletes all child nodes automatically upon invalidation.
    lastVertexCount_.store(0, std::memory_order_relaxed);
}

void LccLineChart::reconnectWindowSignals(QQuickWindow* win) {
    if (screenChangedConn_) {
        disconnect(screenChangedConn_);
    }
    if (sceneGraphInvalidatedConn_) {
        disconnect(sceneGraphInvalidatedConn_);
    }
    if (win != nullptr) {
        screenChangedConn_ = connect(win, &QWindow::screenChanged, this, [this]() {
            updateWindowDpr();
        });
        sceneGraphInvalidatedConn_ = connect(
            win,
            &QQuickWindow::sceneGraphInvalidated,
            this,
            [this]() {
                lastVertexCount_.store(0, std::memory_order_relaxed);
            },
            Qt::DirectConnection);
    }
}

void LccLineChart::updateWindowDpr() {
    qreal newDpr = 1.0;
    if (QQuickWindow* win = window()) {
        const qreal winDpr = win->effectiveDevicePixelRatio();
        if (std::isfinite(winDpr) && winDpr > 0.0) {
            newDpr = winDpr;
        }
    }
    if (!qFuzzyCompare(windowDpr_, newDpr)) {
        windowDpr_ = newDpr;
        emit dprChanged();
        update();
    }
}

QSGNode* LccLineChart::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
    // Root node layout:
    //   child 0: gridNode (DrawLines)
    //   child 1..kMaxSeries: seriesNodes[0..kMaxSeries-1] (DrawTriangleStrip)
    //   child kMaxSeries + 1: crosshairNode (DrawLines)
    constexpr int kExpectedChildren = 1 + kMaxSeries + 1;

    QSGNode* root = oldNode;
    if (root == nullptr || root->childCount() != kExpectedChildren) {
        delete root;
        root = new QSGNode();
        root->appendChildNode(createFlatNode(QSGGeometry::DrawLines, gridColor_));
        for (int i = 0; i < kMaxSeries; ++i) {
            root->appendChildNode(createFlatNode(
                QSGGeometry::DrawTriangleStrip, series_[static_cast<size_t>(i)].color));
        }
        root->appendChildNode(createFlatNode(QSGGeometry::DrawLines, crosshairColor_));
    }

    auto* gridNode = static_cast<QSGGeometryNode*>(root->childAtIndex(0));
    auto* crosshairNode = static_cast<QSGGeometryNode*>(root->childAtIndex(1 + kMaxSeries));

    const double w = static_cast<double>(width());
    const double h = static_cast<double>(height());
    const double dpr = static_cast<double>(effectiveDpr());
    const double strokeW = computeClampedLineWidth(lineWidth_, dpr);
    const double padY = std::max(strokeW, 2.0);

    int totalVertices = 0;

    // 1. Grid lines (pixel-aligned horizontal hairlines)
    updateFlatColor(gridNode, gridColor_);
    {
        QSGGeometry* gGeom = gridNode->geometry();
        const bool drawGrid = (w > 1.0 && h > 1.0 && gridLines_ > 0 && gridColor_.alpha() > 0);
        const int needed = drawGrid ? (gridLines_ * 2) : 0;
        if (gGeom->vertexCount() != needed) {
            gGeom->allocate(needed);
        }
        if (drawGrid) {
            auto* v = gGeom->vertexDataAsPoint2D();
            const float x0 = snapToDevicePixel(0.0, dpr);
            const float x1 = snapToDevicePixel(w, dpr);
            for (int i = 0; i < gridLines_; ++i) {
                const double t = (gridLines_ == 1)
                    ? 0.5
                    : static_cast<double>(i) / static_cast<double>(gridLines_ - 1);
                const float y = snapToDevicePixel(padY + t * std::max(0.0, h - 2.0 * padY), dpr);
                v[i * 2].set(x0, y);
                v[i * 2 + 1].set(x1, y);
            }
        }
        gridNode->markDirty(QSGNode::DirtyGeometry);
        totalVertices += needed;
    }

    // 2. Compute Y range
    double yMin = minValue_;
    double yMax = maxValue_;
    if (autoScale_) {
        bool found = false;
        double dMin = 0.0;
        double dMax = 0.0;
        for (int i = 0; i < activeSeriesCount_; ++i) {
            const auto& slot = series_[static_cast<size_t>(i)];
            if (!slot.visible) {
                continue;
            }
            for (double val : slot.values) {
                if (!std::isfinite(val)) {
                    continue;
                }
                if (!found) {
                    dMin = val;
                    dMax = val;
                    found = true;
                } else {
                    dMin = std::min(dMin, val);
                    dMax = std::max(dMax, val);
                }
            }
        }
        if (found) {
            yMin = dMin;
            yMax = dMax;
        }
    }

    const double span = yMax - yMin;
    const bool constantRange = (!std::isfinite(span) || std::abs(span) < 1e-9);
    const double usableH = std::max(1.0, h - 2.0 * padY);

    // 3. Series ribbons
    for (int i = 0; i < kMaxSeries; ++i) {
        auto* sNode = static_cast<QSGGeometryNode*>(root->childAtIndex(1 + i));
        const auto& slot = series_[static_cast<size_t>(i)];
        updateFlatColor(sNode, slot.color);

        if (i >= activeSeriesCount_ || !slot.visible || slot.values.empty()
            || w <= 1.0 || h <= 1.0 || slot.color.alpha() == 0) {
            mappedScratch_.clear();
            writeRibbonGeometry(sNode, mappedScratch_, strokeW, dpr);
            continue;
        }

        decimateSeries(slot.values, w * dpr, decimatedScratch_);
        mappedScratch_.clear();
        mappedScratch_.reserve(decimatedScratch_.size());

        const size_t totalSamples = slot.values.size();
        const double denomX = (totalSamples > 1) ? static_cast<double>(totalSamples - 1) : 1.0;

        for (const QPointF& pt : decimatedScratch_) {
            const double normX = (totalSamples > 1) ? (pt.x() / denomX) : 0.5;
            const double normY = constantRange ? 0.5 : std::clamp((pt.y() - yMin) / span, 0.0, 1.0);
            const double px = normX * w;
            const double py = padY + (1.0 - normY) * usableH;
            mappedScratch_.emplace_back(px, py);
        }

        writeRibbonGeometry(sNode, mappedScratch_, strokeW, dpr);
        totalVertices += sNode->geometry()->vertexCount();
    }

    // 4. Crosshair hairline
    updateFlatColor(crosshairNode, crosshairColor_);
    {
        QSGGeometry* cGeom = crosshairNode->geometry();
        const bool drawCrosshair = crosshairVisible_
            && w > 1.0
            && h > 1.0
            && crosshairX_ >= 0.0
            && crosshairX_ <= w
            && crosshairColor_.alpha() > 0;
        const int needed = drawCrosshair ? 2 : 0;
        if (cGeom->vertexCount() != needed) {
            cGeom->allocate(needed);
        }
        if (drawCrosshair) {
            auto* v = cGeom->vertexDataAsPoint2D();
            const float cx = snapToDevicePixel(crosshairX_, dpr);
            v[0].set(cx, snapToDevicePixel(0.0, dpr));
            v[1].set(cx, snapToDevicePixel(h, dpr));
        }
        crosshairNode->markDirty(QSGNode::DirtyGeometry);
        totalVertices += needed;
    }

    lastVertexCount_.store(totalVertices, std::memory_order_relaxed);
    renderRebuildCount_.fetch_add(1, std::memory_order_relaxed);
    return root;
}

} // namespace lcc::ui
