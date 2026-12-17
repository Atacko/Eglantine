// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/configuration/configure_ui.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QApplication>
#include <QDirIterator>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QStyledItemDelegate>
#include <QPaintEvent>
#include <QPainter>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QToolButton>
#include <QVariant>

#include "common/common_types.h"
#include "common/fs/path_util.h"
#include "common/settings.h"
#include "common/settings_enums.h"
#include "core/core.h"
#include "core/frontend/framebuffer_layout.h"
#include "ui_configure_ui.h"
#include "yuzu/render/perf_overlay_layout.h"
#include "yuzu/util/util.h"

#include "qt_common/config/uisettings.h"
#include "qt_common/qt_compat.h"

namespace {

constexpr std::array default_folder_icon_sizes{
    std::make_pair(0, QT_TRANSLATE_NOOP("ConfigureUI", "None")),
    std::make_pair(24, QT_TRANSLATE_NOOP("ConfigureUI", "Small (24x24)")),
    std::make_pair(48, QT_TRANSLATE_NOOP("ConfigureUI", "Standard (48x48)")),
    std::make_pair(72, QT_TRANSLATE_NOOP("ConfigureUI", "Large (72x72)")),
};

constexpr std::array perf_overlay_positions{
    QT_TRANSLATE_NOOP("ConfigureUI", "Top Left"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Top Right"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Bottom Left"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Bottom Right"),
};

constexpr std::array perf_overlay_item_names{
    std::make_pair(PerfOverlayItem::Stats, QT_TRANSLATE_NOOP("ConfigureUI", "Frame statistics")),
    std::make_pair(PerfOverlayItem::Graph, QT_TRANSLATE_NOOP("ConfigureUI", "Frame-time graph")),
    std::make_pair(PerfOverlayItem::Specs, QT_TRANSLATE_NOOP("ConfigureUI", "CPU and GPU names")),
    std::make_pair(PerfOverlayItem::Resources,
                   QT_TRANSLATE_NOOP("ConfigureUI", "Host resources")),
    std::make_pair(PerfOverlayItem::Temps,
                   QT_TRANSLATE_NOOP("ConfigureUI", "CPU and GPU temperatures")),
    std::make_pair(PerfOverlayItem::Threads,
                   QT_TRANSLATE_NOOP("ConfigureUI", "Host threads")),
    std::make_pair(PerfOverlayItem::Limiter, QT_TRANSLATE_NOOP("ConfigureUI", "Limiter verdict")),
};

// clang-format off
constexpr std::array row_text_names{
    QT_TRANSLATE_NOOP("ConfigureUI", "Filename"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Filetype"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Title ID"),
    QT_TRANSLATE_NOOP("ConfigureUI", "Title Name"),
    QT_TRANSLATE_NOOP("ConfigureUI", "None"),
};
// clang-format on

QString GetTranslatedFolderIconSize(size_t index) {
    return QCoreApplication::translate("ConfigureUI", default_folder_icon_sizes[index].second);
}

QString GetTranslatedRowTextName(size_t index) {
    return QCoreApplication::translate("ConfigureUI", row_text_names[index]);
}

QString GetTranslatedPerfOverlayPosition(size_t index) {
    return QCoreApplication::translate("ConfigureUI", perf_overlay_positions[index]);
}

QString GetTranslatedPerfOverlayItemName(PerfOverlayItem item) {
    for (const auto& [candidate, name] : perf_overlay_item_names) {
        if (candidate == item) {
            return QCoreApplication::translate("ConfigureUI", name);
        }
    }
    return {};
}
}

namespace {
constexpr int PerfOverlayGripWidth = 18;

class PerfOverlayItemDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        constexpr int Gap = 6;

        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);

        QStyle* const style = opt.widget ? opt.widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, painter, opt.widget);

        const QRect grip_rect(opt.rect.left(), opt.rect.top(), PerfOverlayGripWidth,
                              opt.rect.height());
        opt.rect.adjust(PerfOverlayGripWidth, 0, 0, 0);
        QStyledItemDelegate::paint(painter, opt, index);

        QColor colour = option.palette.color(option.state & QStyle::State_Selected
                                                 ? QPalette::HighlightedText
                                                 : QPalette::Text);
        colour.setAlpha(180);
        const int cx = grip_rect.center().x() - Gap / 2;
        const int cy = grip_rect.center().y() - Gap;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(colour);
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 2; ++column) {
                painter->drawEllipse(QPointF(cx + column * Gap, cy + row * Gap), 2.0, 2.0);
            }
        }
        painter->restore();
    }
};
}

