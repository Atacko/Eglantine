// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cmath>
#include <numbers>

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QToolTip>
#include <QUrl>
#include <QGuiApplication>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScroller>
#include <QScrollerProperties>
#include <QStyledItemDelegate>
#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#endif

#include "qt_common/config/uisettings.h"
#include "qt_common/game_list/game_list_p.h"
#include "qt_common/game_list/model.h"
#include "qt_common/icons.h"
#include "yuzu/game/common.h"
#include "yuzu/game/game_tree.h"

namespace {

/// Gap between a game card and the view's edges, and between neighbouring cards.
constexpr int CardMarginX = 8;
constexpr int CardMarginY = 3;
constexpr int CardPadding = 10;
constexpr qreal CardRadius = 6.0;
constexpr int IconTextGap = 12;
constexpr int LineGap = 3;
/// Directory headers: glyph sizes and the space above each header.
constexpr int SectionGlyph = 16;
constexpr int SectionIcon = 20;
constexpr int SectionTop = 12;
constexpr int SectionBottom = 4;

QColor Mix(const QColor& from, const QColor& to, qreal amount) {
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * amount,
                            from.greenF() + (to.greenF() - from.greenF()) * amount,
                            from.blueF() + (to.blueF() - from.blueF()) * amount,
                            from.alphaF() + (to.alphaF() - from.alphaF()) * amount);
}

/// Colours for the cards and headers, taken from the application palette (the user's theme).
/// The view's own palette can't be used: its transparent style sheet background turns Window and
/// Base into transparent black.
struct Surface {
    QColor card;
    QColor hover;
    QColor selected;
    QColor selected_unfocused;
    QColor accent;
    QColor text;
    QColor muted;
    QColor divider;
};

Surface ThemeSurface() {
    const QPalette palette = QGuiApplication::palette();
    const QColor window = palette.color(QPalette::Window);
    const QColor text = palette.color(QPalette::Text);
    const QColor accent = palette.color(QPalette::Highlight);

    // One step above the window, as the theme's buttons are; themes whose buttons match the
    // window get a small lift towards the text colour instead.
    QColor card = Mix(window, palette.color(QPalette::Button), 0.8);
    if (std::abs(qGray(card.rgb()) - qGray(window.rgb())) < 8) {
        card = Mix(window, text, 0.07);
    }
    card.setAlpha(240);

    Surface surface;
    surface.card = card;
    surface.hover = Mix(card, accent, 0.12);
    surface.selected = Mix(card, accent, 0.30);
    surface.selected_unfocused = Mix(card, accent, 0.18);
    surface.hover.setAlpha(240);
    surface.selected.setAlpha(245);
    surface.selected_unfocused.setAlpha(245);
    surface.accent = accent;
    surface.text = text;
    surface.muted = Mix(text, card, 0.38);
    surface.muted.setAlpha(255);
    surface.divider = Mix(card, text, 0.16);
    surface.divider.setAlpha(255);
    return surface;
}

GameListItemType RowType(const QModelIndex& index) {
    return index.sibling(index.row(), 0).data(GameListItem::TypeRole).value<GameListItemType>();
}

QPolygonF StarPolygon(const QPointF& center, qreal radius) {
    QPolygonF polygon;
    for (int i = 0; i < 10; ++i) {
        const qreal r = i % 2 == 0 ? radius : radius * 0.45;
        const qreal angle = -std::numbers::pi / 2 + i * std::numbers::pi / 5;
        polygon << QPointF(center.x() + r * std::cos(angle), center.y() + r * std::sin(angle));
    }
    return polygon;
}

/// Width of the details segment at the right end of a card.
int DetailsWidth(const QFontMetrics& metrics) {
    return metrics.averageCharWidth() * 18;
}

/// Play time, file type and size, as shown in a card's details segment. Respects the game list's
/// column settings, which choose the lines here.
QStringList DetailLines(const QModelIndex& index) {
    QStringList lines;
    if (UISettings::values.show_play_time) {
        const u64 seconds = index.sibling(index.row(), GameListModel::COLUMN_PLAY_TIME)
                                .data(GameListItemPlayTime::PlayTimeRole)
                                .toULongLong();
        if (seconds == 0) {
            lines << QCoreApplication::translate("GameTree", "Never played");
        } else if (seconds < 60) {
            lines << QCoreApplication::translate("GameTree", "Played < 1m");
        } else if (seconds < 3600) {
            lines << QCoreApplication::translate("GameTree", "Played %1m").arg(seconds / 60);
        } else {
            lines << QCoreApplication::translate("GameTree", "Played %1h %2m")
                         .arg(seconds / 3600)
                         .arg((seconds / 60) % 60);
        }
    }
    if (UISettings::values.show_types) {
        const QString type =
            index.sibling(index.row(), GameListModel::COLUMN_FILE_TYPE).data().toString();
        if (!type.isEmpty()) {
            lines << type;
        }
    }
    if (UISettings::values.show_size) {
        const QString size =
            index.sibling(index.row(), GameListModel::COLUMN_SIZE).data().toString();
        if (!size.isEmpty()) {
            lines << size;
        }
    }
    return lines;
}

