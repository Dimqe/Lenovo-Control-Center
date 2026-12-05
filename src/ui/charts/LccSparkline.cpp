#include "LccSparkline.hpp"

#include <QQuickWindow>
#include <QSGFlatColorMaterial>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGNode>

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

void decimateSparkline(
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

QSGGeometryNode* createStripNode(const QColor& color) {
    auto* node = new QSGGeometryNode();
    auto* geom = new QSGGeometry(QSGGeometry::defaultAttributes_Point2D(), 0);
    geom->setDrawingMode(QSGGeometry::DrawTriangleStrip);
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

void writeFillGeometry(
    QSGGeometryNode* node,
    const std::vector<QPointF>& pts,
    double bottomY,
    double dpr) {
    QSGGeometry* geom = node->geometry();
    if (pts.size() < 2) {
        if (geom->vertexCount() != 0) {
            geom->allocate(0);
        }
        node->markDirty(QSGNode::DirtyGeometry);
        return;
    }

    const int needed = static_cast<int>(pts.size() * 2);
    if (geom->vertexCount() != needed) {
        geom->allocate(needed);
    }
    auto* v = geom->vertexDataAsPoint2D();
    const float baseY = snapToDevicePixel(bottomY, dpr);
    for (size_t i = 0; i < pts.size(); ++i) {
        const float px = snapToDevicePixel(pts[i].x(), dpr);
        const float py = snapToDevicePixel(pts[i].y(), dpr);
        v[i * 2].set(px, py);
        v[i * 2 + 1].set(px, baseY);
    }
    node->markDirty(QSGNode::DirtyGeometry);
}

void writeStrokeGeometry(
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
        v[i * 2].set(
            snapToDevicePixel(pts[i].x() + nx * halfW, dpr),
            snapToDevicePixel(pts[i].y() + ny * halfW, dpr));
        v[i * 2 + 1].set(
            snapToDevicePixel(pts[i].x() - nx * halfW, dpr),
            snapToDevicePixel(pts[i].y() - ny * halfW, dpr));
    }
    node->markDirty(QSGNode::DirtyGeometry);
}

} // namespace

LccSparklineChart::LccSparklineChart(QQuickItem* parent)
    : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setClip(true);
    values_.reserve(kMaxPointsLimit);
    decimatedScratch_.reserve(kMaxPointsLimit);
    mappedScratch_.reserve(kMaxPointsLimit);
}

QVariantList LccSparklineChart::values() const {
    QVariantList result;
    result.reserve(static_cast<qsizetype>(values_.size()));
    for (double v : values_) {
        result.append(v);
    }
    return result;
}

void LccSparklineChart::setValues(const QVariantList& list) {
    const int total = static_cast<int>(list.size());
    const int start = std::max(0, total - maxPoints_);
    const int keep = total - start;

    values_.clear();
    values_.reserve(static_cast<size_t>(keep));
    for (int i = start; i < total; ++i) {
        values_.push_back(list[i].toDouble());
    }

    emit valuesChanged();
    update();
}

void LccSparklineChart::setValuesVector(const QVector<double>& values) {
    const int total = static_cast<int>(values.size());
    const int start = std::max(0, total - maxPoints_);
    const int keep = total - start;

    values_.clear();
    values_.reserve(static_cast<size_t>(keep));
    for (int i = start; i < total; ++i) {
        values_.push_back(values[i]);
    }

    emit valuesChanged();
    update();
}

void LccSparklineChart::appendValue(double value) {
    if (static_cast<int>(values_.size()) >= maxPoints_) {
        const size_t excess = values_.size() - static_cast<size_t>(maxPoints_) + 1u;
        values_.erase(values_.begin(), values_.begin() + static_cast<std::ptrdiff_t>(excess));
    }
    values_.push_back(value);
    emit valuesChanged();
    update();
}

void LccSparklineChart::clear() {
    if (values_.empty()) {
        return;
    }
    values_.clear();
    emit valuesChanged();
    update();
}

void LccSparklineChart::setLineColor(const QColor& color) {
    if (lineColor_ == color) {
        return;
    }
    lineColor_ = color;
    emit lineColorChanged();
    update();
}

void LccSparklineChart::setFillColor(const QColor& color) {
    if (fillColor_ == color) {
        return;
    }
    fillColor_ = color;
    emit fillColorChanged();
    update();
}

void LccSparklineChart::setShowFill(bool enabled) {
    if (showFill_ == enabled) {
        return;
    }
    showFill_ = enabled;
    emit showFillChanged();
    update();
}

void LccSparklineChart::setMinValue(double value) {
    if (!std::isfinite(value) || minValue_ == value) {
        return;
    }
    minValue_ = value;
    emit rangeChanged();
    update();
}

void LccSparklineChart::setMaxValue(double value) {
    if (!std::isfinite(value) || maxValue_ == value) {
        return;
    }
    maxValue_ = value;
    emit rangeChanged();
    update();
}

void LccSparklineChart::setAutoScale(bool enabled) {
    if (autoScale_ == enabled) {
        return;
    }
    autoScale_ = enabled;
    emit rangeChanged();
    update();
}

void LccSparklineChart::setLineWidth(qreal width) {
    const qreal clamped = std::clamp<qreal>(width, 0.5, 6.0);
    if (qFuzzyCompare(lineWidth_, clamped)) {
        return;
    }
    lineWidth_ = clamped;
    emit lineWidthChanged();
    update();
}

