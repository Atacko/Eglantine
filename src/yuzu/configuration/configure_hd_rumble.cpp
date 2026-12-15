// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <limits>
#include <memory>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/settings.h"
#include "hid_core/frontend/emulated_controller.h"
#include "hid_core/hid_core.h"
#include "hid_core/hid_types.h"
#include "input_common/drivers/renhdrum_pad.h"
#include "yuzu/configuration/configure_hd_rumble.h"

namespace {

// A note whose muted color follows the theme: the blend is recomputed whenever the
// palette or style changes (caught on Windows dark themes otherwise).
class MutedNote final : public QLabel {
public:
    explicit MutedNote(const QString& text) : QLabel(text) {
        setWordWrap(true);
        // Paths and variable names are things a user copies
        setTextInteractionFlags(Qt::TextSelectableByMouse);
        reblend();
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
            reblend();
        }
        return QLabel::event(event);
    }

private:
    void reblend() {
        // setStyleSheet raises a StyleChange at this widget, which would re-enter here
        // forever: one flag breaks the cycle
        if (reblending) {
            return;
        }
        reblending = true;
        // Muted but legible on every theme: window-text blended 75/25 toward the background
        const QColor text_c = palette().color(QPalette::WindowText);
        const QColor back_c = palette().color(QPalette::Window);
        setStyleSheet(QStringLiteral("color: %1;")
                          .arg(QColor((text_c.red() * 3 + back_c.red()) / 4,
                                      (text_c.green() * 3 + back_c.green()) / 4,
                                      (text_c.blue() * 3 + back_c.blue()) / 4)
                                   .name(QColor::HexArgb)));
        reblending = false;
    }

    bool reblending{false};
};

QLabel* MakeNote(const QString& text) {
    return new MutedNote(text);
}

// The closest QWidget relative of KMessageWidget without pulling in KDE Frameworks: the
// severity shows through the platform's own message-box icons, and the background is
// blended from the live palette so the callout follows whatever theme is in use.
QFrame* MakeCallout(QMessageBox::Icon kind, const QString& text) {
    const QStyle* style = QApplication::style();
    const QIcon icon =
        style->standardIcon(kind == QMessageBox::Warning    ? QStyle::SP_MessageBoxWarning
                            : kind == QMessageBox::Critical ? QStyle::SP_MessageBoxCritical
                                                            : QStyle::SP_MessageBoxInformation);
    const QPalette pal = QApplication::palette();
    const QColor window_c = pal.color(QPalette::Window);
    const QColor base_c = pal.color(QPalette::Base);
    // A subtle inset between the window and its base, outlined by the Mid role
    const QColor tint((window_c.red() + base_c.red()) / 2, (window_c.green() + base_c.green()) / 2,
                      (window_c.blue() + base_c.blue()) / 2);
    auto* frame = new QFrame;
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setStyleSheet(QStringLiteral("QFrame { background: %1; border: 1px solid %2; "
                                        "border-radius: 4px; }")
                             .arg(tint.name(), pal.color(QPalette::Mid).name(QColor::HexArgb)));
    auto* row = new QHBoxLayout(frame);
    row->setContentsMargins(8, 6, 8, 6);
    row->setSpacing(8);
    auto* icon_label = new QLabel;
    icon_label->setPixmap(icon.pixmap(16, 16));
    icon_label->setFixedWidth(16);
    icon_label->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    row->addWidget(icon_label, 0, Qt::AlignTop);
    auto* label = new QLabel(text);
    label->setWordWrap(true);
    // the frame's stylesheet would cascade onto the label (QLabel is a QFrame)
    label->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    row->addWidget(label, 1);
    return frame;
}

QFrame* MakeDivider() {
    auto* divider = new QFrame;
    divider->setFrameShape(QFrame::HLine);
    divider->setFrameShadow(QFrame::Sunken);
    return divider;
}

// A disclosure row like the upstream panel's collapsibles: plain text, arrow beside it
QWidget* MakeCollapsible(const QString& title, QWidget* content, bool open) {
    auto* holder = new QWidget;
    auto* col = new QVBoxLayout(holder);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(6);
    auto* head = new QToolButton;
    head->setText(title);
    head->setCheckable(true);
    head->setChecked(open);
    head->setAutoRaise(true);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    head->setCursor(Qt::PointingHandCursor);
    content->setVisible(open);
    QObject::connect(head, &QToolButton::toggled, head, [head, content](bool on) {
        head->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        content->setVisible(on);
    });
    col->addWidget(head);
    col->addWidget(content);
    return holder;
}