/// Draws @p lines from the top of @p rect, the first in the main text colour.
void DrawLineBlock(QPainter* painter, const QRect& rect, QStringList lines, const QFont& font,
                   const Surface& surface, Qt::Alignment alignment) {
    if (lines.isEmpty() || rect.width() <= 0) {
        return;
    }
    const QFontMetrics metrics(font);
    const int fitting = std::max(1, (rect.height() + LineGap) / (metrics.height() + LineGap));
    if (lines.size() > fitting) {
        lines = lines.mid(0, fitting);
        lines.last() += QStringLiteral(" …");
    }
    int y = rect.top();

    painter->setFont(font);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        painter->setPen(i == 0 ? surface.text : surface.muted);
        painter->drawText(QRect(rect.left(), y, rect.width(), metrics.height()),
                          alignment | Qt::AlignVCenter,
                          metrics.elidedText(lines.at(i), Qt::ElideRight, rect.width()));
        y += metrics.height() + LineGap;
    }
}

/// Horizontal padding of the path pill around its text.
constexpr int PillPadX = 6;

/// A title ID as the game details panel shows it: 16 upper-case hex digits.
QString FormatProgramId(u64 program_id) {
    return QStringLiteral("%1").arg(program_id, 16, 16, QLatin1Char('0')).toUpper();
}

/// Where the title and metadata lines start after a card's full-height icon.
int NameTextLeft(const QRect& card) {
    return card.left() + card.height() + IconTextGap;
}

/// The title, developer and version/title ID lines of a card's name segment; the first is bold.
QList<std::pair<QString, bool>> NameLines(const QModelIndex& index) {
    const u64 program_id = index.data(GameListItemPath::ProgramIdRole).toULongLong();
    const auto row_text = [&](int id, const QString& shown) -> QString {
        // The row settings' title ID option, formatted like the details panel.
        if (id == 2) {
            return program_id != 0 ? FormatProgramId(program_id) : QString{};
        }
        return shown;
    };
    const QStringList display = index.data().toString().split(QLatin1Char('\n'));
    const QString title =
        row_text(UISettings::values.row_1_text_id.GetValue(), display.value(0).trimmed());
    const QString second = display.size() > 1
                               ? row_text(UISettings::values.row_2_text_id.GetValue(),
                                          display.at(1).trimmed())
                               : QString{};
    const QString developer = index.data(GameListItemPath::DeveloperRole).toString().trimmed();
    const QString version = index.data(GameListItemPath::VersionRole).toString().trimmed();
    QStringList meta;
    if (!version.isEmpty()) {
        meta << version;
    }
    if (!second.isEmpty() && second != developer && second != title) {
        meta << second;
    }

    QList<std::pair<QString, bool>> lines{{title, true}};
    if (!developer.isEmpty()) {
        lines.append({developer, false});
    }
    if (!meta.isEmpty()) {
        lines.append({meta.join(QStringLiteral("  ·  ")), false});
    }
    return lines;
}

/// The path line's text rect in a name cell, right under the name lines. Empty when the path is
/// hidden or doesn't fit. Shared by painting and the click target.
QRect PathTextRect(const QRect& cell, const QModelIndex& index, const QFont& font,
                   QString* elided = nullptr) {
    if (!UISettings::values.show_path) {
        return {};
    }
    const QRect content = cell.adjusted(CardPadding, CardPadding, -CardPadding, -CardPadding);
    const int left = NameTextLeft(cell);
    const int width = content.right() - left - 2 * PillPadX;
    const QString path =
        QDir::toNativeSeparators(index.data(GameListItemPath::FullPathRole).toString());
    if (width <= 0 || path.isEmpty()) {
        return {};
    }
    const QFontMetrics metrics(font);
    const QString text = metrics.elidedText(path, Qt::ElideMiddle, width);
    if (elided) {
        *elided = text;
    }
    QFont bold = font;
    bold.setBold(true);
    const int name_lines = static_cast<int>(NameLines(index).size());
    const int top = content.top() + QFontMetrics(bold).height() +
                    (name_lines - 1) * (metrics.height() + LineGap) + LineGap + 2;
    return {left, top, metrics.horizontalAdvance(text), metrics.height()};
}

