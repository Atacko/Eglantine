// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2016 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>
#include <utility>
#include <QScreen>
#include <QScrollArea>
#include <QTabWidget>
#include "common/logging.h"
#include "common/settings.h"
#include "common/settings_enums.h"
#include "core/core.h"
#include "qt_common/config/uisettings.h"
#include "qt_common/util/vk.h"
#include "ui_configure.h"
#include "yuzu/configuration/configure_applets.h"
#include "yuzu/configuration/configure_audio.h"
#include "yuzu/configuration/configure_cpu.h"
#include "yuzu/configuration/configure_debug_tab.h"
#include "yuzu/configuration/configure_dialog.h"
#include "yuzu/configuration/configure_filesystem.h"
#include "yuzu/configuration/configure_general.h"
#include "yuzu/configuration/configure_frame_generation.h"
#include "yuzu/configuration/configure_graphics.h"
#include "yuzu/configuration/configure_graphics_advanced.h"
#include "yuzu/configuration/configure_graphics_extensions.h"
#include "yuzu/configuration/configure_hotkeys.h"
#include "yuzu/configuration/configure_input.h"
#include "yuzu/configuration/configure_input_player.h"
#include "yuzu/configuration/configure_network.h"
#include "yuzu/configuration/configure_performance.h"
#include "yuzu/configuration/configure_profile_manager.h"
#include "yuzu/configuration/configure_system.h"
#include "yuzu/configuration/configure_ui.h"
#include "yuzu/configuration/configure_web.h"
#include "yuzu/hotkeys.h"

ConfigureDialog::ConfigureDialog(QWidget* parent, HotkeyRegistry& registry_,
                                 InputCommon::InputSubsystem* input_subsystem,
                                 std::vector<VkDeviceInfo::Record>& vk_device_records,
                                 Core::System& system_, bool enable_web_config)
    : QDialog(parent), ui{std::make_unique<Ui::ConfigureDialog>()}, registry(registry_),
      system{system_},
      builder{std::make_unique<ConfigurationShared::Builder>(this, !system_.IsPoweredOn())},
      applets_tab{std::make_unique<ConfigureApplets>(system_, nullptr, *builder, this)},
      audio_tab{std::make_unique<ConfigureAudio>(system_, nullptr, *builder, this)},
      cpu_tab{std::make_unique<ConfigureCpu>(system_, nullptr, *builder, this)},
      debug_tab_tab{std::make_unique<ConfigureDebugTab>(system_, this)},
      filesystem_tab{std::make_unique<ConfigureFilesystem>(this)},
      general_tab{std::make_unique<ConfigureGeneral>(system_, nullptr, *builder, this)},
      graphics_advanced_tab{
          std::make_unique<ConfigureGraphicsAdvanced>(system_, nullptr, *builder, this)},
      graphics_extensions_tab{
          std::make_unique<ConfigureGraphicsExtensions>(system_, nullptr, *builder, this)},
      frame_gen_tab{std::make_unique<ConfigureFrameGeneration>(system_, nullptr, *builder, this)},
      ui_tab{std::make_unique<ConfigureUi>(system_, this)},
      graphics_tab{std::make_unique<ConfigureGraphics>(
          system_, vk_device_records, [&]() { graphics_advanced_tab->ExposeComputeOption(); },
          [this](Settings::AspectRatio ratio, Settings::ResolutionSetup setup) {
              ui_tab->UpdateScreenshotInfo(ratio, setup);
          },
          nullptr, *builder, this)},
      hotkeys_tab{std::make_unique<ConfigureHotkeys>(system_.HIDCore(), this)},
      input_tab{std::make_unique<ConfigureInput>(system_, this)},
      network_tab{std::make_unique<ConfigureNetwork>(system_, this)},
      performance_state{std::make_unique<Performance::State>()},
      performance_gpu_tab{
          std::make_unique<ConfigureGpu>(*performance_state, vk_device_records, this)},
      performance_shaders_tab{
          std::make_unique<ConfigureShaders>(system_, *builder, vk_device_records, this)},
      performance_ram_tab{std::make_unique<ConfigureRam>(system_, *builder, this)},
      profile_tab{std::make_unique<ConfigureProfileManager>(system_, this)},
      system_tab{std::make_unique<ConfigureSystem>(system_, nullptr, *builder, this)},
      web_tab{std::make_unique<ConfigureWeb>(this)} {
    Settings::SetConfiguringGlobal(true);

    ui->setupUi(this);
    ui->buttonBox->button(QDialogButtonBox::Ok)
        ->setObjectName(QStringLiteral("configureAcceptButton"));

    input_tab->hide();

    web_tab->SetWebServiceConfigEnabled(enable_web_config);
    hotkeys_tab->Populate(registry);

    input_tab->Initialize(input_subsystem);

    general_tab->SetResetCallback([&] { this->close(); });

    SetConfiguration();
    PopulateSelectionList();
    applied_settings = CaptureState();

    connect(ui_tab.get(), &ConfigureUi::LanguageChanged, this, &ConfigureDialog::OnLanguageChanged);
    connect(general_tab.get(), &ConfigureGeneral::ExternalContentDirsChanged, this,
            &ConfigureDialog::ExternalContentDirsChanged);
    connect(general_tab.get(), &ConfigureGeneral::OpenVersionManagerRequested, this, [this] {
        emit OpenVersionManagerRequested();
        accept();
    });
    connect(general_tab.get(), &ConfigureGeneral::LaunchExperimentalBuildRequested, this,
            [this](const QString& install_dir) {
                emit LaunchExperimentalBuildRequested(install_dir);
                accept();
            });
    connect(ui->selectorList, &QListWidget::currentRowChanged, ui->categoryStack,
            &QStackedWidget::setCurrentIndex);

    if (system.IsPoweredOn()) {
        QPushButton* apply_button = ui->buttonBox->addButton(QDialogButtonBox::Apply);
        connect(apply_button, &QAbstractButton::clicked, this,
                &ConfigureDialog::HandleApplyButtonClicked);
    }

    for (auto* button : ui->buttonBox->buttons()) {
        button->setIcon({});
    }

    ui->selectorList->setCurrentRow(0);
    const QSize available = screen()->availableGeometry().size() - QSize{48, 64};
    resize(sizeHint().expandedTo(QSize{1150, 780}).boundedTo(available));

    ui->buttonBox->setFocus();
}