// The controller table straight from the driver's own device list (RenHDrumDeviceList),
// plus the XInput catch-all row; the third-party caveat at the bottom.
void ShowSupportedHardware(QWidget* parent) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Supported Hardware"));
    auto* layout = new QVBoxLayout(&dialog);
    const auto& devices = InputCommon::RenHDrumDeviceList();
    auto* table = new QTableWidget(static_cast<int>(devices.size()) + 1, 3, &dialog);
    table->setHorizontalHeaderLabels(
        {QObject::tr("VID:PID"), QObject::tr("Controller"), QObject::tr("Supported features")});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->verticalHeader()->setVisible(false);
    // IDs and names fit their contents; the features column takes the rest
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setAlternatingRowColors(true);
    for (int i = 0; i < static_cast<int>(devices.size()); ++i) {
        const auto& device = devices[static_cast<std::size_t>(i)];
        table->setItem(i, 0,
                       new QTableWidgetItem(QStringLiteral("%1:%2")
                                                .arg(device.vendor_id, 4, 16, QLatin1Char('0'))
                                                .arg(device.product_id, 4, 16, QLatin1Char('0'))));
        table->setItem(i, 1, new QTableWidgetItem(QString::fromUtf8(device.official_name)));
        table->setItem(i, 2, new QTableWidgetItem(QString::fromUtf8(device.features)));
    }
    const int last_row = static_cast<int>(devices.size());
    table->setItem(last_row, 0, new QTableWidgetItem(QObject::tr("any")));
    table->setItem(last_row, 1,
                   new QTableWidgetItem(QObject::tr("Xbox-style controllers (XInput)")));
    table->setItem(
        last_row, 2,
        new QTableWidgetItem(QObject::tr("Motor drive (Direct or the RenHDrum translation)")));
    layout->addWidget(table);
    auto* note = new QLabel(QObject::tr(
        "Third-party controllers that advertise a compatible mode still need the appropriate "
        "hardware inside: the compatible mode makes the emulator try, it does not give the "
        "controller the motors."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* asterisk = MakeNote(
        QObject::tr("<i>* Nintendo Switch here is the first console's hardware; Nintendo Switch 2 "
                    "controllers are their own thing and are not on this list.</i>"));
    asterisk->setContentsMargins(0, 4, 0, 0);
    layout->addWidget(asterisk);
    auto* close = new QPushButton(QObject::tr("Close"));
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
    layout->addWidget(close, 0, Qt::AlignRight);
    dialog.resize(620, 340);
    dialog.exec();
}

// A QDialog whose reject path is dead: the no-controller warning leaves only through its
// confirm button, so Esc and the window system close cannot dismiss it.
class ConfirmOnlyDialog final : public QDialog {
public:
    using QDialog::QDialog;

protected:
    void reject() override {}
};

QString DeviceTitle(unsigned device) {
    switch (device) {
    case 1u:
        return QObject::tr("Switch Controller (first generation Switch only)");
    case 2u:
        return QObject::tr("DualSense Controller (Edge supported)");
    default:
        return QObject::tr("Xbox Controller (Xbox One or newer)");
    }
}

} // namespace

ConfigureHdRumble::ConfigureHdRumble(Core::HID::HIDCore& hid_core_, QWidget* parent)
    : QDialog(parent), hid_core{hid_core_} {
    setWindowTitle(tr("HD Rumble (RenHDrum)"));
    setMinimumSize(560, 480);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);

    // Header: the panel title with the master switch right-aligned, like the upstream panel
    auto* header = new QHBoxLayout;
    header->setSpacing(10);
    auto* title = new QLabel(tr("HD Rumble"));
    QFont title_font = title->font();
    title_font.setPointSizeF(title_font.pointSizeF() * 1.2);
    title_font.setWeight(QFont::DemiBold);
    title->setFont(title_font);
    header->addWidget(title);
    header->addStretch(1);
    auto* defaults_button = new QPushButton(tr("Defaults"));
    defaults_button->setIcon(QApplication::style()->standardIcon(QStyle::SP_DialogResetButton));
    connect(defaults_button, &QPushButton::clicked, this, &ConfigureHdRumble::RestoreDefaults);
    header->addWidget(defaults_button, 0, Qt::AlignVCenter);
    auto* test = new QPushButton(tr("Test rumble"));
    // Symbolic first (breeze: input-gamepad-symbolic, Adwaita: input-gaming-symbolic), then
    // the colour variants, then the style's own icon for themes without any of them (the
    // Windows and macOS styles never ship the freedesktop names).
    QIcon test_icon = QApplication::style()->standardIcon(QStyle::SP_DialogApplyButton);
    for (const auto* name :
         {"input-gamepad-symbolic", "input-gaming-symbolic", "input-gamepad", "input-gaming"}) {
        if (QIcon::hasThemeIcon(QString::fromUtf8(name))) {
            test_icon = QIcon::fromTheme(QString::fromUtf8(name));
            break;
        }
    }
    test->setIcon(test_icon);
    connect(test, &QPushButton::clicked, this, &ConfigureHdRumble::TestRumble);
    header->addWidget(test, 0, Qt::AlignVCenter);
    root->addLayout(header);
    if (!InputCommon::IsRenHDrumLoaded()) {
        auto* missing = new QLabel(
            tr("renhdrum.dll was not found next to the emulator, so the controllers use the "
               "standard rumble. Get it from <a href=\"https://github.com/trzz1214/RenHDrum/"
               "releases\">the RenHDrum releases</a> and restart the emulator."));
        missing->setWordWrap(true);
        missing->setOpenExternalLinks(true);
        root->addWidget(missing);
    }
    root->addWidget(MakeDivider());

    // Body: the controller in use first, the others and the advanced rows behind disclosures
    const int connected = InputCommon::GetRenHDrumConnectedKind();
    // 0 Switch, 1 DualSense, 2 Xbox; none connected means no active card at all
    const unsigned active = (connected >= 0 && connected <= 2) ? (1u << connected) : 0u;
    body = new QWidget;
    auto* body_col = new QVBoxLayout(body);
    body_col->setContentsMargins(0, 0, 0, 0);
    body_col->setSpacing(10);
    body_col->addWidget(MakeCallout(
        QMessageBox::Warning,
        tr("A third-party controller's PS5 / Switch / Xbox mode only says which protocol it "
           "speaks: it does not mean the pad carries the hardware this feature drives. The "
           "mode makes the emulator try; the motors have to be there.")));