QRect PathPillRect(const QRect& text_rect) {
    return text_rect.adjusted(-PillPadX, -2, PillPadX, 2);
}

/// Opens the system file manager at @p path with the file selected, where the platform allows.
void RevealInFileManager(const QString& path) {
    const QFileInfo info(path);
#if defined(Q_OS_WIN)
    QProcess::startDetached(QStringLiteral("explorer.exe"),
                            {QStringLiteral("/select,"),
                             QDir::toNativeSeparators(info.absoluteFilePath())});
#elif defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), info.absoluteFilePath()});
#else
#ifdef Q_OS_LINUX
    // The freedesktop file manager interface selects the file; Dolphin, Nautilus, Nemo and
    // Thunar implement it.
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
    call << QStringList{QUrl::fromLocalFile(info.absoluteFilePath()).toString()} << QString{};
    if (QDBusConnection::sessionBus().call(call, QDBus::Block, 1000).type() !=
        QDBusMessage::ErrorMessage) {
        return;
    }
#endif
    QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
#endif
}

/// Paints the cells of a game row inside the card GameTree::drawRow has already filled: the
/// name column as icon, top-aligned title and metadata lines with the path at the bottom, the
/// play time column as the details segment, and any other visible column as plain text.
class GameTreeDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        if (RowType(index) != GameListItemType::Game) {
            return;
        }
        const Surface surface = ThemeSurface();
        painter->save();
        painter->setClipRect(option.rect);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        const QRect content =
            option.rect.adjusted(CardPadding, CardPadding, -CardPadding, -CardPadding);
        if (index.column() == GameListModel::COLUMN_NAME) {
            PaintName(painter, option, index, surface);
        } else if (index.column() == GameListModel::COLUMN_PLAY_TIME) {
            DrawLineBlock(painter, content, DetailLines(index), option.font, surface,
                          Qt::AlignRight);
        } else {
            QStringList lines;
            for (const QString& line : index.data().toString().split(QLatin1Char('\n'))) {
                if (!line.trimmed().isEmpty()) {
                    lines << line.trimmed();
                }
            }
            DrawLineBlock(painter, content, lines, option.font, surface, Qt::AlignLeft);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QFontMetrics metrics(option.font);
        QFont bold = option.font;
        bold.setBold(true);
        const QFontMetrics bold_metrics(bold);

        if (RowType(index) != GameListItemType::Game) {
            if (index.column() != 0) {
                return {0, 0};
            }
            const int height = std::max(SectionIcon, bold_metrics.height()) + 8;
            return {bold_metrics.horizontalAdvance(index.data().toString()) + 120,
                    height + SectionTop + SectionBottom};
        }

        if (index.column() == GameListModel::COLUMN_PLAY_TIME) {
            return {DetailsWidth(metrics) + 2 * CardPadding, 0};
        }
        if (index.column() != GameListModel::COLUMN_NAME) {
            int width = 0;
            for (const QString& line : index.data().toString().split(QLatin1Char('\n'))) {
                width = std::max(width, metrics.horizontalAdvance(line.trimmed()));
            }
            // The row's height comes from the name column.
            return {width + 2 * CardPadding, 0};
        }

        const int icon = static_cast<int>(UISettings::GameIconSize(Settings::GameListMode::TreeView));
        const int extra_lines = UISettings::values.show_path ? 3 : 2;
        // The path line sits in a pill, a few pixels taller than the text.
        const int text = bold_metrics.height() + extra_lines * (LineGap + metrics.height()) +
                         (UISettings::values.show_path ? 4 : 0);
        // The icon is a square as tall as the card, flush with its left edge.
        const int card_height = std::max(icon, text) + 2 * CardPadding;
        const int height = card_height + 2 * CardMarginY;
        const QString title = index.data().toString().section(QLatin1Char('\n'), 0, 0);
        const int width = card_height + IconTextGap +
                          bold_metrics.horizontalAdvance(title.trimmed()) + CardPadding;
        return {width, height};
    }

