---
name: qt-ui-ux
description: "Apply Qt Widgets design standards and desktop UX to Eglantine UI. Use for dialogs, settings pages, menus, layouts, theming, icons, accessibility, keyboard flow, QStyle/QPalette/QSS, HiDPI, and future QML/Qt Quick migration."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Eglantine Qt UI/UX standards

Use this skill when adding, changing, or reviewing the Eglantine Qt frontend.
The standard is Qt desktop design, not web design: use Qt widgets, QStyle,
QPalette, layouts, standard dialogs and desktop interaction conventions.

Current repository facts:

- Frontend: Qt Widgets under `src/yuzu/` and `src/qt_common/`.
- Theme data: `UISettings::themes` in `src/qt_common/config/uisettings.cpp`.
- Palette and QSS application: `MakePresetPalette` and the QSS loader in
  `src/yuzu/main_window.cpp`; shared QSS in
  `dist/qt_themes/breeze/widgets.qss`.
- Icons: bundled Lucide set through `QtCommon::Icons::Get()` and
  `QtCommon::Icons::Pixmap()` in `src/qt_common/icons.h`; see
  `docs/developer/icons.mdx`.
- Qt UI verification: `.claude/skills/verify-eglantine/SKILL.md`,
  `docs/developer/qt-ui-verification.mdx`, and `src/yuzu/tests/`.
- Future direction: QML/Qt Quick is planned. Do not add QML now, but keep new
  behavior, state, and theme semantics reusable and avoid widget-only hacks.

## Qt style and theming

- Follow the active `QStyle` and `QPalette`. The desktop app sets Fusion in
  `src/yuzu/main.cpp`; the updater intentionally uses the platform style where
  configured. Do not set a different style on an individual widget or bypass
  the application style with custom painting unless the component owns a real
  custom control.
- Use palette roles, never literal colors for ordinary UI: `Window`, `WindowText`,
  `Base`, `AlternateBase`, `Text`, `Button`, `ButtonText`, `Highlight`,
  `HighlightedText`, `Mid`, `Midlight`, `Disabled::Text`, and
  `Disabled::WindowText`. Use `QPalette` roles for custom-painted controls and
  theme-aware colors. Existing literal colors are not a precedent for new code.
- Keep style sheets centralized and Qt-native. Use
  `dist/qt_themes/breeze/widgets.qss` with `palette(...)` selectors and shared
  `ConfigurationShared::Widget` behavior. If a local QSS is unavoidable, target
  a stable `objectName` and use palette roles. Do not import web/CSS layout
  concepts into QWidget construction.
- Support all five themes: System, Default Light, Default Dark, Eglantine Light,
  and Eglantine Dark. Confirm the page in light and dark, and check branded
  accent/badge surfaces in the Eglantine themes. System theme must update on
  runtime palette changes without stale cached colors.
- Use `QtCommon::Icons` for interface glyphs and Lucide names documented in
  `docs/developer/icons.mdx`. Do not add theme-specific icon copies or rely on
  `QIcon::fromTheme` for new UI glyphs. Icon-only buttons require an accessible
  name and tooltip. Do not depend on the SVG image plugin; the bundled set uses
  PNGs for a reason.
- Use `QStyle` metrics/hints and widget font metrics instead of magic pixel
  sizes: `pixelMetric(...)`, `sizeFromContents(...)`, `QFontMetrics::horizontalAdvance`,
  `QFontMetrics::elidedText`, and standard Qt layout spacing. Keep the compact
  desktop rhythm of nearby Eglantine pages.
- Text hierarchy comes from widget role and font weight/size established by the
  shared theme, not all-caps labels or hardcoded HTML styling. Use sentence case
  for new labels and headings. Put secondary explanation in helper text or a
  tooltip rather than stretching the layout.

## Qt layouts and widgets

- Use `QVBoxLayout`, `QHBoxLayout`, `QGridLayout`, `QFormLayout`, `QStackedWidget`,
  `QScrollArea`, stretch factors, spacers, and `QSizePolicy`. Do not position
  widgets with fixed `setGeometry`/absolute pixels. Set minimum sizes only to
  prevent collapse; verify long translated labels do not clip.