int PerfOverlayItemList::DropRow(const QPoint& pos) const {
    for (int row = 0; row < count(); ++row) {
        if (pos.y() < visualItemRect(item(row)).center().y()) {
            return row;
        }
    }
    return count();
}

QRect PerfOverlayItemList::CheckboxRect(const QModelIndex& index) const {
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    option.rect = visualRect(index);
    option.rect.adjust(PerfOverlayGripWidth, 0, 0, 0);
    if (index.data(Qt::CheckStateRole).isValid()) {
        option.features |= QStyleOptionViewItem::HasCheckIndicator;
    }
    return style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &option, this);
}

void PerfOverlayItemList::mousePressEvent(QMouseEvent* event) {
    press_was_drag = false;
    QListWidget::mousePressEvent(event);
}

void PerfOverlayItemList::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        const QPoint pos = event->position().toPoint();
        const QModelIndex index = indexAt(pos);
        if (index.isValid()) {
            const QRect row = visualRect(index);
            if (pos.x() >= row.left() && pos.x() < row.left() + PerfOverlayGripWidth) {
                event->accept();
                return;
            }
            if (!press_was_drag && CheckboxRect(index).contains(pos)) {
                QListWidgetItem* const entry = itemFromIndex(index);
                entry->setCheckState(entry->checkState() == Qt::Checked ? Qt::Unchecked
                                                                       : Qt::Checked);
                event->accept();
                return;
            }
        }
    }
    QListWidget::mouseReleaseEvent(event);
}

void PerfOverlayItemList::paintEvent(QPaintEvent* event) {
    QListWidget::paintEvent(event);
    if (drop_row < 0) {
        return;
    }
    int y = 0;
    if (drop_row < count()) {
        y = visualItemRect(item(drop_row)).top();
    } else if (count() > 0) {
        y = visualItemRect(item(count() - 1)).bottom() + 1;
    }
    y = std::clamp(y, 0, viewport()->height() - 1);

    QPainter painter(viewport());
    painter.setPen(QPen(palette().color(QPalette::Highlight), 3));
    painter.drawLine(4, y, viewport()->width() - 4, y);
}

void PerfOverlayItemList::startDrag(Qt::DropActions supported_actions) {
    press_was_drag = true;
    drag_source_row = currentRow();
    if (drag_source_row < 0 || drag_source_row >= count()) {
        drag_source_row = -1;
        return;
    }

    QMimeData* const mime_data = model()->mimeData({model()->index(drag_source_row, 0)});
    if (mime_data == nullptr) {
        drag_source_row = -1;
        return;
    }
    QDrag drag(this);
    drag.setMimeData(mime_data);
    const QRect rect = visualItemRect(item(drag_source_row));
    if (rect.isValid()) {
        const QPixmap pixmap = viewport()->grab(rect);
        drag.setPixmap(pixmap);
        drag.setHotSpot(QPoint(pixmap.width() / 2, pixmap.height() / 2));
    }
    drag.exec(supported_actions, Qt::MoveAction);
    drag_source_row = -1;
}

void PerfOverlayItemList::dragEnterEvent(QDragEnterEvent* event) {
    if (event->source() == this) {
        event->setDropAction(Qt::MoveAction);
        event->accept();
        drop_row = DropRow(event->position().toPoint());
        viewport()->update();
        return;
    }
    QListWidget::dragEnterEvent(event);
}

void PerfOverlayItemList::dragMoveEvent(QDragMoveEvent* event) {
    if (event->source() == this) {
        event->setDropAction(Qt::MoveAction);
        event->accept();
        drop_row = DropRow(event->position().toPoint());
        viewport()->update();
        return;
    }
    QListWidget::dragMoveEvent(event);
    if (!event->isAccepted()) {
        drop_row = -1;
        viewport()->update();
        return;
    }
    drop_row = DropRow(event->position().toPoint());
    viewport()->update();
}

