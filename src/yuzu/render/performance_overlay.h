// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QFont>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include "common/common_types.h"
#include "yuzu/render/perf_overlay_layout.h"
#include "yuzu/render/perf_sampler.h"

namespace Core {
struct PerfStatsResults;
class System;
}

class QImage;
class QPainter;
class QWindow;
class PerformanceOverlaySurface;

enum class PerfOverlayPosition : u8 {
    TopLeft = 0,
    TopRight = 1,
    BottomLeft = 2,
    BottomRight = 3,
};

struct PerfOverlayOptions {
    std::string layout = std::string{PerfOverlayDefaultLayout};
    PerfOverlayPosition position = PerfOverlayPosition::TopLeft;
};

class PerformanceOverlay : public QWidget {
    Q_OBJECT

public:
    using OptionsProvider = std::function<PerfOverlayOptions()>;

    explicit PerformanceOverlay(Core::System& system, QWidget* parent = nullptr,
                                QWidget* render_window = nullptr);
    ~PerformanceOverlay() override;

    void setVisible(bool visible) override;
    void resetPosition();
    QRect VisibleGeometry() const;
    void updateStats(const Core::PerfStatsResults& results);
    QImage RenderImage(const Core::PerfStatsResults& results);

    void SetOptions(PerfOverlayOptions options);
    void SetOptionsProvider(OptionsProvider provider);

    void Paint(QPainter& p, const QSize& size);
    void DragStart(const QPoint& local);
    void DragMove(const QPoint& local, const QPoint& global);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct FrameStats {
        bool valid = false;
        double fps = 0.0;
        double avg_ms = 0.0;
        double max_ms = 0.0;
        double median_ms = 0.0;
        double low1_fps = 0.0;
        double low01_fps = 0.0;
        int hitches = 0;
    };

    void Tick();
    void SetActive(bool active);
    void PlaceSurface();
    bool RenderSurfaceShown() const;
    QString Limiter() const;
    QStringList LimiterLines(int width) const;
    std::vector<PerfThreadGroup> ShownThreads(int& hidden) const;
    int ThreadColumns(size_t rows) const;
    bool HasCpuSpec() const;
    bool HasGpuSpec() const;
    bool HasTemps() const;
    int SectionHeight(PerfOverlayItem item, bool reserve_missing = false) const;
    int ContentHeight(bool reserve_missing = false) const;
    void SyncPanelSize();
    QPoint CornerOffset() const;
    void UpdatePosition();

    Core::System& m_system;
    bool m_embedded = false;
    QPointer<QWidget> m_renderWindow;
    QPointer<PerformanceOverlaySurface> m_surface;
    bool m_surface_wanted = false;
    QPoint m_offset{25, 75};
    QPoint m_drag_start_pos;

    QTimer m_timer;
    std::unique_ptr<PerfSampler> m_sampler;

    QString m_title;
    QFont m_font;
    QFont m_bold;
    QFont m_big;

    PerfOverlayOptions m_options;
    OptionsProvider m_options_provider;
    std::vector<PerfOverlayEntry> m_layout;
    QString m_gpu_name;
    int m_panel_height = 0;
    PerfOverlayPosition m_position = PerfOverlayPosition::TopLeft;
    bool m_dragged = false;

    std::vector<double> m_graph_ms;
    FrameStats m_frames;
    PerfHostSnapshot m_host;
    std::optional<u64> m_vram_used;
    u64 m_vram_total = 0;
    std::optional<double> m_speed;
    QString m_limiter;

signals:
    void closed();
};
