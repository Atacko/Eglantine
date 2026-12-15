// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "game/game_list.h"
#include "game/home_side_panel.h"
#include "game/search_field.h"
#include "qt_common/icons.h"

#include <algorithm>
#include <array>

#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>

#include "qt_common/game_list/model.h"

namespace {

constexpr int SideMargin = 16;
constexpr int ControlSpacing = 8;
constexpr int ModeIconSize = 18;
constexpr int SearchWidth = 280;
constexpr int SortMinWidth = 150;
constexpr int SortPadding = 12;
constexpr int SortGlyph = 16;

constexpr std::array<Settings::GameListMode, 3> Modes{
    Settings::GameListMode::TreeView, Settings::GameListMode::GridView,
    Settings::GameListMode::CarouselView};
constexpr std::array<const char*, 3> ModeIcons{"layout-list", "layout-grid",
                                               "gallery-horizontal-end"};

/// The icon size slider counts GameIconSizeStep steps up from the smallest size.
u32 IconSizeAt(int step) {
    return UISettings::MinGameIconSize + static_cast<u32>(step) * UISettings::GameIconSizeStep;
}

int IconSizeStep(u32 size) {
    return static_cast<int>((size - UISettings::MinGameIconSize) / UISettings::GameIconSizeStep);
}

constexpr std::array<int, 5> SortColumns{
    GameListModel::COLUMN_NAME, GameListModel::COLUMN_PLAY_TIME,
    GameListModel::COLUMN_FILE_TYPE, GameListModel::COLUMN_SIZE, GameListModel::COLUMN_PATH};

QString SortColumnName(int column) {
    switch (column) {
    case GameListModel::COLUMN_PLAY_TIME:
        return GameListSearchField::tr("Play Time");
    case GameListModel::COLUMN_FILE_TYPE:
        return GameListSearchField::tr("File Type");
    case GameListModel::COLUMN_SIZE:
        return GameListSearchField::tr("Size");
    case GameListModel::COLUMN_PATH:
        return GameListSearchField::tr("Path");
    default:
        return GameListSearchField::tr("Name");
    }
}

QColor WithAlpha(QColor color, int alpha) {
    color.setAlpha(alpha);
    return color;
}

/// Icon-only bar button (view modes), painted like the details panel's small tool buttons: a styled
/// QToolButton has its frame and icon laid out by the platform style, which draws the surface
/// inset and scales the glyph down, so the pill and the glyph are drawn here instead.
class BarButton : public QToolButton {
public:
    BarButton(int icon_size, QWidget* parent) : QToolButton{parent} {
        setIconSize(QSize(icon_size, icon_size));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setToolButtonStyle(Qt::ToolButtonIconOnly);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        const QPalette& pal = palette();
        const QColor text = pal.color(QPalette::WindowText);
        const bool hovered = underMouse();
        const bool pressed = isDown();

        const QColor accent = pal.color(QPalette::Highlight);
        const bool checked = isChecked();
        const QColor fill = checked   ? WithAlpha(accent, pressed ? 110 : (hovered ? 90 : 70))
                            : pressed ? WithAlpha(text, 45)
                            : hovered ? WithAlpha(text, 25)
                                      : QColor(Qt::transparent);
        const QColor border = checked ? accent : WithAlpha(text, 60);

        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(box, 8, 8);

        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(border, 1));
        p.drawRoundedRect(box, 8, 8);

        if (hasFocus() && keyboard_focus) {
            p.setPen(QPen(text, 2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(width() / 2.0 - 4, height() - 3),
                       QPointF(width() / 2.0 + 4, height() - 3));
        }

        const QSize glyph = iconSize();
        const QRect glyph_rect(
            QPoint((width() - glyph.width()) / 2, (height() - glyph.height()) / 2), glyph);
        const QIcon::Mode mode =
            !isEnabled() ? QIcon::Disabled : (hovered ? QIcon::Active : QIcon::Normal);
        icon().paint(&p, glyph_rect, Qt::AlignCenter, mode, QIcon::Off);
    }

    void enterEvent(QEnterEvent* event) override {
        update();
        QToolButton::enterEvent(event);
    }
    void leaveEvent(QEvent* event) override {
        update();
        QToolButton::leaveEvent(event);
    }