void PerfOverlayItemList::dragLeaveEvent(QDragLeaveEvent* event) {
    QListWidget::dragLeaveEvent(event);
    drop_row = -1;
    viewport()->update();
}

void PerfOverlayItemList::dropEvent(QDropEvent* event) {
    drop_row = -1;
    viewport()->update();

    if (event->source() == this && drag_source_row >= 0) {
        int target = DropRow(event->position().toPoint());
        const int source = drag_source_row;
        if (target > source) {
            --target;
        }
        target = std::clamp(target, 0, std::max(0, count() - 1));
        if (target != source) {
            QListWidgetItem* const item = takeItem(source);
            insertItem(target, item);
            setCurrentItem(item);
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
        return;
    }
    QListWidget::dropEvent(event);
}


static float GetUpFactor(Settings::ResolutionSetup res_setup) {
    Settings::ResolutionScalingInfo info{};
    Settings::TranslateResolutionInfo(res_setup, info);
    return info.up_factor;
}

static void PopulateResolutionComboBox(QComboBox* screenshot_height, QWidget* parent) {
    screenshot_height->clear();

    const auto& enumeration =
        Settings::EnumMetadata<Settings::ResolutionSetup>::Canonicalizations();
    std::set<u32> resolutions{};
    for (const auto& [name, value] : enumeration) {
        const float up_factor = GetUpFactor(value);
        u32 height_undocked = Layout::ScreenUndocked::Height * up_factor;
        u32 height_docked = Layout::ScreenDocked::Height * up_factor;
        resolutions.emplace(height_undocked);
        resolutions.emplace(height_docked);
    }

    screenshot_height->addItem(parent->tr("Auto", "Screenshot height option"));
    for (const auto res : resolutions) {
        screenshot_height->addItem(QString::fromStdString(std::to_string(res)));
    }
}

static u32 ScreenshotDimensionToInt(const QString& height) {
    return std::strtoul(height.toUtf8(), nullptr, 0);
}

ConfigureUi::ConfigureUi(Core::System& system_, QWidget* parent)
    : QWidget(parent), ui{std::make_unique<Ui::ConfigureUi>()},
      ratio{Settings::values.aspect_ratio.GetValue()},
      resolution_setting{Settings::values.resolution_setup.GetValue()}, system{system_} {
    ui->setupUi(this);

    InitializeLanguageComboBox();

    for (const auto& theme : UISettings::themes) {
        ui->theme_combobox->addItem(tr(theme.name), QString::fromUtf8(theme.id));
    }

    InitializeIconSizeComboBox();
    InitializeRowComboBoxes();

    for (size_t i = 0; i < perf_overlay_positions.size(); ++i) {
        ui->perf_overlay_position_combobox->addItem(GetTranslatedPerfOverlayPosition(i),
                                                    static_cast<int>(i));
    }

    ui->perf_overlay_items_list->setDragEnabled(true);
    ui->perf_overlay_items_list->setAcceptDrops(true);
    ui->perf_overlay_items_list->setDropIndicatorShown(false);
    ui->perf_overlay_items_list->setDragDropMode(QAbstractItemView::InternalMove);
    ui->perf_overlay_items_list->setDefaultDropAction(Qt::MoveAction);
    ui->perf_overlay_items_list->setDragDropOverwriteMode(false);
    ui->perf_overlay_items_list->setItemDelegate(
        new PerfOverlayItemDelegate(ui->perf_overlay_items_list));
    ui->perf_overlay_items_list->setToolTip(
        tr("Drag rows to reorder. Checked rows are drawn."));

    PopulateResolutionComboBox(ui->screenshot_height, this);

    SetConfiguration();

    connect(ui->show_add_ons, &QCheckBox::STATE_CHANGED, this, &ConfigureUi::RequestGameListUpdate);
    connect(ui->show_size, &QCheckBox::STATE_CHANGED, this, &ConfigureUi::RequestGameListUpdate);
    connect(ui->show_types, &QCheckBox::STATE_CHANGED, this, &ConfigureUi::RequestGameListUpdate);
    connect(ui->show_play_time, &QCheckBox::STATE_CHANGED, this,
            &ConfigureUi::RequestGameListUpdate);
    connect(ui->show_path, &QCheckBox::STATE_CHANGED, this, &ConfigureUi::RequestGameListUpdate);
    connect(ui->folder_icon_size_combobox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ConfigureUi::RequestGameListUpdate);
    connect(ui->row_1_text_combobox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ConfigureUi::RequestGameListUpdate);
    connect(ui->row_2_text_combobox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &ConfigureUi::RequestGameListUpdate);

    connect(ui->row_1_text_combobox, QOverload<int>::of(&QComboBox::activated),
            [this] { ConfigureUi::UpdateSecondRowComboBox(); });
    connect(ui->row_2_text_combobox, QOverload<int>::of(&QComboBox::activated),
            [this] { ConfigureUi::UpdateFirstRowComboBox(); });

    connect(ui->screenshot_path_button, &QToolButton::pressed, this, [this] {
        auto dir =
            QFileDialog::getExistingDirectory(this, tr("Select Screenshots Path..."),
                                              QString::fromStdString(Common::FS::GetEdenPathString(
                                                  Common::FS::EdenPath::ScreenshotsDir)));
        if (!dir.isEmpty()) {
            if (dir.back() != QChar::fromLatin1('/')) {
                dir.append(QChar::fromLatin1('/'));
            }

            ui->screenshot_path_edit->setText(dir);
        }
    });

    connect(ui->screenshot_height, &QComboBox::currentTextChanged, [this]() { UpdateWidthText(); });

    UpdateWidthText();
}

ConfigureUi::~ConfigureUi() = default;

void ConfigureUi::ApplyConfiguration() {
    UISettings::values.theme =
        ui->theme_combobox->itemData(ui->theme_combobox->currentIndex()).toString().toStdString();
    UISettings::values.show_session_timer = ui->show_session_timer->isChecked();
    UISettings::values.show_add_ons = ui->show_add_ons->isChecked();
    UISettings::values.show_size = ui->show_size->isChecked();
    UISettings::values.show_types = ui->show_types->isChecked();
    UISettings::values.show_play_time = ui->show_play_time->isChecked();
    UISettings::values.show_path = ui->show_path->isChecked();
    std::vector<PerfOverlayEntry> overlay_entries;
    overlay_entries.reserve(static_cast<size_t>(ui->perf_overlay_items_list->count()));
    for (int i = 0; i < ui->perf_overlay_items_list->count(); ++i) {
        const QListWidgetItem* const item = ui->perf_overlay_items_list->item(i);
        overlay_entries.push_back(
            {static_cast<PerfOverlayItem>(item->data(Qt::UserRole).toInt()),
             item->checkState() == Qt::Checked});
    }
    UISettings::values.perf_overlay_layout = SerializePerfOverlayLayout(overlay_entries);
    UISettings::values.perf_overlay_position =
        static_cast<u8>(ui->perf_overlay_position_combobox->currentData().toInt());
    UISettings::values.folder_icon_size = ui->folder_icon_size_combobox->currentData().toUInt();
    UISettings::values.row_1_text_id = ui->row_1_text_combobox->currentData().toUInt();
    UISettings::values.row_2_text_id = ui->row_2_text_combobox->currentData().toUInt();

    UISettings::values.enable_screenshot_save_as = ui->enable_screenshot_save_as->isChecked();
    Common::FS::SetEdenPath(Common::FS::EdenPath::ScreenshotsDir,
                            ui->screenshot_path_edit->text().toStdString());

    const u32 height = ScreenshotDimensionToInt(ui->screenshot_height->currentText());
    UISettings::values.screenshot_height.SetValue(height);

    RequestGameListUpdate();
    system.ApplySettings();
}

void ConfigureUi::RequestGameListUpdate() {
    UISettings::values.is_game_list_reload_pending.exchange(true);
}

void ConfigureUi::SetConfiguration() {
    ui->theme_combobox->setCurrentIndex(
        ui->theme_combobox->findData(QString::fromStdString(UISettings::values.theme)));
    ui->language_combobox->setCurrentIndex(ui->language_combobox->findData(
        QString::fromStdString(UISettings::values.language.GetValue())));
    ui->show_session_timer->setChecked(UISettings::values.show_session_timer.GetValue());
    ui->show_add_ons->setChecked(UISettings::values.show_add_ons.GetValue());
    ui->show_size->setChecked(UISettings::values.show_size.GetValue());
    ui->show_types->setChecked(UISettings::values.show_types.GetValue());
    ui->show_play_time->setChecked(UISettings::values.show_play_time.GetValue());
    ui->show_path->setChecked(UISettings::values.show_path.GetValue());
    InitializePerfOverlayItems();
    ui->perf_overlay_position_combobox->setCurrentIndex(
        ui->perf_overlay_position_combobox->findData(
            static_cast<int>(UISettings::values.perf_overlay_position.GetValue())));
    ui->folder_icon_size_combobox->setCurrentIndex(
        ui->folder_icon_size_combobox->findData(UISettings::values.folder_icon_size.GetValue()));

    ui->enable_screenshot_save_as->setChecked(
        UISettings::values.enable_screenshot_save_as.GetValue());
    ui->screenshot_path_edit->setText(QString::fromStdString(
        Common::FS::GetEdenPathString(Common::FS::EdenPath::ScreenshotsDir)));

    const auto height = UISettings::values.screenshot_height.GetValue();
    if (height == 0) {
        ui->screenshot_height->setCurrentIndex(0);
    } else {
        ui->screenshot_height->setCurrentText(QStringLiteral("%1").arg(height));
    }
}

void ConfigureUi::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        RetranslateUI();
    }

    QWidget::changeEvent(event);
}