#ifdef _WIN32
    const QString library_names =
        tr("<b>renhdrum.dll</b> (Linux: librenhdrum.so, macOS: librenhdrum.dylib)");
#elif defined(__APPLE__)
    const QString library_names =
        tr("<b>librenhdrum.dylib</b> (inside the app bundle; Windows: renhdrum.dll, "
           "Linux: librenhdrum.so)");
#else
    const QString library_names =
        tr("<b>librenhdrum.so</b> (Windows: renhdrum.dll, macOS: librenhdrum.dylib)");
#endif
    if (active != 0u) {
        body_col->addWidget(CreateDeviceCard(active, true));
    } else {
        body_col->addWidget(MakeCallout(
            QMessageBox::Information,
            tr("No compatible controller detected. Connect a compatible controller to use "
               "this feature.")));
        ShowRenHDrumNoControllerWarningOnce(this);
    }

    // Every other controller family stays one disclosure away, one card each
    auto* others_host = new QWidget;
    auto* others = new QVBoxLayout(others_host);
    others->setContentsMargins(0, 0, 0, 0);
    others->setSpacing(10);
    for (unsigned bit : {1u, 2u, 4u}) {
        if (bit != active) {
            others->addWidget(CreateDeviceCard(bit, false));
        }
    }
    body_col->addWidget(MakeCollapsible(tr("Other controllers"), others_host, false));
    body_col->addWidget(MakeNote(
        tr("Eglantine bundles RenHDrum on its own. You can supply your own build by pointing the "
           "<code>RENHDRUM_LIBRARY</code> environment variable at it, or by dropping it next to the "
           "emulator as %1. Using a different version of the library may make the settings not "
           "line up.")
            .arg(library_names)));
    body_col->addStretch(1);

    auto* scroll = new QScrollArea;
    scroll->setWidget(body);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    root->addWidget(scroll, 1);

    // Footer: credit left, dialog buttons right
    root->addWidget(MakeDivider());
    auto* footer = new QHBoxLayout;
    auto* credit =
        new QLabel(tr("<a href=\"https://github.com/trzz1214/RenHDrum\">Powered by RenHDrum</a>"));
    credit->setOpenExternalLinks(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* hardware_button =
        new QPushButton(QApplication::style()->standardIcon(QStyle::SP_MessageBoxInformation),
                        tr("Supported hardware"));
    connect(hardware_button, &QPushButton::clicked, this, [this] { ShowSupportedHardware(this); });
    footer->addWidget(hardware_button);
    footer->addWidget(credit);
    footer->addStretch();
    footer->addWidget(buttons);
    root->addLayout(footer);

    // Every row can gate another one (requires_row), so every control refreshes the state
    for (const auto& row : rows) {
        if (row.check != nullptr) {
            connect(row.check, &QCheckBox::toggled, this, &ConfigureHdRumble::UpdateEnabledState);
        } else if (row.combo != nullptr) {
            connect(row.combo, qOverload<int>(&QComboBox::currentIndexChanged), this,
                    &ConfigureHdRumble::UpdateEnabledState);
        } else if (row.spin != nullptr) {
            connect(row.spin, qOverload<int>(&QSpinBox::valueChanged), this,
                    &ConfigureHdRumble::UpdateEnabledState);
        }
    }

    // Intensity and Lift weak rumble belong to every family, so each card carries its own
    // copy bound to the same setting: keep the copies in step, or the last one to apply
    // would silently overwrite an edit made in another card. Qt does not re-emit when a
    // value is set to the one it already holds, so the two-way links cannot loop.
    for (std::size_t i = 0; i < rows.size(); ++i) {
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            if (rows[i].key != rows[j].key) {
                continue;
            }
            if (rows[i].check != nullptr && rows[j].check != nullptr) {
                connect(rows[i].check, &QCheckBox::toggled, rows[j].check, &QCheckBox::setChecked);
                connect(rows[j].check, &QCheckBox::toggled, rows[i].check, &QCheckBox::setChecked);
            } else if (rows[i].combo != nullptr && rows[j].combo != nullptr) {
                connect(rows[i].combo, qOverload<int>(&QComboBox::currentIndexChanged),
                        rows[j].combo, &QComboBox::setCurrentIndex);
                connect(rows[j].combo, qOverload<int>(&QComboBox::currentIndexChanged),
                        rows[i].combo, &QComboBox::setCurrentIndex);
            } else if (rows[i].spin != nullptr && rows[i].slider != nullptr &&
                       rows[j].spin != nullptr && rows[j].slider != nullptr) {
                const auto link_spin = [](QSpinBox* from, QSlider* slider, QSpinBox* to) {
                    QObject::connect(from, qOverload<int>(&QSpinBox::valueChanged), slider,
                                     &QSlider::setValue);
                    QObject::connect(from, qOverload<int>(&QSpinBox::valueChanged), to,
                                     &QSpinBox::setValue);
                };
                link_spin(rows[i].spin, rows[j].slider, rows[j].spin);
                link_spin(rows[j].spin, rows[i].slider, rows[i].spin);
            }
        }
    }

    LoadConfiguration();
}