private:
    static void PaintName(QPainter* painter, const QStyleOptionViewItem& option,
                          const QModelIndex& index, const Surface& surface) {
        const QRect content =
            option.rect.adjusted(CardPadding, CardPadding, -CardPadding, -CardPadding);
        const QFontMetrics metrics(option.font);

        const int icon_size = option.rect.height();
        if (icon_size > 0) {
            const QRectF icon_rect(option.rect.left(), option.rect.top(), icon_size, icon_size);
            const QPixmap icon = index.data(Qt::DecorationRole).value<QPixmap>();
            if (!icon.isNull()) {
                // Rounded on the leading edge only, flush against the card's left corners.
                QPainterPath clip;
                clip.addRoundedRect(icon_rect, CardRadius, CardRadius);
                QPainterPath right_corners;
                right_corners.addRect(QRectF(icon_rect.right() - CardRadius, icon_rect.top(),
                                             CardRadius, icon_rect.height()));
                clip = clip.united(right_corners);
                painter->save();
                painter->setClipPath(clip, Qt::IntersectClip);
                painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter->drawPixmap(icon_rect.toRect(), icon);
                painter->restore();
            }

            const u64 program_id = index.data(GameListItemPath::ProgramIdRole).toULongLong();
            if (UISettings::values.favorited_ids.contains(program_id)) {
                const qreal radius = std::clamp(icon_size * 0.16, 6.0, 10.0);
                const QPointF center(icon_rect.left() + radius + 3,
                                     icon_rect.top() + radius + 3);
                painter->setPen(QPen(QColor(0, 0, 0, 110), 1.0, Qt::SolidLine, Qt::RoundCap,
                                     Qt::RoundJoin));
                painter->setBrush(QColor(0xf5, 0xc5, 0x18));
                painter->drawPolygon(StarPolygon(center, radius));
            }
        }

        const int text_left = NameTextLeft(option.rect);
        const int width = content.right() - text_left;
        if (width <= 0) {
            return;
        }

        // The path, under the other lines; on hover it becomes a pill that reveals the file.
        QString path;
        const QRect path_rect = PathTextRect(option.rect, index, option.font, &path);
        if (!path_rect.isEmpty()) {
            const bool hovered = option.state & QStyle::State_MouseOver;
            if (hovered) {
                QColor pill = Mix(surface.card, surface.accent, 0.35);
                pill.setAlpha(255);
                painter->setPen(Qt::NoPen);
                painter->setBrush(pill);
                const QRectF pill_rect(PathPillRect(path_rect));
                painter->drawRoundedRect(pill_rect, pill_rect.height() / 2,
                                         pill_rect.height() / 2);
            }
            painter->setFont(option.font);
            painter->setPen(hovered ? surface.text : surface.muted);
            painter->drawText(path_rect, Qt::AlignLeft | Qt::AlignVCenter, path);
        }

        QFont bold = option.font;
        bold.setBold(true);
        const QFontMetrics bold_metrics(bold);
        const auto lines = NameLines(index);

        int y = content.top();
        for (const auto& [text, primary] : lines) {
            const QFontMetrics& m = primary ? bold_metrics : metrics;
            if (y + m.height() > content.bottom() + 1 && !primary) {
                break;
            }
            painter->setFont(primary ? bold : option.font);
            painter->setPen(primary ? surface.text : surface.muted);
            painter->drawText(QRect(text_left, y, width, m.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              m.elidedText(text, Qt::ElideRight, width));
            y += m.height() + LineGap;
        }
    }
};

} // namespace

GameTree::GameTree(QWidget* parent) : QTreeView{parent} {
    // Games are drawn as cards and directories as section headers, so the tree needs neither
    // indentation nor branch arrows; a click on a header expands it.
    setItemDelegate(new GameTreeDelegate(this));
    setIndentation(0);
    setRootIsDecorated(false);
    setExpandsOnDoubleClick(false);
    setAllColumnsShowFocus(true);
    setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_Hover);
    setSelectionMode(QHeaderView::SingleSelection);
    setSelectionBehavior(QHeaderView::SelectRows);
    setVerticalScrollMode(QHeaderView::ScrollPerPixel);
    setHorizontalScrollMode(QHeaderView::ScrollPerPixel);
    setSortingEnabled(true);
    setEditTriggers(QHeaderView::NoEditTriggers);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setAttribute(Qt::WA_AcceptTouchEvents, true);
    setStyleSheet(QStringLiteral("QTreeView{ border: none; }"));

    connect(this, &QTreeView::expanded, this, &GameTree::OnItemExpanded);
    connect(this, &QTreeView::collapsed, this, &GameTree::OnItemExpanded);


    // Sorting lives in the game list's bar, so the column header isn't shown.
    setHeaderHidden(true);
}

bool GameTree::IsSectionRow(const QModelIndex& index) const {
    return index.isValid() && RowType(index) != GameListItemType::Game;
}