void ConfigureUi::RetranslateUI() {
    ui->retranslateUi(this);

    for (int i = 0; i < ui->folder_icon_size_combobox->count(); i++) {
        ui->folder_icon_size_combobox->setItemText(
            i, GetTranslatedFolderIconSize(static_cast<size_t>(i)));
    }

    for (int i = 0; i < ui->row_1_text_combobox->count(); i++) {
        const QString name = GetTranslatedRowTextName(static_cast<size_t>(i));

        ui->row_1_text_combobox->setItemText(i, name);
        ui->row_2_text_combobox->setItemText(i, name);
    }

    for (int i = 0; i < ui->perf_overlay_position_combobox->count(); i++) {
        ui->perf_overlay_position_combobox->setItemText(
            i, GetTranslatedPerfOverlayPosition(static_cast<size_t>(i)));
    }

    for (int i = 0; i < ui->perf_overlay_items_list->count(); i++) {
        QListWidgetItem* const item = ui->perf_overlay_items_list->item(i);
        item->setText(GetTranslatedPerfOverlayItemName(
            static_cast<PerfOverlayItem>(item->data(Qt::UserRole).toInt())));
    }
}

void ConfigureUi::InitializeLanguageComboBox() {
    ui->language_combobox->addItem(tr("<System>"), QString{});
    ui->language_combobox->addItem(tr("English"), QStringLiteral("en"));

    QSet<QString> seen_locales;
    seen_locales.insert(QStringLiteral("en"));

    for (const auto& dir_path : GetLanguageSearchDirectories()) {
        if (!dir_path.startsWith(QLatin1Char{':'}) && !QDir(dir_path).exists()) {
            continue;
        }
        QDirIterator it(dir_path, {QStringLiteral("*.qm")}, QDir::Files);
        while (it.hasNext()) {
            it.next();
            const QString locale = it.fileInfo().completeBaseName();
            if (seen_locales.contains(locale)) {
                continue;
            }
            const QLocale loc(locale);
            if (loc.language() == QLocale::C) {
                continue;
            }
            seen_locales.insert(locale);
            const QString lang = QLocale::languageToString(loc.language());
            const QString country = QLocale::territoryToString(loc.territory());
            ui->language_combobox->addItem(QStringLiteral("%1 (%2)").arg(lang, country), locale);
        }
    }

    connect(ui->language_combobox, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &ConfigureUi::OnLanguageChanged);
}