    void focusInEvent(QFocusEvent* event) override {
        keyboard_focus = event->reason() == Qt::TabFocusReason ||
                         event->reason() == Qt::BacktabFocusReason;
        QToolButton::focusInEvent(event);
        update();
    }

    void focusOutEvent(QFocusEvent* event) override {
        keyboard_focus = false;
        QToolButton::focusOutEvent(event);
        update();
    }

private:
    bool keyboard_focus = false;
};

/// The sort drop-down, painted like the settings' combo boxes (button fill, rounded, chevron at
/// the end) so it reads as clickable next to the search box.
class SortButton : public QToolButton {
public:
    explicit SortButton(QWidget* parent) : QToolButton{parent} {
        setPopupMode(QToolButton::InstantPopup);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        setIconSize(QSize(SortGlyph, SortGlyph));
    }

    QSize sizeHint() const override {
        const int text = fontMetrics().horizontalAdvance(this->text());
        const int width = SortPadding * 2 + SortGlyph * 2 + ControlSpacing * 2 + text;
        return {std::max(width, SortMinWidth), QToolButton::sizeHint().height()};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        const QPalette& pal = palette();
        const QColor text = pal.color(QPalette::ButtonText);
        const QColor accent = pal.color(QPalette::Highlight);
        const bool open = isDown();
        QColor fill = pal.color(QPalette::Button);
        if (open) {
            fill = fill.darker(115);
        } else if (underMouse()) {
            fill = fill.lighter(fill.lightness() < 128 ? 125 : 105);
        }

        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(hasFocus() || open ? accent : QColor(Qt::transparent), 1));
        p.setBrush(fill);
        p.drawRoundedRect(box, 9, 9);

        const int glyph_y = (height() - SortGlyph) / 2;
        icon().paint(&p, QRect(SortPadding, glyph_y, SortGlyph, SortGlyph));

        const QRect chevron(width() - SortPadding - SortGlyph, glyph_y, SortGlyph, SortGlyph);
        QtCommon::Icons::Get(QStringLiteral("chevron-down"), text).paint(&p, chevron);

        const int text_left = SortPadding + SortGlyph + ControlSpacing;
        const QRect text_rect(text_left, 0, chevron.left() - ControlSpacing - text_left, height());
        p.setPen(text);
        p.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(this->text(), Qt::ElideRight, text_rect.width()));
    }

    void enterEvent(QEnterEvent* event) override {
        update();
        QToolButton::enterEvent(event);
    }
    void leaveEvent(QEvent* event) override {
        update();
        QToolButton::leaveEvent(event);
    }
};

} // namespace

// TODO: Remove GameList dependence?
GameListSearchField::KeyReleaseEater::KeyReleaseEater(GameList* gamelist_, QObject* parent)
    : QObject(parent), gamelist{gamelist_} {}

// EventFilter in order to process systemkeys while editing the searchfield
bool GameListSearchField::KeyReleaseEater::eventFilter(QObject* obj, QEvent* event) {
    // If it isn't a KeyRelease event then continue with standard event processing
    if (event->type() != QEvent::KeyRelease)
        return QObject::eventFilter(obj, event);

    QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
    QString edit_filter_text = gamelist->search_field->edit_filter->text().toLower();

    // If the searchfield's text hasn't changed special function keys get checked
    // If no function key changes the searchfield's text the filter doesn't need to get reloaded
    if (edit_filter_text == edit_filter_text_old) {
        switch (keyEvent->key()) {
        // Escape: Resets the searchfield
        case Qt::Key_Escape: {
            if (edit_filter_text_old.isEmpty()) {
                return QObject::eventFilter(obj, event);
            } else {
                gamelist->search_field->edit_filter->clear();
                edit_filter_text.clear();
            }
            break;
        }
        // Return and Enter
        // If the enter key gets pressed first checks how many and which entry is visible
        // If there is only one result launch this game
        case Qt::Key_Return:
        case Qt::Key_Enter: {
            if (gamelist->search_field->visible == 1) {
                const QString file_path = gamelist->GetLastFilterResultItem();

                // To avoid loading error dialog loops while confirming them using enter
                // Also users usually want to run a different game after closing one
                gamelist->search_field->edit_filter->clear();
                edit_filter_text.clear();
                emit gamelist->GameChosen(file_path);
            } else {
                return QObject::eventFilter(obj, event);
            }
            break;
        }
        default:
            return QObject::eventFilter(obj, event);
        }
    }
    edit_filter_text_old = edit_filter_text;
    return QObject::eventFilter(obj, event);
}