void GameTree::drawRow(QPainter* painter, const QStyleOptionViewItem& option,
                       const QModelIndex& index) const {
    auto* hdr = header();
    const QRect row(-hdr->offset(), option.rect.y(), std::max(hdr->length(), viewport()->width()),
                    option.rect.height());
    if (IsSectionRow(index)) {
        DrawSectionRow(painter, row, index.sibling(index.row(), 0));
        return;
    }

    painter->save();
    const auto appearance = appearance_times.constFind(index.sibling(index.row(), 0));
    if (appearance != appearance_times.cend()) {
        const qreal progress = std::clamp(qreal(appearance_clock.elapsed() - *appearance) / 220.0,
                                          0.0, 1.0);
        painter->setOpacity(painter->opacity() * (1.0 - (1.0 - progress) * (1.0 - progress)));
    }

    const QRect card = row.adjusted(CardMarginX, CardMarginY, -CardMarginX, -CardMarginY);
    const bool selected = selectionModel() && selectionModel()->isRowSelected(index.row(),
                                                                                index.parent());
    const bool hovered = isEnabled() && viewport()->underMouse() &&
                         card.contains(viewport()->mapFromGlobal(QCursor::pos()));

    const Surface surface = ThemeSurface();
    const QColor& accent = surface.accent;
    const QColor fill = selected  ? (hasFocus() ? surface.selected : surface.selected_unfocused)
                        : hovered ? surface.hover
                                  : surface.card;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(fill);
    painter->drawRoundedRect(QRectF(card), CardRadius, CardRadius);
    if (selected) {
        const qreal bar = std::min(card.height() - 2.0 * CardPadding, 28.0);
        painter->setBrush(accent);
        painter->drawRoundedRect(
            QRectF(card.left() - 6.0, card.center().y() - bar / 2, 3.0, bar), 1.5, 1.5);
    }
    painter->restore();

    const int last = LastVisibleColumn();
    QStyleOptionViewItem opt = option;
    opt.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
    for (int visual = 0; visual < hdr->count(); ++visual) {
        const int logical = hdr->logicalIndex(visual);
        if (hdr->isSectionHidden(logical)) {
            continue;
        }
        const QModelIndex cell_index = index.sibling(index.row(), logical);
        const QRect cell = CardCellRect(cell_index);
        opt.rect = cell;
        // Tells the name cell that its path pill is hovered.
        const bool path_hovered = logical == GameListModel::COLUMN_NAME &&
                                  hovered_path.isValid() && hovered_path.row() == index.row() &&
                                  hovered_path.parent() == index.parent();
        opt.state.setFlag(QStyle::State_MouseOver, path_hovered);
        itemDelegateForIndex(cell_index)->paint(painter, opt, cell_index);

        // Ryubing-style dividers between the card's segments.
        if (logical != last) {
            painter->setPen(QPen(surface.divider, 1.0));
            painter->drawLine(QPointF(cell.right() + 0.5, cell.top() + CardPadding),
                              QPointF(cell.right() + 0.5, cell.bottom() - CardPadding));
        }
    }
    painter->restore();
}

int GameTree::LastVisibleColumn() const {
    const auto* hdr = header();
    for (int visual = hdr->count() - 1; visual >= 0; --visual) {
        const int logical = hdr->logicalIndex(visual);
        if (!hdr->isSectionHidden(logical)) {
            return logical;
        }
    }
    return -1;
}

QRect GameTree::CardCellRect(const QModelIndex& index) const {
    const auto* hdr = header();
    const QRect row = visualRect(index.sibling(index.row(), 0));
    const int column = index.column();
    QRect cell(hdr->sectionViewportPosition(column), row.top() + CardMarginY,
               hdr->sectionSize(column), row.height() - 2 * CardMarginY);
    int first = -1;
    for (int visual = 0; visual < hdr->count() && first == -1; ++visual) {
        const int logical = hdr->logicalIndex(visual);
        first = hdr->isSectionHidden(logical) ? -1 : logical;
    }
    if (column == first) {
        cell.setLeft(-hdr->offset() + CardMarginX);
    }
    if (column == LastVisibleColumn()) {
        cell.setRight(-hdr->offset() + std::max(hdr->length(), viewport()->width()) - 1 -
                      CardMarginX);
    }
    return cell;
}

QModelIndex GameTree::PathAt(const QPoint& pos) const {
    const QModelIndex index = indexAt(pos);
    if (!index.isValid() || IsSectionRow(index)) {
        return {};
    }
    const QModelIndex name = index.sibling(index.row(), GameListModel::COLUMN_NAME);
    const QRect text = PathTextRect(CardCellRect(name), name, font());
    return !text.isEmpty() && PathPillRect(text).contains(pos) ? name : QModelIndex{};
}