void ConfigureUi::InitializeIconSizeComboBox() {
    for (size_t i = 0; i < default_folder_icon_sizes.size(); i++) {
        const auto size = default_folder_icon_sizes[i].first;
        ui->folder_icon_size_combobox->addItem(GetTranslatedFolderIconSize(i), size);
    }
}

void ConfigureUi::InitializeRowComboBoxes() {
    UpdateFirstRowComboBox(true);
    UpdateSecondRowComboBox(true);
}

void ConfigureUi::InitializePerfOverlayItems() {
    ui->perf_overlay_items_list->clear();
    const auto entries = ParsePerfOverlayLayout(UISettings::values.perf_overlay_layout.GetValue());
    for (const PerfOverlayEntry& entry : entries) {
        auto* const item = new QListWidgetItem(GetTranslatedPerfOverlayItemName(entry.item));
        item->setData(Qt::UserRole, static_cast<int>(entry.item));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
        item->setCheckState(entry.enabled ? Qt::Checked : Qt::Unchecked);
        ui->perf_overlay_items_list->addItem(item);
    }
    ui->perf_overlay_items_list->setCurrentRow(0);
}

void ConfigureUi::UpdateFirstRowComboBox(bool init) {
    const int currentIndex =
        init ? UISettings::values.row_1_text_id.GetValue()
             : ui->row_1_text_combobox->findData(ui->row_1_text_combobox->currentData());

    ui->row_1_text_combobox->clear();

    for (std::size_t i = 0; i < row_text_names.size(); i++) {
        const QString row_text_name = GetTranslatedRowTextName(i);
        ui->row_1_text_combobox->addItem(row_text_name, QVariant::fromValue(i));
    }

    ui->row_1_text_combobox->setCurrentIndex(ui->row_1_text_combobox->findData(currentIndex));

    ui->row_1_text_combobox->removeItem(4);
    ui->row_1_text_combobox->removeItem(
        ui->row_1_text_combobox->findData(ui->row_2_text_combobox->currentData()));
}

