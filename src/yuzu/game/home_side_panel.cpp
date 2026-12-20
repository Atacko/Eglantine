// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>

#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>

#include "yuzu/game/home_side_panel.h"

class HomeSidePanelGrip : public QWidget {
public:
    static constexpr int Width = 6;

    explicit HomeSidePanelGrip(HomeSidePanel* panel_) : QWidget{panel_}, panel{panel_} {
        setCursor(Qt::SizeHorCursor);
        setMouseTracking(true);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        dragging = true;
        press_x = event->globalPosition().x();
        press_width = panel->PreferredWidth();
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!dragging) {
            return;
        }
        const int width =
            panel->ClampWidth(press_width + qRound(press_x - event->globalPosition().x()));
        if (width != panel->PreferredWidth()) {
            panel->preferred_width = width;
            panel->updateGeometry();
            emit panel->WidthDragged(width);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!dragging || event->button() != Qt::LeftButton) {
            return;
        }
        dragging = false;
        update();
        emit panel->WidthChosen(panel->PreferredWidth());
    }

    void enterEvent(QEnterEvent*) override {
        hovered = true;
        update();
    }

    void leaveEvent(QEvent*) override {
        hovered = false;
        update();
    }

    void paintEvent(QPaintEvent*) override {
        if (hovered || dragging) {
            QPainter p(this);
            p.fillRect(QRect(0, 0, 2, height()), palette().color(QPalette::Highlight));
        }
    }

private:
    HomeSidePanel* panel;
    qreal press_x = 0.0;
    int press_width = 0;
    bool dragging = false;
    bool hovered = false;
};

HomeSidePanel::HomeSidePanel(QWidget* parent) : QFrame{parent} {
    setFrameShape(QFrame::NoFrame);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    setMinimumWidth(0);
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Window);
    setFocusPolicy(Qt::StrongFocus);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 0, 0, 0);
    outer->setSpacing(0);

    scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);

    content = new QWidget(scroll);
    scroll->setWidget(content);

    grip = new HomeSidePanelGrip(this);
    grip->raise();
}

QSize HomeSidePanel::sizeHint() const {
    return {preferred_width, QFrame::sizeHint().height()};
}

int HomeSidePanel::ClampWidth(int width) const {
    int limit = MaxPanelWidth;
    if (parentWidget()) {
        limit = std::min(limit, parentWidget()->width() - 240);
    }
    return std::clamp(width, MinPanelWidth, std::max(MinPanelWidth, limit));
}

void HomeSidePanel::SetPreferredWidth(int width) {
    preferred_width = std::clamp(width, MinPanelWidth, MaxPanelWidth);
    updateGeometry();
}

void HomeSidePanel::resizeEvent(QResizeEvent* event) {
    QFrame::resizeEvent(event);
    grip->setGeometry(0, 0, HomeSidePanelGrip::Width, height());
    grip->raise();
}

void HomeSidePanel::SetFooter(QWidget* footer_) {
    footer = footer_;
    layout()->addWidget(footer);
}

QLabel* HomeSidePanel::MakeHeading(QWidget* parent, qreal scale) {
    auto* label = new QLabel(parent);
    QFont font = label->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * scale);
    label->setFont(font);
    return label;
}

void HomeSidePanel::paintEvent(QPaintEvent* event) {
    QFrame::paintEvent(event);
    const QColor color = palette().color(QPalette::Midlight);
    QPainter p(this);
    p.fillRect(QRect(0, 0, 1, height()), color);
    if (footer && footer->isVisible()) {
        p.fillRect(QRect(1, footer->geometry().top(), width() - 1, 1), color);
    }
}

void HomeSidePanel::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        emit CloseRequested();
        return;
    }
    QFrame::keyPressEvent(event);
}

void HomeSidePanel::changeEvent(QEvent* event) {
    const auto queue = [this](bool& flag, void (HomeSidePanel::*hook)()) {
        if (flag) {
            return;
        }
        flag = true;
        QMetaObject::invokeMethod(
            this,
            [this, &flag, hook] {
                flag = false;
                (this->*hook)();
            },
            Qt::QueuedConnection);
    };
    switch (event->type()) {
    case QEvent::LanguageChange:
        queue(language_refresh_queued, &HomeSidePanel::OnLanguageChanged);
        break;
    case QEvent::PaletteChange:
    case QEvent::StyleChange:
        queue(palette_refresh_queued, &HomeSidePanel::OnPaletteChanged);
        update();
        break;
    default:
        break;
    }
    QFrame::changeEvent(event);
}