void GameTree::SetHoveredPath(const QModelIndex& index) {
    if (QModelIndex(hovered_path) == index) {
        return;
    }
    for (const QModelIndex& row : {QModelIndex(hovered_path), index}) {
        if (row.isValid()) {
            const QRect rect = visualRect(row);
            viewport()->update(0, rect.top(), viewport()->width(), rect.height());
        }
    }
    hovered_path = index;
    if (index.isValid()) {
        viewport()->setCursor(Qt::PointingHandCursor);
    } else {
        viewport()->unsetCursor();
    }
}

void GameTree::mouseMoveEvent(QMouseEvent* event) {
    SetHoveredPath(PathAt(event->position().toPoint()));
    QTreeView::mouseMoveEvent(event);
}

void GameTree::leaveEvent(QEvent* event) {
    SetHoveredPath({});
    QTreeView::leaveEvent(event);
}

bool GameTree::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        const auto* help = static_cast<QHelpEvent*>(event);
        if (PathAt(help->pos()).isValid()) {
            QToolTip::showText(help->globalPos(), tr("Show in file manager"), viewport());
            return true;
        }
    }
    return QTreeView::viewportEvent(event);
}

void GameTree::DrawSectionRow(QPainter* painter, const QRect& row, const QModelIndex& index) const {
    const auto type = RowType(index);
    const bool add_dir = type == GameListItemType::AddDir;
    const QRect bar = row.adjusted(CardMarginX, SectionTop - 4, -CardMarginX, -SectionBottom);
    const bool selected = selectionModel() && selectionModel()->isRowSelected(index.row(),
                                                                                index.parent());
    const bool hovered = isEnabled() && viewport()->underMouse() &&
                         bar.contains(viewport()->mapFromGlobal(QCursor::pos()));

    const Surface surface = ThemeSurface();
    const QColor& text = surface.text;
    const QColor& muted = surface.muted;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->setClipRect(row);

    {
        // Always backed, so the header stays readable on any home screen background.
        QColor fill = selected  ? (hasFocus() ? surface.selected : surface.selected_unfocused)
                      : hovered ? surface.hover
                                : surface.card;
        fill.setAlpha(selected || hovered ? 235 : 170);
        painter->setPen(Qt::NoPen);
        painter->setBrush(fill);
        painter->drawRoundedRect(QRectF(bar), CardRadius, CardRadius);
    }

    int x = bar.left() + 6;
    const int center_y = bar.center().y();
    if (!add_dir) {
        const QString chevron = isExpanded(index) ? QStringLiteral("chevron-down")
                                                  : QStringLiteral("chevron-right");
        painter->drawPixmap(QPoint(x, center_y - SectionGlyph / 2 + 1),
                            QtCommon::Icons::Pixmap(chevron, SectionGlyph, muted));
        x += SectionGlyph + 6;
    }

    const QPixmap icon = index.data(Qt::DecorationRole).value<QPixmap>();
    if (!icon.isNull()) {
        painter->drawPixmap(QRect(x, center_y - SectionIcon / 2 + 1, SectionIcon, SectionIcon),
                            icon);
        x += SectionIcon + 8;
    }

    QFont font = this->font();
    font.setBold(!add_dir);
    const QFontMetrics metrics(font);

    QString count;
    if (!add_dir) {
        int visible = 0;
        const int children = model()->rowCount(index);
        for (int i = 0; i < children; ++i) {
            visible += isRowHidden(i, index) ? 0 : 1;
        }
        count = QString::number(visible);
    }
    const QFontMetrics count_metrics(this->font());
    const int count_width = count.isEmpty() ? 0 : count_metrics.horizontalAdvance(count) + 10;
    const int available = std::max(0, bar.right() - 8 - x - count_width);
    const auto elide = type == GameListItemType::CustomDir ? Qt::ElideMiddle : Qt::ElideRight;
    const QString label = metrics.elidedText(index.data().toString(), elide, available);

    painter->setFont(font);
    painter->setPen(add_dir ? muted : text);
    const QRect label_rect(x, bar.top(), metrics.horizontalAdvance(label), bar.height());
    painter->drawText(label_rect, Qt::AlignLeft | Qt::AlignVCenter, label);
    x = label_rect.right() + 1;

    if (!count.isEmpty()) {
        painter->setFont(this->font());
        painter->setPen(muted);
        const QRect count_rect(x + 10, bar.top(), count_width - 10, bar.height());
        painter->drawText(count_rect, Qt::AlignLeft | Qt::AlignVCenter, count);
        x = count_rect.right() + 1;

        const int line_end = bar.right() - 8;
        if (line_end > x + 12) {
            painter->setPen(QPen(surface.divider, 1.0));
            painter->drawLine(QPointF(x + 12, center_y + 1.5), QPointF(line_end, center_y + 1.5));
        }
    }
    painter->restore();
}