ConfigureHdRumble::~ConfigureHdRumble() = default;

namespace {

const std::vector<InputCommon::RenHDrumOption>& Options() {
    static const std::vector<InputCommon::RenHDrumOption> options =
        InputCommon::GetRenHDrumOptions();
    return options;
}

// Eglantine's storage, keyed the way the settings table names its rows. This is the whole
// binding layer: the dialog never talks to RenHDrum's own store, so every value behaves like
// any other input setting, per-game overrides included where the setting is switchable.
int OptionValue(const std::string& key) {
    auto& s = Settings::values;
    if (key == "switch_bt_mode") {
        return std::clamp(s.hd_rumble_bt_mode.GetValue(), 0, 1);
    }
    if (key == "dualsense_haptics") {
        return s.dualsense_haptics_enabled.GetValue() ? 1 : 0;
    }
    if (key == "dualsense_hd_haptics") {
        return s.dualsense_hd_haptics.GetValue() ? 1 : 0;
    }
    if (key == "dualsense_volume") {
        return std::clamp(s.dualsense_haptics_volume.GetValue(), 10, 100);
    }
    if (key == "xbox_enabled") {
        return s.xbox_rumble_enabled.GetValue() ? 1 : 0;
    }
    if (key == "gain") {
        return std::clamp(s.hd_rumble_gain.GetValue(), 25, 1000);
    }
    if (key == "low_boost") {
        return std::clamp(s.hd_rumble_low_boost.GetValue(), 0, 100);
    }
    if (key == "usb_no_queue") {
        return s.hd_rumble_usb_no_queue.GetValue() ? 1 : 0;
    }
    if (key == "envelope_5ms") {
        return s.hd_rumble_envelope_5ms.GetValue() ? 1 : 0;
    }
    if (key == "frequency_in_packet") {
        return s.hd_rumble_frequency_in_packet.GetValue() ? 1 : 0;
    }
    if (key == "frequency_both_bands") {
        return s.hd_rumble_frequency_both_bands.GetValue() ? 1 : 0;
    }
    if (key == "crisp_notes") {
        return s.hd_rumble_crisp_notes.GetValue() ? 1 : 0;
    }
    if (key == "usb_interval_ms") {
        // The setting keeps milliseconds, the table offers four of them
        static constexpr std::array<int, 4> ms{10, 15, 20, 30};
        const int stored = s.hd_rumble_usb_interval_ms.GetValue();
        int index = 1;
        int best = std::numeric_limits<int>::max();
        for (int i = 0; i < 4; ++i) {
            const int distance = std::abs(stored - ms[i]);
            if (distance < best) {
                best = distance;
                index = i;
            }
        }
        return index;
    }
    if (key == "usb_auto_slow") {
        return s.hd_rumble_usb_auto_slow.GetValue() ? 1 : 0;
    }
    if (key == "bt_after_input") {
        return s.hd_rumble_bt_after_input.GetValue() ? 1 : 0;
    }
    if (key == "bt_crisp_notes") {
        return s.hd_rumble_bt_crisp_notes.GetValue() ? 1 : 0;
    }
    if (key == "dualsense_crisp_notes") {
        return s.dualsense_crisp_notes.GetValue() ? 1 : 0;
    }
    if (key == "xbox_mode") {
        return std::clamp(s.xbox_rumble_mode.GetValue(), 0, 1);
    }
    if (key == "xbox_strength") {
        return std::clamp(s.xbox_motor_strength.GetValue(), 0, 1000);
    }
    if (key == "xbox_detail") {
        return std::clamp(s.xbox_detail_mix.GetValue(), 0, 100);
    }
    if (key == "xbox_accents") {
        return std::clamp(s.xbox_hit_accents.GetValue(), 0, 100);
    }
    if (key == "xbox_trigger_mix") {
        return std::clamp(s.xbox_trigger_mix.GetValue(), 0, 100);
    }
    if (key == "speaker_volume") {
        return std::clamp(s.dualsense_speaker_volume.GetValue(), 0, 100);
    }
    return -1;
}

void SetOptionValue(const std::string& key, int value) {
    auto& s = Settings::values;
    if (key == "switch_bt_mode") {
        s.hd_rumble_bt_mode.SetValue(std::clamp(value, 0, 1));
    } else if (key == "dualsense_haptics") {
        s.dualsense_haptics_enabled.SetValue(value != 0);
    } else if (key == "dualsense_hd_haptics") {
        s.dualsense_hd_haptics.SetValue(value != 0);
    } else if (key == "dualsense_volume") {
        s.dualsense_haptics_volume.SetValue(std::clamp(value, 10, 100));
    } else if (key == "xbox_enabled") {
        s.xbox_rumble_enabled.SetValue(value != 0);
    } else if (key == "gain") {
        s.hd_rumble_gain.SetValue(std::clamp(value, 25, 1000));
    } else if (key == "low_boost") {
        s.hd_rumble_low_boost.SetValue(std::clamp(value, 0, 100));
    } else if (key == "usb_no_queue") {
        s.hd_rumble_usb_no_queue.SetValue(value != 0);
    } else if (key == "envelope_5ms") {
        s.hd_rumble_envelope_5ms.SetValue(value != 0);
    } else if (key == "frequency_in_packet") {
        s.hd_rumble_frequency_in_packet.SetValue(value != 0);
    } else if (key == "frequency_both_bands") {
        s.hd_rumble_frequency_both_bands.SetValue(value != 0);
    } else if (key == "crisp_notes") {
        s.hd_rumble_crisp_notes.SetValue(value != 0);
    } else if (key == "usb_interval_ms") {
        static constexpr std::array<int, 4> ms{10, 15, 20, 30};
        s.hd_rumble_usb_interval_ms.SetValue(
            ms[std::clamp(value, 0, 3)]); // a value outside the choices keeps the closest one
    } else if (key == "usb_auto_slow") {
        s.hd_rumble_usb_auto_slow.SetValue(value != 0);
    } else if (key == "bt_after_input") {
        s.hd_rumble_bt_after_input.SetValue(value != 0);
    } else if (key == "bt_crisp_notes") {
        s.hd_rumble_bt_crisp_notes.SetValue(value != 0);
    } else if (key == "dualsense_crisp_notes") {
        s.dualsense_crisp_notes.SetValue(value != 0);
    } else if (key == "xbox_mode") {
        s.xbox_rumble_mode.SetValue(std::clamp(value, 0, 1));
    } else if (key == "xbox_strength") {
        s.xbox_motor_strength.SetValue(std::clamp(value, 0, 1000));
    } else if (key == "xbox_detail") {
        s.xbox_detail_mix.SetValue(std::clamp(value, 0, 100));
    } else if (key == "xbox_accents") {
        s.xbox_hit_accents.SetValue(std::clamp(value, 0, 100));
    } else if (key == "xbox_trigger_mix") {
        s.xbox_trigger_mix.SetValue(std::clamp(value, 0, 100));
    } else if (key == "speaker_volume") {
        s.dualsense_speaker_volume.SetValue(std::clamp(value, 0, 100));
    }
}

} // namespace

