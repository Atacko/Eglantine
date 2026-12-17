// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QFrame>

class QLabel;
class QScrollArea;

class HomeSidePanel : public QFrame {
    Q_OBJECT

public:
    static constexpr int PanelWidth = 340;
    static constexpr int MinPanelWidth = 280;
    static constexpr int MaxPanelWidth = 800;

    explicit HomeSidePanel(QWidget* parent = nullptr);

    QSize sizeHint() const override;

    int PreferredWidth() const {
        return preferred_width;
    }
    void SetPreferredWidth(int width);

signals:
    void CloseRequested();
    void WidthDragged(int width);
    void WidthChosen(int width);

protected:
    QWidget* Content() const {
        return content;
    }

    void SetFooter(QWidget* footer);

    static QLabel* MakeHeading(QWidget* parent, qreal scale = 1.15);

    virtual void OnPaletteChanged() {}
    virtual void OnLanguageChanged() {}

    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    friend class HomeSidePanelGrip;

    int ClampWidth(int width) const;

    QWidget* grip = nullptr;
    int preferred_width = PanelWidth;
    QScrollArea* scroll = nullptr;
    QWidget* content = nullptr;
    QWidget* footer = nullptr;
    bool palette_refresh_queued = false;
    bool language_refresh_queued = false;
};