void ConfigureUi::UpdateSecondRowComboBox(bool init) {
    const int currentIndex =
        init ? UISettings::values.row_2_text_id.GetValue()
             : ui->row_2_text_combobox->findData(ui->row_2_text_combobox->currentData());

    ui->row_2_text_combobox->clear();

    for (std::size_t i = 0; i < row_text_names.size(); ++i) {
        const QString row_text_name = GetTranslatedRowTextName(i);
        ui->row_2_text_combobox->addItem(row_text_name, QVariant::fromValue(i));
    }

    ui->row_2_text_combobox->setCurrentIndex(ui->row_2_text_combobox->findData(currentIndex));

    ui->row_2_text_combobox->removeItem(
        ui->row_2_text_combobox->findData(ui->row_1_text_combobox->currentData()));
}

void ConfigureUi::OnLanguageChanged(int index) {
    if (index == -1)
        return;

    emit LanguageChanged(ui->language_combobox->itemData(index).toString());
}

void ConfigureUi::UpdateWidthText() {
    const u32 height = ScreenshotDimensionToInt(ui->screenshot_height->currentText());
    const u32 width = UISettings::CalculateWidth(height, ratio);
    if (height == 0) {
        const auto up_factor = GetUpFactor(resolution_setting);
        const u32 height_docked = Layout::ScreenDocked::Height * up_factor;
        const u32 width_docked = UISettings::CalculateWidth(height_docked, ratio);
        const u32 height_undocked = Layout::ScreenUndocked::Height * up_factor;
        const u32 width_undocked = UISettings::CalculateWidth(height_undocked, ratio);
        ui->screenshot_width->setText(tr("Auto (%1 x %2, %3 x %4)", "Screenshot width value")
                                          .arg(width_undocked)
                                          .arg(height_undocked)
                                          .arg(width_docked)
                                          .arg(height_docked));
    } else {
        ui->screenshot_width->setText(QStringLiteral("%1 x").arg(width));
    }
}

void ConfigureUi::UpdateScreenshotInfo(Settings::AspectRatio ratio_,
                                       Settings::ResolutionSetup resolution_setting_) {
    ratio = ratio_;
    resolution_setting = resolution_setting_;
    UpdateWidthText();
}