void ConfigureHdRumble::AddRow(QVBoxLayout* col, bool& first,
                               const InputCommon::RenHDrumOption& opt, int table_index, int def) {
    OptionRow row;
    row.key = opt.key;
    row.table_index = table_index;
    row.def = def;

    QString help = QString::fromStdString(opt.help);
    if (opt.link == 1) {
        help += help.isEmpty() ? QStringLiteral("(wired only)") : QStringLiteral(" (wired only)");
    } else if (opt.link == 2) {
        help += help.isEmpty() ? QStringLiteral("(Bluetooth only)")
                               : QStringLiteral(" (Bluetooth only)");
    }

    if (!first) {
        col->addWidget(MakeDivider());
    }
    first = false;

    auto* row_box = new QWidget;
    auto* row_layout = new QHBoxLayout(row_box);
    row_layout->setContentsMargins(0, 6, 0, 6);
    row_layout->setSpacing(12);
    auto* left = new QVBoxLayout;
    left->setSpacing(3);
    auto* title_label = new QLabel(QString::fromStdString(opt.label));
    title_label->setWordWrap(true);
    left->addWidget(title_label);
    if (!help.isEmpty()) {
        left->addWidget(MakeNote(help));
    }
    row_layout->addLayout(left, 1);

    if (opt.kind == 0) {
        // The label lives on the left stack; the checkbox is the control on the right
        row.check = new QCheckBox;
        row.check->setChecked(def != 0);
        row.check->setAccessibleName(QString::fromStdString(opt.label));
        if (!help.isEmpty()) {
            row.check->setToolTip(help);
        }
        row_layout->addWidget(row.check, 0, Qt::AlignVCenter);
    } else if (opt.kind == 2) {
        row.combo = new QComboBox;
        for (const std::string& choice : opt.choices) {
            row.combo->addItem(QString::fromStdString(choice));
        }
        row.combo->setCurrentIndex(std::clamp(def, 0, row.combo->count() - 1));
        if (!help.isEmpty()) {
            row.combo->setToolTip(help);
        }
        row_layout->addWidget(row.combo, 0, Qt::AlignVCenter);
    } else {
        auto* controls = new QHBoxLayout;
        controls->setContentsMargins(0, 0, 0, 0);
        controls->setSpacing(8);
        row.slider = new QSlider(Qt::Horizontal);
        row.slider->setMinimumWidth(120);
        row.slider->setRange(opt.min, opt.max);
        row.slider->setSingleStep(std::max(1, opt.step));
        row.slider->setPageStep(std::max(1, opt.step) * 4);
        row.slider->setValue(std::clamp(def, opt.min, opt.max));
        row.spin = new QSpinBox;
        row.spin->setRange(opt.min, opt.max);
        row.spin->setSingleStep(std::max(1, opt.step));
        row.spin->setSuffix(QStringLiteral(" %"));
        row.spin->setValue(std::clamp(def, opt.min, opt.max));
        if (!help.isEmpty()) {
            row.spin->setToolTip(help);
            row.slider->setToolTip(help);
        }
        connect(row.slider, &QSlider::valueChanged, row.spin, &QSpinBox::setValue);
        connect(row.spin, qOverload<int>(&QSpinBox::valueChanged), row.slider, &QSlider::setValue);
        controls->addWidget(row.slider);
        controls->addWidget(row.spin);
        auto* controls_host = new QWidget;
        controls_host->setLayout(controls);
        row_layout->addWidget(controls_host, 0, Qt::AlignVCenter);
    }
    row.container = row_box;
    col->addWidget(row_box);
    rows.push_back(row);
}