ConfigureDialog::~ConfigureDialog() = default;

void ConfigureDialog::SetConfiguration() {}

void ConfigureDialog::ApplyConfiguration() {
    general_tab->ApplyConfiguration();
    ui_tab->ApplyConfiguration();
    system_tab->ApplyConfiguration();
    profile_tab->ApplyConfiguration();
    filesystem_tab->ApplyConfiguration();
    input_tab->ApplyConfiguration();
    hotkeys_tab->ApplyConfiguration(registry);
    cpu_tab->ApplyConfiguration();
    graphics_tab->ApplyConfiguration();
    graphics_advanced_tab->ApplyConfiguration();
    graphics_extensions_tab->ApplyConfiguration();
    frame_gen_tab->ApplyConfiguration();
    performance_state->Apply();
    performance_shaders_tab->ApplyConfiguration();
    performance_ram_tab->ApplyConfiguration();
    audio_tab->ApplyConfiguration();
    debug_tab_tab->ApplyConfiguration();
    web_tab->ApplyConfiguration();
    network_tab->ApplyConfiguration();
    applets_tab->ApplyConfiguration();
    system.ApplySettings();
    Settings::LogSettings();

    Settings::SettingsSnapshot current = CaptureState();
    const Settings::RestartChanges changes = Settings::CompareSettings(applied_settings, current);
    applied_settings = std::move(current);
    RequestRestart(changes);
}

Settings::SettingsSnapshot ConfigureDialog::CaptureState() const {
    Settings::SettingsSnapshot snapshot =
        Settings::CaptureSettings({&Settings::values.linkage, &UISettings::values.linkage});
    Settings::CaptureSettingValue(snapshot, "nx2_switches", performance_state->Fingerprint(),
                                  Settings::RestartRequirement::Emulator);
    return snapshot;
}