void GameTree::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (const QModelIndex path = PathAt(event->position().toPoint()); path.isValid()) {
            RevealInFileManager(path.data(GameListItemPath::FullPathRole).toString());
            event->accept();
            return;
        }
    }
    const QModelIndex index = indexAt(event->position().toPoint());
    QTreeView::mousePressEvent(event);
    if (event->button() != Qt::LeftButton || !IsSectionRow(index)) {
        return;
    }
    const QModelIndex header_index = index.sibling(index.row(), 0);
    if (model()->hasChildren(header_index)) {
        setExpanded(header_index, !isExpanded(header_index));
    }
}

void GameTree::mouseDoubleClickEvent(QMouseEvent* event) {
    // Each click on a header toggles it, so a double-click is two toggles rather than one.
    // The second click on a path pill must not start the game.
    if (PathAt(event->position().toPoint()).isValid()) {
        event->accept();
        return;
    }
    const QModelIndex index = indexAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && IsSectionRow(index)) {
        const QModelIndex header_index = index.sibling(index.row(), 0);
        if (model()->hasChildren(header_index)) {
            setExpanded(header_index, !isExpanded(header_index));
        }
    }
    QTreeView::mouseDoubleClickEvent(event);
}

void GameTree::SetModel(GameListModel* model) {
    QTreeView::setModel(model);
    appearance_timer.setInterval(16);
    connect(&appearance_timer, &QTimer::timeout, this, [this] {
        const qint64 now = appearance_clock.elapsed();
        for (auto it = appearance_times.begin(); it != appearance_times.end();) {
            if (!it.key().isValid() || now - it.value() >= 220) {
                it = appearance_times.erase(it);
            } else {
                ++it;
            }
        }
        viewport()->update();
        if (appearance_times.isEmpty()) {
            appearance_timer.stop();
        }
    });
    const auto clear = [this] {
        appearance_timer.stop();
        appearance_times.clear();
    };
    connect(model, &QAbstractItemModel::modelAboutToBeReset, this, clear);
    connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, this, clear);
    connect(model, &GameListModel::PopulatingStarted, this, [this, clear] {
        clear();
        populating = true;
        appearance_clock.start();
    });
    connect(model, &GameListModel::PopulatingCompleted, this, [this] { populating = false; });
    connect(model, &QAbstractItemModel::rowsInserted, this,
            [this, model](const QModelIndex& parent, int first, int last) {
                if (!populating || !isVisible() || !parent.isValid()) {
                    return;
                }
                const QVariant dir_role = parent.data(GameListDir::GameDirRole);
                const int dir_index = dir_role.toInt();
                if (first == 0 && dir_role.isValid() && dir_index >= 0 &&
                    dir_index < UISettings::values.game_dirs.size() &&
                    UISettings::values.game_dirs[dir_index].expanded) {
                    setExpanded(parent, true);
                }
                const qint64 now = appearance_clock.elapsed();
                for (int row = first; row <= last; ++row) {
                    appearance_times.insert(model->index(row, 0, parent), now);
                }
                if (!appearance_timer.isActive()) {
                    appearance_timer.start();
                }
                viewport()->update();
            });
    LoadInterfaceLayout();
    UpdateColumnVisibility(model);
}

void GameTree::OnItemExpanded(const QModelIndex& item) {
    const auto type = item.data(GameListItem::TypeRole).value<GameListItemType>();
    const bool is_dir = type == GameListItemType::CustomDir || type == GameListItemType::SdmcDir ||
                        type == GameListItemType::UserNandDir ||
                        type == GameListItemType::SysNandDir;
    const bool is_fave = type == GameListItemType::Favorites;
    if (!is_dir && !is_fave) {
        return;
    }
    const bool is_expanded = isExpanded(item);
    if (is_fave) {
        UISettings::values.favorites_expanded = is_expanded;
        return;
    }
    const int item_dir_index = item.data(GameListDir::GameDirRole).toInt();
    UISettings::values.game_dirs[item_dir_index].expanded = is_expanded;
}

void GameTree::SaveInterfaceLayout() {
    UISettings::values.gamelist_header_state = header()->saveState();
}

