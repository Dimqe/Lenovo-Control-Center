import QtQuick
import QtTest
import LegionControlCenter.DesignSystem
import LegionControlCenter.Charts

Item {
    id: root
    width: 640
    height: 360

    LccLineChart {
        id: lineChart
        width: 400
        height: 180
        gridColor: Theme.chartGrid
        crosshairColor: Theme.borderStrong
        reducedMotion: Theme.reducedMotion
        minValue: 0
        maxValue: 100
    }

    LccSparklineChart {
        id: sparkline
        y: 200
        width: 240
        height: 60
        lineColor: Theme.chartGpu
        fillColor: Qt.rgba(Theme.chartGpu.r, Theme.chartGpu.g, Theme.chartGpu.b, 0.12)
        reducedMotion: Theme.reducedMotion
        minValue: 0
        maxValue: 100
        autoScale: false
    }

    LccSparkline {
        id: sparklineAlias
        x: 260
        y: 200
        width: 160
        height: 48
        lineColor: Theme.chartCpu
        fillColor: Qt.rgba(Theme.chartCpu.r, Theme.chartCpu.g, Theme.chartCpu.b, 0.12)
    }

    TestCase {
        name: "ChartsSceneGraphTests"
        when: windowShown

        function renderFrames(count) {
            for (var i = 0; i < count; ++i) {
                waitForRendering(root, 2000)
            }
        }

        function test_01_empty_and_single_point() {
            lineChart.clearSeries()
            sparkline.clear()
            renderFrames(2)

            compare(lineChart.seriesCount, 0)
            compare(sparkline.pointCount, 0)
            compare(sparkline.lastVertexCount, 0)

            // Single point on both charts
            lineChart.series = [{ values: [50], color: Theme.chartCpu, visible: true }]
            sparkline.values = [42]
            renderFrames(2)

            compare(lineChart.seriesCount, 1)
            compare(sparkline.pointCount, 1)
            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)
        }

        function test_02_max_600_points_and_clamping() {
            var pts = []
            for (var i = 0; i < 750; ++i) {
                pts.push((i % 100))
            }

            lineChart.series = [
                { values: pts, color: Theme.chartCpu, visible: true },
                { values: pts, color: Theme.chartGpu, visible: true },
                { values: pts, color: Theme.chartRam, visible: true },
                { values: pts, color: Theme.chartAux, visible: true }
            ]
            sparkline.values = pts
            sparklineAlias.values = pts
            renderFrames(2)

            compare(lineChart.seriesCount, 4)
            compare(lineChart.series[0].values.length, 600)
            compare(sparkline.pointCount, 600)
            compare(sparklineAlias.pointCount, 600)
            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)
        }

        function test_03_resize_and_dpr() {
            var prevRebuilds = lineChart.renderRebuildCount
            lineChart.width = 520
            lineChart.height = 220
            lineChart.devicePixelRatioOverride = 1.25
            sparkline.width = 300
            sparkline.height = 80
            sparkline.devicePixelRatioOverride = 1.5
            renderFrames(2)

            compare(lineChart.effectiveDpr, 1.25)
            compare(sparkline.effectiveDpr, 1.5)
            verify(lineChart.renderRebuildCount > prevRebuilds)
            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)

            lineChart.devicePixelRatioOverride = 0
            sparkline.devicePixelRatioOverride = 0
            renderFrames(1)
        }

        function test_04_theme_colors_crosshair_and_reduced_motion() {
            lineChart.gridColor = Theme.borderDefault
            lineChart.crosshairColor = Theme.accentFocus
            lineChart.crosshairX = 120
            lineChart.crosshairVisible = true
            lineChart.reducedMotion = true
            sparkline.lineColor = Theme.chartAux
            sparkline.showFill = false
            sparkline.reducedMotion = true
            renderFrames(2)

            compare(lineChart.reducedMotion, true)
            compare(sparkline.reducedMotion, true)
            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)

            lineChart.crosshairVisible = false
            sparkline.showFill = true
            renderFrames(1)
        }

        function test_05_scene_graph_invalidation_and_recreation() {
            // Hide/show + window releaseResources forces scene graph teardown & rebuild
            lineChart.visible = false
            sparkline.visible = false
            renderFrames(1)

            if (root.Window.window) {
                root.Window.window.releaseResources()
            }

            lineChart.visible = true
            sparkline.visible = true
            lineChart.update()
            sparkline.update()
            renderFrames(2)

            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)
        }

        function test_06_repeated_updates_stability() {
            var startRebuilds = sparkline.renderRebuildCount
            for (var i = 0; i < 120; ++i) {
                lineChart.appendPoint(0, (i * 7) % 100)
                sparkline.appendValue((i * 11) % 100)
            }
            renderFrames(2)

            compare(sparkline.pointCount, 600)
            verify(sparkline.renderRebuildCount > startRebuilds)
            verify(lineChart.lastVertexCount > 0)
            verify(sparkline.lastVertexCount > 0)
        }
    }
}