void GameListSearchField::setFilterResult(int visible_, int total_) {
    visible = visible_;
    total = total_;

    label_filter_result->setText(tr("%1 of %n result(s)", "", total).arg(visible));
    label_filter_result->setVisible(!edit_filter->text().isEmpty());
}

QString GameListSearchField::filterText() const {
    return edit_filter->text();
}

void GameListSearchField::clear() {
    edit_filter->clear();
}

void GameListSearchField::AddTrailingWidget(QWidget* widget) {
    layout_filter->addWidget(widget);
}

void GameListSearchField::setFocus() {
    if (edit_filter->isVisible()) {
        edit_filter->setFocus();
    }
}

GameListSearchField::GameListSearchField(GameList* parent) : QWidget{parent} {
    auto* const key_release_eater = new KeyReleaseEater(parent, this);
    layout_filter = new QHBoxLayout;
    layout_filter->setContentsMargins(SideMargin, 8, SideMargin, 8);
    layout_filter->setSpacing(ControlSpacing);

    // View modes, as an exclusive row of icon buttons.
    mode_group = new QButtonGroup(this);
    mode_group->setExclusive(true);
    for (int i = 0; i < static_cast<int>(Modes.size()); ++i) {
        auto* button = new BarButton(ModeIconSize, this);
        button->setCheckable(true);
        mode_buttons[i] = button;
        mode_group->addButton(button, i);
        layout_filter->addWidget(button);
    }
    connect(mode_group, &QButtonGroup::idClicked, this,
            [this](int id) { emit ModeRequested(Modes[id]); });

    layout_filter->addSpacing(ControlSpacing);
    icon_size_slider = new QSlider(Qt::Horizontal, this);
    icon_size_slider->setRange(0, IconSizeStep(UISettings::MaxGameIconSize));
    icon_size_slider->setPageStep(1);
    icon_size_slider->setTickPosition(QSlider::NoTicks);
    icon_size_slider->setFixedWidth(140);
    connect(icon_size_slider, &QSlider::valueChanged, this, [this](int step) {
        icon_size_slider->setToolTip(tr("Icon size: %1 px").arg(IconSizeAt(step)));
        emit IconSizeRequested(IconSizeAt(step));
    });
    layout_filter->addWidget(icon_size_slider);

    show_names = new QCheckBox(this);
    connect(show_names, &QCheckBox::clicked, this, [this] { emit ShowNamesToggled(); });
    layout_filter->addWidget(show_names);

    layout_filter->addStretch(1);

    label_filter_result = new QLabel;
    label_filter_result->hide();
    layout_filter->addWidget(label_filter_result);

    sort_menu = new QMenu(this);
    sort_button = new SortButton(this);
    sort_button->setMenu(sort_menu);
    layout_filter->addWidget(sort_button);

    customize_button = new BarButton(ModeIconSize, this);
    customize_button->setCheckable(true);
    layout_filter->addWidget(customize_button);

    edit_filter = new QLineEdit;
    edit_filter->clear();
    edit_filter->installEventFilter(key_release_eater);
    edit_filter->setClearButtonEnabled(true);
    edit_filter->setFixedWidth(SearchWidth);
    edit_filter->addAction(QtCommon::Icons::Get(QStringLiteral("search")),
                           QLineEdit::LeadingPosition);
    connect(edit_filter, &QLineEdit::textChanged, parent, &GameList::OnTextChanged);
    layout_filter->addWidget(edit_filter);
    setLayout(layout_filter);
    RefreshResultPalette();
    RefreshStyles();
    RetranslateUI();
}