void GameTree::LoadInterfaceLayout() {
    auto* hdr = header();

    if (!hdr->restoreState(UISettings::values.gamelist_header_state))
        hdr->resizeSection(GameListModel::COLUMN_NAME, 840);

    // Applied after restoreState, which brings back the flags of older saved layouts.
    hdr->setStretchLastSection(false);
    hdr->setSectionResizeMode(QHeaderView::Interactive);
    hdr->setSectionsMovable(true);
    hdr->setFirstSectionMovable(true);
    // The name column holds the card body, so it takes whatever width the other columns leave.
    hdr->setSectionResizeMode(GameListModel::COLUMN_NAME, QHeaderView::Stretch);

    // The details segment (the play time column) closes each card, after the add-ons.
    hdr->moveSection(hdr->visualIndex(GameListModel::COLUMN_PLAY_TIME), hdr->count() - 1);
    const QFontMetrics metrics(font());
    const int details = DetailsWidth(metrics) + 2 * CardPadding;
    if (hdr->sectionSize(GameListModel::COLUMN_PLAY_TIME) < details) {
        hdr->resizeSection(GameListModel::COLUMN_PLAY_TIME, details);
    }
    if (hdr->sectionSize(GameListModel::COLUMN_ADD_ONS) < 120) {
        hdr->resizeSection(GameListModel::COLUMN_ADD_ONS, 200);
    }
}

void GameTree::UpdateColumnVisibility(GameListModel* model) {
    Q_UNUSED(model)
    setColumnHidden(GameListModel::COLUMN_ADD_ONS, !UISettings::values.show_add_ons);
    // The path is a line under the title. Play time, file type and size share the play time
    // column, drawn as each card's details segment; their settings pick its lines.
    setColumnHidden(GameListModel::COLUMN_PATH, true);
    setColumnHidden(GameListModel::COLUMN_FILE_TYPE, true);
    setColumnHidden(GameListModel::COLUMN_SIZE, true);
    setColumnHidden(GameListModel::COLUMN_PLAY_TIME, !UISettings::values.show_play_time &&
                                                         !UISettings::values.show_types &&
                                                         !UISettings::values.show_size);
    viewport()->update();
}

QString GameTree::GetLastFilterResultItem() const {
    QString file_path;

    auto* model = qobject_cast<GameListModel*>(QTreeView::model());
    if (!model)
        return {};

    for (int i = 1; i < model->rowCount() - 1; ++i) {
        const QStandardItem* folder = model->item(i, 0);
        const QModelIndex folder_index = folder->index();
        const int children_count = folder->rowCount();

        for (int j = 0; j < children_count; ++j) {
            if (isRowHidden(j, folder_index)) {
                continue;
            }

            const QStandardItem* child = folder->child(j, 0);
            file_path = child->data(GameListItemPath::FullPathRole).toString();
        }
    }

    return file_path;
}

int GameTree::FilterClosedResultCount(GameListModel* model) {
    int children_total = 0;

    auto hide_favorites_row = UISettings::values.favorited_ids.size() == 0;
    setRowHidden(0, model->invisibleRootItem()->index(), hide_favorites_row);

    for (int i = 1; i < model->rowCount() - 1; ++i) {
        auto* folder = model->item(i, 0);
        const QModelIndex folder_index = folder->index();
        const int children_count = folder->rowCount();
        setRowHidden(i, model->invisibleRootItem()->index(), false);
        for (int j = 0; j < children_count; ++j) {
            ++children_total;
            setRowHidden(j, folder_index, false);
        }
    }

    return children_total;
}

void GameTree::ApplyFilter(const QString& edit_filter_text, GameListModel* model) {
    int children_total = 0;
    int result_count = 0;

    if (edit_filter_text.isEmpty()) {
        children_total = FilterClosedResultCount(model);
        emit FilterResultReady(children_total, children_total);
        return;
    }

    setRowHidden(0, model->invisibleRootItem()->index(), true);

    for (int i = 1; i < model->rowCount() - 1; ++i) {
        auto* folder = model->item(i, 0);
        const QModelIndex folder_index = folder->index();
        const int children_count = folder->rowCount();
        int folder_matches = 0;

        for (int j = 0; j < children_count; ++j) {
            ++children_total;

            const QStandardItem* child = folder->child(j, 0);

            if (Yuzu::FilterMatches(edit_filter_text, child)) {
                setRowHidden(j, folder_index, false);
                ++folder_matches;
            } else {
                setRowHidden(j, folder_index, true);
            }
        }
        // A folder without a match would show as an empty section.
        setRowHidden(i, model->invisibleRootItem()->index(), folder_matches == 0);
        result_count += folder_matches;
    }

    emit FilterResultReady(result_count, children_total);
}