- Use standard Qt controls in their normal roles: `QDialogButtonBox` for dialog
  actions, `QGroupBox`/section headers for grouping, `QTabWidget` or sidebar
  lists for page navigation, `QFormLayout` with label buddies for fields,
  `QComboBox`/`QAbstractSpinBox` for bounded choices and numeric values, and
  `QCheckBox`/`QRadioButton` for boolean choices. Let controls keep platform
  keyboard and accessibility behavior.
- Prefer model/view widgets (`QAbstractItemModel` with `QTreeView`,
  `QListView`, `QTableView`) for collections. Do not create hundreds of child
  widgets for a list. Preserve selection, sorting, keyboard navigation, and
  context menus.
- Use `QDialogButtonBox` standard roles and order: OK/Apply/Cancel/Reset as
  appropriate. A dialog has one primary/default action. Escape and the window
  close button take the safe path; destructive actions are explicit verbs and
  are never the default.
- Give dialogs a parent, a title, a logical first focus widget, and a close
  path. Use modality only when the parent must be blocked; otherwise keep the
  user in the current flow. Use Qt standard dialogs (`QMessageBox`,
  `QFileDialog`, `QInputDialog`) where their platform behavior is appropriate.
- Reuse `ConfigurationShared`, existing configuration widgets, and setting
  linkage. Show global, per-game, and restored/default state consistently.
  Restart-required changes use `Settings::RestartRequirement` and the existing
  restart prompt; do not invent a second confirmation dialog.
- Keep the GUI thread responsive. Run I/O, scans, copies, network work, and
  other long work asynchronously, report progress, allow cancellation where
  practical, and disable actions while busy so they cannot double-trigger.
- Use `QFileInfo`/`QDir::toNativeSeparators` when showing paths, Qt number/unit
  formatting in UI, and clear units for values. Avoid raw internal addresses,
  implementation names, or jargon without context.
- Do not use HTML/CSS tricks to approximate Qt styling. Use `QLabel` rich text
  only where the existing UI deliberately needs it and never as a layout
  mechanism.

## Desktop UX standards

- Give every feature one obvious entry point in the existing menu, toolbar,
  sidebar, settings page, or context menu, and show a visible result after the
  action. Prefer extending an existing page over a new floating window.
- Preserve work: Apply/OK/Cancel, closing, switching per-game/global state, and
  restarting must not silently discard edits. For restart-required changes offer
  restart now or later and save configuration before acting.
- Use safe, reversible defaults. Provide Reset/Restore where a setting has a
  default, show the effect of non-obvious changes, and keep the last valid
  value when parsing fails.
- Keep the common path visible and move advanced or diagnostic options into an
  advanced/details section. Disabled controls should explain why they are
  disabled in a tooltip or nearby status.
- Keyboard and focus: tab order follows visual order; Enter activates the
  default action; Escape cancels; use existing hotkey registration for actions;
  focus is visible in every theme. Preserve standard Qt shortcuts and menu
  mnemonics.
- Accessibility: set `accessibleName` on icon-only or ambiguous controls and
  `accessibleDescription` for non-obvious state; associate labels with fields;
  expose important status announcements through `QAccessible` where needed;
  ensure contrast and keyboard paths work. Use `QStyle`/palette roles so Qt's
  accessible rendering stays consistent.
- Pair status colors with text, icon, or shape; do not encode state by color
  alone. Check disabled, warning, error, selected, and focused states in every
  theme.
- Empty, loading, error, busy, long-text, high-DPI, and narrow-window states are
  part of the feature. Validate errors beside the field with a concrete next
  step; keep technical detail in logs or expandable details.
- Translate every new user-visible string with `tr()` or the repository's
  translation context. Do not concatenate translated sentences or rely on
  English-only pluralization. Use `QLocale` where numbers, dates, or sizes are
  formatted.
- Match existing wording and icon names. Do not introduce a second name for the
  same concept or a second dialog pattern for the same action.

## HiDPI, platform, and verification

- Qt 6 handles device scaling: work in logical pixels, use style metrics and
  font metrics, and verify custom painting uses `devicePixelRatioF()`. Do not
  add platform-specific pixel branches for layout.