QWidget* ConfigureHdRumble::CreateDeviceCard(unsigned device, bool connected) {
    // A card like the upstream panel's: bold title and status pill on a header row, a
    // divider, then the tier-0 rows of this device
    auto* card = new QFrame;
    card->setFrameShape(QFrame::StyledPanel);
    auto* col = new QVBoxLayout(card);
    col->setContentsMargins(14, 10, 14, 12);
    col->setSpacing(6);
    auto* header = new QHBoxLayout;
    header->setSpacing(10);
    auto* title = new QLabel(DeviceTitle(device));
    QFont bold = title->font();
    bold.setWeight(QFont::DemiBold);
    title->setFont(bold);
    header->addWidget(title);
    header->addStretch(1);
    if (connected) {
        const QString transport =
            InputCommon::GetRenHDrumConnectedTransport() == 1 ? tr("Bluetooth") : tr("wired");
        auto* pill = new QLabel(tr("connected (%1)").arg(transport));
        pill->setStyleSheet(
            QStringLiteral("border: 1px solid palette(midlight); border-radius: 9px; "
                           "padding: 1px 8px;"));
        header->addWidget(pill, 0, Qt::AlignVCenter);
    }
    col->addLayout(header);
    col->addWidget(MakeDivider());

    bool first = false; // the header divider already separates the title from the rows
    const auto& options = Options();
    for (int i = 0; i < static_cast<int>(options.size()); ++i) {
        const auto& opt = options[i];
        // The master switch in the header is this table's first row; the cards don't repeat it
        if (opt.key == "enable_hd_rumble") {
            continue;
        }
        if ((opt.devices & device) == 0 || opt.tier != 0) {
            continue;
        }
        AddRow(col, first, opt, i, opt.def);
    }

    // A setting the engine's table does not carry, a long-standing Eglantine row
    if (device == 2u) {
        InputCommon::RenHDrumOption extra{};
        extra.key = "speaker_volume";
        extra.label = "Speaker volume";
        extra.help = "How loud the DualSense speaker taps while HD Haptics is on. 0 = off.";
        extra.kind = 1;
        extra.min = 0;
        extra.max = 100;
        extra.step = 5;
        AddRow(col, first, extra, -1, 60);
    }

    if (device == 4u) {
        // Whether the controller in use has trigger motors, known when the dialog opens
        xbox_triggers_state = InputCommon::GetRenHDrumXboxTriggers();
        xbox_no_triggers = MakeNote(tr("This controller has no trigger motors."));
        xbox_no_triggers->setVisible(xbox_triggers_state == 0);
        col->addWidget(xbox_no_triggers);
        // An official Xbox controller whose trigger motors are out of reach: offer the one
        // setting that reaches them, where the user is setting up the vibration
        if (InputCommon::GetRenHDrumXboxNeedsRawInput() &&
            !Settings::values.enable_raw_input.GetValue()) {
            auto* raw_box = new QWidget;
            auto* raw_row = new QHBoxLayout(raw_box);
            raw_row->setContentsMargins(0, 0, 0, 0);
            auto* raw_note = new QLabel(tr("Trigger rumble needs \"XInput 8 player support\"."));
            raw_note->setWordWrap(true);
            auto* raw_button = new QPushButton(tr("Turn it on"));
            raw_row->addWidget(raw_note, 1);
            raw_row->addWidget(raw_button);
            col->addWidget(raw_box);
            connect(raw_button, &QPushButton::clicked, this, [this, raw_box] {
                Settings::values.enable_raw_input.SetValue(true);
                // Keep the Controls > Advanced checkbox in step, or its OK would undo this
                for (QWidget* top : QApplication::topLevelWidgets()) {
                    if (auto* box =
                            top->findChild<QCheckBox*>(QStringLiteral("enable_raw_input"))) {
                        box->setChecked(true);
                    }
                }
                raw_box->setVisible(false);
                QMessageBox::information(
                    this, tr("HD Rumble"),
                    tr("Turned on. Restart the emulator to feel the triggers.\n\nWhile this is "
                       "on, games can't open their web pages (some manuals and logins). You can "
                       "turn it off in Controls > Advanced."));
            });
        }
        col->addWidget(MakeNote(tr("Trigger rumble works only with official Xbox "
                                   "controllers. Most wireless receivers drive just the "
                                   "grip motors.")));
    }

    // The family's own advanced rows, behind a disclosure at the bottom of its card
    col->addWidget(MakeDivider());
    col->addWidget(MakeCollapsible(tr("Advanced"), CreateAdvancedRows(device), false));
    return card;
}

QWidget* ConfigureHdRumble::CreateAdvancedRows(unsigned device) {
    // The tier-1 rows of one family: the card that holds them is the section title, so the
    // disclosure carries just the rows
    auto* host = new QWidget;
    auto* col = new QVBoxLayout(host);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(6);
    const auto& options = Options();
    bool first = true;
    for (int i = 0; i < static_cast<int>(options.size()); ++i) {
        const auto& opt = options[i];
        if (opt.key == "enable_hd_rumble" || opt.tier != 1 || (opt.devices & device) == 0) {
            continue;
        }
        AddRow(col, first, opt, i, opt.def);
    }
    return host;
}