void GameListSearchField::SyncState(Settings::GameListMode mode, int column, Qt::SortOrder order) {
    for (int i = 0; i < static_cast<int>(Modes.size()); ++i) {
        mode_buttons[i]->setChecked(Modes[i] == mode);
    }

    const bool tree = mode == Settings::GameListMode::TreeView;
    const bool names = UISettings::values.show_game_name.GetValue();
    {
        const QSignalBlocker blocker(icon_size_slider);
        const u32 size = UISettings::GameIconSize(mode);
        icon_size_slider->setMaximum(IconSizeStep(UISettings::MaxGameIconSizeForMode(mode)));
        icon_size_slider->setValue(IconSizeStep(size));
        icon_size_slider->setToolTip(tr("Icon size: %1 px").arg(size));
    }
    {
        const QSignalBlocker blocker(show_names);
        show_names->setChecked(names);
    }
    show_names->setVisible(!tree);

    sort_column = column;
    sort_order = order;
    RebuildSortMenu();
}

void GameListSearchField::RebuildSortMenu() {
    sort_menu->clear();
    auto* columns = new QActionGroup(sort_menu);
    for (const int column : SortColumns) {
        QAction* action = sort_menu->addAction(SortColumnName(column));
        action->setCheckable(true);
        action->setChecked(column == sort_column);
        columns->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, column] { emit SortRequested(column, sort_order); });
    }
    sort_menu->addSeparator();
    auto* orders = new QActionGroup(sort_menu);
    for (const auto& [label, order] : {std::pair{tr("Ascending"), Qt::AscendingOrder},
                                       std::pair{tr("Descending"), Qt::DescendingOrder}}) {
        QAction* action = sort_menu->addAction(label);
        action->setCheckable(true);
        action->setChecked(order == sort_order);
        orders->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, order] { emit SortRequested(sort_column, order); });
    }

    sort_button->setText(SortColumnName(sort_column));
    sort_button->updateGeometry();
    sort_button->setIcon(QtCommon::Icons::Get(sort_order == Qt::AscendingOrder
                                                  ? QStringLiteral("arrow-up-narrow-wide")
                                                  : QStringLiteral("arrow-down-wide-narrow")));
}

void GameListSearchField::RefreshResultPalette() {
    // Muted like the details panel's secondary text. The application palette is the source so a
    // label muted under the previous theme does not keep that theme's ink after a switch.
    QPalette pal = label_filter_result->palette();
    QColor color = QApplication::palette().color(QPalette::WindowText);
    color.setAlpha(160);
    pal.setColor(QPalette::WindowText, color);
    label_filter_result->setPalette(pal);
}

void GameListSearchField::RefreshStyles() {
    const QPalette& pal = palette();
    // The search box keeps the application style sheet, so it is sized like the settings'
    // inputs; the other controls take its height to line up with it.
    edit_filter->ensurePolished();
    const int height = edit_filter->sizeHint().height();
    sort_button->setFixedHeight(height);
    customize_button->setFixedSize(height, height);
    customize_button->setIcon(
        QtCommon::Icons::Get(QStringLiteral("customize"), pal.color(QPalette::WindowText)));
    customize_button->update();
    sort_button->updateGeometry();
    for (int i = 0; i < static_cast<int>(Modes.size()); ++i) {
        mode_buttons[i]->setFixedSize(height, height);
        mode_buttons[i]->setIcon(QtCommon::Icons::Get(QString::fromLatin1(ModeIcons[i]),
                                                      pal.color(QPalette::WindowText)));
        mode_buttons[i]->update();
    }
    sort_button->update();
}

void GameListSearchField::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        RetranslateUI();
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        // Setting child style sheets while Qt is still applying the change crashes it, so the
        // palette and styles follow on the next event loop turn.
        if (!style_refresh_queued) {
            style_refresh_queued = true;
            QMetaObject::invokeMethod(
                this,
                [this] {
                    style_refresh_queued = false;
                    RefreshResultPalette();
                    RefreshStyles();
                },
                Qt::QueuedConnection);
        }
    }

    QWidget::changeEvent(event);
}

void GameListSearchField::RetranslateUI() {
    edit_filter->setPlaceholderText(tr("Search..."));
    mode_buttons[0]->setToolTip(tr("Tree View"));
    mode_buttons[1]->setToolTip(tr("Grid View"));
    mode_buttons[2]->setToolTip(tr("Carousel View"));
    customize_button->setToolTip(tr("Customize Home Screen"));
    show_names->setText(tr("Show Names"));
    RebuildSortMenu();
}