void ConfigureDialog::RequestRestart(const Settings::RestartChanges& changes) {
    if (!changes.RequiresAnyRestart()) {
        return;
    }
    const auto choice =
        ConfigurationShared::AskRestart(this, changes, system.IsPoweredOn());
    if (choice == ConfigurationShared::RestartChoice::Emulator) {
        emit RestartEmulatorRequested();
    } else if (choice == ConfigurationShared::RestartChoice::Game) {
        emit RestartGameRequested();
    } else {
        return;
    }
    if (isVisible()) {
        reject();
    }
}

void ConfigureDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        RetranslateUI();
    }

    QDialog::changeEvent(event);
}

void ConfigureDialog::RetranslateUI() {
    ui->retranslateUi(this);
    PopulateSelectionList();
}

void ConfigureDialog::HandleApplyButtonClicked() {
    UISettings::values.configuration_applied = true;
    ApplyConfiguration();
}

void ConfigureDialog::PopulateSelectionList() {
    QList<QWidget*> general_tabs{general_tab.get()};
    if (QWidget* const updates_page = general_tab->UpdatesPage()) {
        general_tabs.push_back(updates_page);
    }
    general_tabs.append({hotkeys_tab.get(), ui_tab.get(), web_tab.get(), debug_tab_tab.get()});

    const std::array<std::pair<QString, QList<QWidget*>>, 7> items{
        {{tr("General"), general_tabs},
         {tr("System"),
          {system_tab.get(), profile_tab.get(), network_tab.get(), filesystem_tab.get(),
           applets_tab.get()}},
         {tr("CPU"), {cpu_tab.get()}},
         {tr("Graphics"),
          {graphics_tab.get(), graphics_advanced_tab.get(), graphics_extensions_tab.get(),
           frame_gen_tab.get()}},
         {tr("Performance"),
          {performance_gpu_tab.get(), performance_shaders_tab.get(), performance_ram_tab.get()}},
         {tr("Audio"), {audio_tab.get()}},
         {tr("Controls"), input_tab->GetSubTabs()}},
    };

    int row = -1;
    for (const auto& [name, pages] : items) {
        ++row;
        if (auto* item = ui->selectorList->item(row)) {
            item->setText(name);
            auto* tabs = static_cast<QTabWidget*>(ui->categoryStack->widget(row));
            for (int i = 0; i < tabs->count(); ++i) {
                tabs->setTabText(i, pages[i]->accessibleName());
            }
            continue;
        }

        auto* item = new QListWidgetItem(name, ui->selectorList);
        item->setSizeHint(QSize{0, 32});
        auto* tabs = new QTabWidget(ui->categoryStack);
        ui->categoryStack->addWidget(tabs);
        for (auto* page : pages) {
            QWidget* container = page;
            if (!qobject_cast<QScrollArea*>(page)) {
                auto* scroll = new QScrollArea(tabs);
                scroll->setFrameShape(QFrame::NoFrame);
                scroll->setWidgetResizable(true);
                scroll->viewport()->setBackgroundRole(QPalette::Window);
                if (auto* layout = page->layout();
                    layout && layout->sizeConstraint() == QLayout::SetDefaultConstraint) {
                    layout->setSizeConstraint(QLayout::SetMinimumSize);
                }
                scroll->setWidget(page);
                container = scroll;
            }
            const int index = tabs->addTab(container, page->accessibleName());
            if (page == profile_tab.get()) {
                profiles_category = row;
                profiles_index = index;
            }
        }
    }
}

void ConfigureDialog::SelectProfilesTab() {
    auto* tabs = static_cast<QTabWidget*>(ui->categoryStack->widget(profiles_category));
    tabs->setCurrentIndex(profiles_index);
    ui->selectorList->setCurrentRow(profiles_category);
}

void ConfigureDialog::OnLanguageChanged(const QString& locale) {
    emit LanguageChanged(locale);
    UISettings::values.is_game_list_reload_pending = true;
    ApplyConfiguration();
    RetranslateUI();
    SetConfiguration();
}