void ShowRenHDrumNoControllerWarningOnce(QWidget* parent) {
    // Once per launch, and only while the driver reports no compatible controller
    static bool shown_this_launch = false;
    if (shown_this_launch || InputCommon::GetRenHDrumConnectedKind() >= 0) {
        return;
    }
    shown_this_launch = true;

    // The button counts down 10 s on the first acknowledgement ever, 5 s on the second, and
    // stops counting from the third on; only the count of acknowledgements persists.
    const int seen = std::clamp(Settings::values.hd_rumble_warn_count.GetValue(), 0, 2);
    const int countdown = seen == 0 ? 10 : seen == 1 ? 5 : 0;

    ConfirmOnlyDialog warning(parent);
    warning.setWindowTitle(QObject::tr("No HD Rumble compatible controller detected"));
    // The warning leaves only through its confirm button: no window close button, and Esc
    // presses the confirm rather than rejecting
    warning.setWindowFlag(Qt::WindowCloseButtonHint, false);
    // The classic warning-dialog anatomy every platform uses: the severity icon left of the
    // text, and one bottom row of buttons
    auto* outer = new QVBoxLayout(&warning);
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    auto* icon_label = new QLabel;
    icon_label->setPixmap(
        warning.style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(32, 32));
    icon_label->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    top->addWidget(icon_label, 0, Qt::AlignTop);
    auto* text =
        new QLabel(QObject::tr("No compatible controller was detected. HD Rumble needs a controller with "
                      "the appropriate HD Rumble (or equivalent) hardware to work. 3rd-party "
                      "controllers may work if you switch them to the correct mode, but may still "
                      "lack the ability to reproduce accurate fidelity."
                      "\n"
                      "This is a hardware-dependent feature! Check with your controller's "
                      "manufacturer to see if it supports HD Rumble or one of its equivalents. "
                      "Only 1st-party hardware is officially supported."));
    text->setWordWrap(true);
    // A word-wrapped label's size hint collapses to a sliver; give the wrap a width to
    // work with and the dialog an honest opening size
    text->setMinimumWidth(360);
    top->addWidget(text, 1);
    outer->addLayout(top);

    auto* bottom = new QHBoxLayout;
    auto* hardware_button = new QPushButton(
        warning.style()->standardIcon(QStyle::SP_MessageBoxInformation), QObject::tr("Supported hardware"));
    QObject::connect(hardware_button, &QPushButton::clicked, &warning,
            [parent = &warning]() { ShowSupportedHardware(parent); });
    bottom->addWidget(hardware_button);
    bottom->addStretch();
    auto* button = new QPushButton(QObject::tr("I understand"));
    button->setEnabled(countdown == 0);
    if (countdown > 0) {
        button->setText(QObject::tr("I understand (%1)").arg(countdown));
    }
    bottom->addWidget(button);
    outer->addLayout(bottom);
    QObject::connect(button, &QPushButton::clicked, &warning, &QDialog::accept);
    warning.resize(480, 220);

    if (countdown > 0) {
        auto remaining = std::make_shared<int>(countdown);
        auto* timer = new QTimer(&warning);
        QObject::connect(timer, &QTimer::timeout, &warning, [button, remaining, timer]() {
            if (--*remaining > 0) {
                button->setText(QObject::tr("I understand (%1)").arg(*remaining));
                return;
            }
            timer->stop();
            button->setText(QObject::tr("I understand"));
            button->setEnabled(true);
        });
        timer->start(1000);
    }

    if (warning.exec() == QDialog::Accepted) {
        Settings::values.hd_rumble_warn_count.SetValue(
            std::clamp(Settings::values.hd_rumble_warn_count.GetValue() + 1, 0, 2));
    }
}