void LccSparklineChart::setReducedMotion(bool enabled) {
    if (reducedMotion_ == enabled) {
        return;
    }
    reducedMotion_ = enabled;
    emit reducedMotionChanged();
    update();
}

void LccSparklineChart::setMaxPoints(int limit) {
    const int clamped = std::clamp(limit, 2, kMaxPointsLimit);
    if (maxPoints_ == clamped) {
        return;
    }
    maxPoints_ = clamped;
    if (static_cast<int>(values_.size()) > maxPoints_) {
        const size_t excess = values_.size() - static_cast<size_t>(maxPoints_);
        values_.erase(values_.begin(), values_.begin() + static_cast<std::ptrdiff_t>(excess));
        emit valuesChanged();
    }
    emit maxPointsChanged();
    update();
}

void LccSparklineChart::setDevicePixelRatioOverride(qreal dpr) {
    const qreal sanitized = (std::isfinite(dpr) && dpr > 0.0) ? dpr : 0.0;
    if (qFuzzyCompare(dprOverride_, sanitized)) {
        return;
    }
    dprOverride_ = sanitized;
    emit dprChanged();
    update();
}

qreal LccSparklineChart::effectiveDpr() const noexcept {
    if (dprOverride_ > 0.0) {
        return dprOverride_;
    }
    return windowDpr_ > 0.0 ? windowDpr_ : 1.0;
}

void LccSparklineChart::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        update();
    }
}

void LccSparklineChart::itemChange(ItemChange change, const ItemChangeData& value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        reconnectWindowSignals(value.window);
        updateWindowDpr();
    } else if (change == ItemDevicePixelRatioHasChanged) {
        updateWindowDpr();
    }
}

void LccSparklineChart::releaseResources() {
    lastVertexCount_.store(0, std::memory_order_relaxed);
}

void LccSparklineChart::reconnectWindowSignals(QQuickWindow* win) {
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

void LccSparklineChart::updateWindowDpr() {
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

QSGNode* LccSparklineChart::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* /*data*/) {
    // Root node layout:
    //   child 0: fillNode (DrawTriangleStrip)
    //   child 1: strokeNode (DrawTriangleStrip)
    constexpr int kExpectedChildren = 2;

    QSGNode* root = oldNode;
    if (root == nullptr || root->childCount() != kExpectedChildren) {
        delete root;
        root = new QSGNode();
        root->appendChildNode(createStripNode(fillColor_));
        root->appendChildNode(createStripNode(lineColor_));
    }

    auto* fillNode = static_cast<QSGGeometryNode*>(root->childAtIndex(0));
    auto* strokeNode = static_cast<QSGGeometryNode*>(root->childAtIndex(1));

    const double w = static_cast<double>(width());
    const double h = static_cast<double>(height());
    const double dpr = static_cast<double>(effectiveDpr());
    const double strokeW = computeClampedLineWidth(lineWidth_, dpr);
    const double padY = std::max(strokeW, 1.0);

    updateFlatColor(fillNode, fillColor_);
    updateFlatColor(strokeNode, lineColor_);

    if (values_.empty() || w <= 1.0 || h <= 1.0 || lineColor_.alpha() == 0) {
        mappedScratch_.clear();
        writeFillGeometry(fillNode, mappedScratch_, h, dpr);
        writeStrokeGeometry(strokeNode, mappedScratch_, strokeW, dpr);
        lastVertexCount_.store(0, std::memory_order_relaxed);
        renderRebuildCount_.fetch_add(1, std::memory_order_relaxed);
        return root;
    }

    double yMin = minValue_;
    double yMax = maxValue_;
    if (autoScale_) {
        bool found = false;
        double dMin = 0.0;
        double dMax = 0.0;
        for (double val : values_) {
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
        if (found) {
            yMin = dMin;
            yMax = dMax;
        }
    }

    const double span = yMax - yMin;
    const bool constantRange = (!std::isfinite(span) || std::abs(span) < 1e-9);
    const double usableH = std::max(1.0, h - 2.0 * padY);

    decimateSparkline(values_, w * dpr, decimatedScratch_);
    mappedScratch_.clear();
    mappedScratch_.reserve(decimatedScratch_.size());

    const size_t totalSamples = values_.size();
    const double denomX = (totalSamples > 1) ? static_cast<double>(totalSamples - 1) : 1.0;

    for (const QPointF& pt : decimatedScratch_) {
        const double normX = (totalSamples > 1) ? (pt.x() / denomX) : 0.5;
        const double normY = constantRange ? 0.5 : std::clamp((pt.y() - yMin) / span, 0.0, 1.0);
        mappedScratch_.emplace_back(normX * w, padY + (1.0 - normY) * usableH);
    }

    if (showFill_ && fillColor_.alpha() > 0) {
        writeFillGeometry(fillNode, mappedScratch_, h, dpr);
    } else {
        std::vector<QPointF> empty;
        writeFillGeometry(fillNode, empty, h, dpr);
    }
    writeStrokeGeometry(strokeNode, mappedScratch_, strokeW, dpr);

    const int totalVertices = fillNode->geometry()->vertexCount() + strokeNode->geometry()->vertexCount();
    lastVertexCount_.store(totalVertices, std::memory_order_relaxed);
    renderRebuildCount_.fetch_add(1, std::memory_order_relaxed);
    return root;
}

} // namespace lcc::ui