- Check Windows/macOS/Linux differences that affect UI: native font metrics,
  title bar/decoration, file dialogs, high-contrast palettes, and platform
  style. Do not assume a Linux-only window manager or compositor behavior.
- For UI changes, use `verify-eglantine`: build `qt-ui-tests` with
  `-DYUZU_QT_UI_TESTS=ON`, drive real widgets with `QTest`/`QSignalSpy`, and
  assert visible text/state, button roles, keyboard behavior, and persisted
  settings. Capture `QWidget::grab()` screenshots as evidence, inspect them in
  light/dark/Eglantine themes, and preserve evidence under the isolated run dir.
- Add stable `objectName`/accessible names as normal widget metadata where a
  test or accessibility tool needs a selector; do not add test-only production
  branches. For full-window-only behavior, use the bounded isolated manual
  launch from `verify-eglantine`; external Xvfb/AT-SPI/xdotool automation is a
  future opt-in layer.
- Run `interrogate` for adversarial UX review, `blast-radius` for global/per-game
  and cross-platform effects, `unslop`/`technical-writing` on user text, and
  update `.claude/skills/verify-eglantine/features/`.

## Future QML/Qt Quick migration

- QML/Qt Quick is the future direction, not the current renderer. Do not add QML
  files or migrate pages without an explicit task. Design new behavior so the
  migration does not need to reimplement it.
- Keep settings state, validation, restart decisions, formatting, list models,
  hotkey behavior, and accessibility/text contracts in shared non-widget code
  (`src/common/`, `src/qt_common/`, frontend services, or a small view-model
  seam) where practical. Widgets and future Qt Quick views call the same
  signals, properties, and models.
- Avoid encoding behavior in QWidget-only event filters, widget child traversal,
  `QStyleOption` assumptions, or `QWidget::grab()` side effects. Expose named
  actions, properties, and model roles instead.
- Use semantic palette roles and theme ids that map to Qt Quick Controls
  palettes and theme tokens. When QML is introduced, reuse the same icon set,
  spacing/typography intent, keyboard/accessibility rules, copy, and tests; do
  not copy web CSS/HTML conventions or rewrite design decisions.
- Do not build a speculative UI framework or duplicate frontend now. Keep the
  current Qt Widgets implementation clean and local until the QML migration is
  scheduled.

## Workflow

1. Read the nearby page, its `.ui`/construction code, `ConfigurationShared`,
   palette/QSS setup, and `docs/developer/icons.mdx`. Use `how` for runtime
   wiring and `why` for prior UI decisions.
2. For non-trivial changes use `architect` to settle state ownership, dialog
   flow, and the reusable non-widget seam before coding. Record a durable UI or
   architecture decision in `docs/adr/` when needed.
3. Implement with Qt layouts, palette roles, shared widgets, standard dialog
   roles, translated strings, and `QtCommon::Icons`; leave no comments.
4. Add or update Qt UI tests and verification evidence, check all themes and
   keyboard/focus paths, then update the verification feature map and docs.
5. Run `interrogate`, `blast-radius`, `comment-lint --check`, and
   `git diff --check` before handback.

## Quick review checklist

- Uses `QStyle`/`QPalette` roles and the five Eglantine themes, with no stray
  hardcoded colors or per-widget style overrides?
- Uses Qt layouts, standard widgets, `QDialogButtonBox` roles, model/view for
  collections, and style/font metrics instead of fixed pixel geometry?
- Handles keyboard focus/tab order, Escape/default buttons, shortcuts,
  accessibility names/descriptions, disabled reasons, and contrast?
- Covers loading, empty, error, busy, long-text, HiDPI, narrow-window, and
  platform font differences?
- Preserves unsaved edits, safe restart-now/later behavior, per-game/global
  state, and explicit destructive actions?
- Translates strings and avoids web/CSS idioms or unexplained jargon?
- Keeps reusable state and behavior outside widget internals for future QML/Qt
  Quick migration?
- Has runnable `verify-eglantine` evidence with tests, screenshots, and
  persisted-state checks?