void ConfigureHdRumble::TestRumble() {
    // A little HD Rumble tech demo, our own composition: every axis the engine controls
    // gets one unmistakable turn -- intensity, duration, tone, a climbing sweep, and an
    // echoed thump. RenHDrum renders the pitches on a pad it drives; a plain rumble pad
    // still feels the rhythm. The temporarily forced enable and strength are restored
    // right after each call, the same way the Vibration tab does it.
    struct Step {
        Core::HID::VibrationValue value;
        int at_ms;
        int hold_ms;
    };
    const auto tone = [](float frequency, float amplitude) {
        return Core::HID::VibrationValue{
            .low_amplitude = amplitude,
            .low_frequency = frequency,
            .high_amplitude = amplitude,
            .high_frequency = frequency,
        };
    };
    const std::array<Step, 12> steps{{
        // Soft tick, then the same pitch at full force: intensity alone
        {tone(600.0f, 0.30f), 0, 60},
        {tone(600.0f, 1.00f), 120, 60},
        // Long deep drone, then a long shrill drone: duration and tone
        {tone(45.0f, 1.00f), 240, 400},
        {tone(550.0f, 1.00f), 700, 400},
        // A climbing sweep: continuous pitch is the engine's party trick
        {tone(120.0f, 0.85f), 1180, 45},
        {tone(180.0f, 0.85f), 1225, 45},
        {tone(270.0f, 0.85f), 1270, 45},
        {tone(400.0f, 0.85f), 1315, 45},
        {tone(550.0f, 0.85f), 1360, 45},
        {tone(700.0f, 0.85f), 1405, 45},
        // One hard thump, then its quiet echo
        {tone(50.0f, 1.00f), 1520, 130},
        {tone(50.0f, 0.35f), 1700, 130},
    }};

    const auto send = [this](const Core::HID::VibrationValue& value) {
        auto& players = Settings::values.players.GetValue();
        for (std::size_t i = 0; i < players.size(); ++i) {
            auto& player = players[i];
            auto controller = hid_core.GetEmulatedControllerByIndex(static_cast<int>(i));
            const bool old_enabled = player.vibration_enabled;
            const int old_strength = player.vibration_strength;
            player.vibration_enabled = true;
            player.vibration_strength = 100;
            controller->SetVibration(Core::HID::DeviceIndex::Left, value);
            controller->SetVibration(Core::HID::DeviceIndex::Right, value);
            player.vibration_enabled = old_enabled;
            player.vibration_strength = old_strength;
        }
    };
    const auto silence = [this]() {
        for (std::size_t i = 0; i < Settings::values.players.GetValue().size(); ++i) {
            auto controller = hid_core.GetEmulatedControllerByIndex(static_cast<int>(i));
            controller->SetVibration(Core::HID::DeviceIndex::Left,
                                     Core::HID::DEFAULT_VIBRATION_VALUE);
            controller->SetVibration(Core::HID::DeviceIndex::Right,
                                     Core::HID::DEFAULT_VIBRATION_VALUE);
        }
    };

    // A new click starts a new show; stale scheduled steps from an earlier one must not
    // cut into it, and closing the dialog cancels them with the context object.
    const int generation = ++test_generation;
    const auto alive = [this, generation]() { return generation == test_generation; };
    for (const Step& step : steps) {
        QTimer::singleShot(step.at_ms, this, [alive, send, value = step.value]() {
            if (!alive()) {
                return;
            }
            send(value);
        });
        QTimer::singleShot(step.at_ms + step.hold_ms, this, [alive, silence]() {
            if (!alive()) {
                return;
            }
            silence();
        });
    }
    QTimer::singleShot(2000, this, [alive, silence]() {
        if (alive()) {
            silence();
        }
    });
}

void ConfigureHdRumble::LoadConfiguration() {
    for (const auto& row : rows) {
        const int value = OptionValue(row.key);
        if (row.check != nullptr) {
            row.check->setChecked(value != 0);
        } else if (row.combo != nullptr) {
            row.combo->setCurrentIndex(std::clamp(value, 0, row.combo->count() - 1));
        } else if (row.spin != nullptr) {
            row.spin->setValue(std::clamp(value, row.spin->minimum(), row.spin->maximum()));
        }
    }
    UpdateEnabledState();
}

void ConfigureHdRumble::RestoreDefaults() {
    for (const auto& row : rows) {
        if (row.check != nullptr) {
            row.check->setChecked(row.def != 0);
        } else if (row.combo != nullptr) {
            row.combo->setCurrentIndex(std::clamp(row.def, 0, row.combo->count() - 1));
        } else if (row.spin != nullptr) {
            row.spin->setValue(std::clamp(row.def, row.spin->minimum(), row.spin->maximum()));
        }
    }
    UpdateEnabledState();
}

void ConfigureHdRumble::UpdateEnabledState() {

    // The gate reads the row widgets, not the settings store: the store only catches up on OK,
    // and the rows below a mode switch must react while the dialog is open
    auto row_value = [this](const std::string& key) -> int {
        if (key == "enable_hd_rumble") {
            // The Vibration tab's regular/HD radio owns the master switch now
            return Settings::values.hd_rumble_enabled.GetValue() ? 1 : 0;
        }
        for (const auto& row : rows) {
            if (row.key != key) {
                continue;
            }
            if (row.check != nullptr) {
                return row.check->isChecked() ? 1 : 0;
            }
            if (row.combo != nullptr) {
                return row.combo->currentIndex();
            }
            if (row.spin != nullptr) {
                return row.spin->value();
            }
        }
        return OptionValue(key); // no widget for it: the stored value stands in
    };
    for (auto& row : rows) {
        bool parent_on = true;
        if (row.table_index >= 0) {
            // requires_row points at a table index; that row must be non-zero for this one
            const auto& options = Options();
            const int parent_index = options[row.table_index].requires_row;
            if (parent_index >= 0 && parent_index < static_cast<int>(options.size())) {
                const std::string& parent_key = options[parent_index].key;
                parent_on = row_value(parent_key) != 0;
            }
        }
        const bool triggers_ok = row.key != "xbox_trigger_mix" || xbox_triggers_state != 0;
        const bool enabled = parent_on && triggers_ok;
        if (row.check != nullptr) {
            row.check->setEnabled(enabled);
        }
        if (row.combo != nullptr) {
            row.combo->setEnabled(enabled);
        }
        if (row.slider != nullptr && row.spin != nullptr) {
            row.slider->setEnabled(enabled);
            row.spin->setEnabled(enabled);
        }
    }
}

void ConfigureHdRumble::ApplyConfiguration() {
    for (const auto& row : rows) {
        if (row.check != nullptr) {
            SetOptionValue(row.key, row.check->isChecked() ? 1 : 0);
        } else if (row.combo != nullptr) {
            SetOptionValue(row.key, row.combo->currentIndex());
        } else if (row.spin != nullptr) {
            SetOptionValue(row.key, row.spin->value());
        }
    }
}
