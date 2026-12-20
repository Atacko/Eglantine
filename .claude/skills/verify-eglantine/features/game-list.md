# Game list

## Sub-features

- Switch between **Tree View**, **Grid View**, and **Carousel View**.
- Configure game directories and optional deep scanning.
- Filter and search games from the search field.
- Show or hide game names on grid and carousel views.
- Change game icon size, favorites, and home-screen background options.
- Open a game's context menu for properties, folders, saves, and removal
  actions.

## How to get to it (user POV)

Start Eglantine with at least one configured game directory. Use **View > Game
List Mode > Tree View**, **Grid View**, or **Carousel View**. The game list
loads entries from the directories in the configuration file. Right-click a
game for **Properties** or open **Emulation > Configure Current Game...**.

## Driving it with qt-ui-tests

The main window menu actions are named `action_Tree_View`, `action_Grid_View`,
and `action_Carousel_View` in `src/yuzu/main.ui`. Their handlers are
`MainWindow::SetTreeView`, `SetGridView`, and `SetCarouselView`, which call
`MainWindow::SetGameListMode` and update
`UISettings::values.game_list_mode`. The carousel exposes accessible names
`Games`, `Previous game`, and `Next game`; game cards use object name
`GameCard`; the game details technical toggle is `gameTechnicalDetails`; the
home customization close button is `customizeClose`; color swatches use
`colorSwatch`.

Game directory data is stored in `qt-config.ini` under the `[Paths]` group as
`gamedirs` entries with `path`, `deep_scan`, and `expanded` keys. The game list
mode and icon sizes are stored under the `[UIGameList]` group, for example
`game_list_mode`, `grid_icon_size`, `carousel_icon_size`,
`carousel_side_count`, `carousel_banner_background`, `cache_game_list`, and
`favorites_expanded`.

The current small target does not instantiate `MainWindow`; it requires
`QtCommon` frontend services, game list workers, and a real or empty game
directory. A focused future test should construct the smallest `MainWindow` or
`GameList` fixture with temporary game directories and isolated
`$XDG_CONFIG_HOME/eglantine/qt-config.ini`, trigger the menu action with
`QAction::trigger()` or `QTest::mouseClick`, assert the visible view and
`UISettings::values.game_list_mode`, and grab the window. Keep game data
synthetic and small.

## Gotchas

- Starting the full Qt app writes game-list cache files and `qt-config.ini`;
  always set `HOME`, `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, and `XDG_CACHE_HOME`
  to temporary directories and use a bounded launch.
- The game list populates asynchronously through a worker. Wait for
  `GameList::PopulatingCompleted` or a visible item instead of sleeping.
- An empty game directory list is valid, but it does not prove game-specific
  actions. Use a tiny synthetic fixture or a temporary directory with a minimal
  recognizable game file when the journey needs entries.
- `MainWindow` constructs the Qt Vulkan device list and frontend services; the
  offscreen platform may log warnings that are not test failures.
- Do not point verification at the user's real game folders or library cache.
