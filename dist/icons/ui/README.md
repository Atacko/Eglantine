# UI glyphs

The single source of small UI icons for the Qt frontend. Every `.svg` is a
[Lucide](https://lucide.dev) 1.84.0 source (ISC, see `LICENSE`), normalised to a
24x24 viewBox with `fill="none"` and a black stroke. Each icon has a 512x512
PNG rendered from that SVG, and `ui.qrc` bundles the PNG. `QtCommon::Icons`
tints the PNG at runtime from the current palette, so there are no light/dark
copies of a glyph.

Do not hand-edit these files. To add or change one, copy the matching Lucide
SVG, replace `currentColor` with `#000000`, render it to a 512x512 PNG with
`magick -background none -density 2048 name.svg -resize 512x512 -strip name.png`,
and add the PNG to `ui.qrc`. Keep the file name equal to the semantic name
passed to `QtCommon::Icons::Get()`.

## Files

| Name | Lucide source | Used for |
| --- | --- | --- |
| `folder` | `folder` | game directories |
| `bad_folder` | `folder-x` | missing game directories |
| `plus_folder` | `folder-plus` | empty game list |
| `list-add` | `plus` | add game directory |
| `star` | `star` | favourites |
| `sd_card` | `memory-stick` | SDMC directory |
| `chip` | `cpu` | NAND directories |
| `no_avatar` | `circle-user` | players without an avatar |
| `checked` | `check` | valid account fields |
| `failed` | `x` | invalid account fields |
| `connected` | `wifi` | connected to a room |
| `connected_notification` | `wifi` + dot | unread room messages |
| `disconnected` | `wifi-off` | not connected |
| `lock` | `lock` | password protected room |
| `view-refresh` | `refresh-cw` | game list refresh |
| `user-trash` | `trash-2` | clear data |
| `upload` | `upload` | import data |
| `download` | `download` | export data |
| `info` | `info` | informational affordances |
| `languages` | `languages` | per-language title metadata |
| `customize` | `sliders-horizontal` | home screen customisation |
| `paintbrush` | `paintbrush` | edit artwork |
| `close` | `x` | panel and filter close buttons |
| `chevron-right` | `chevron-right` | game list headers (collapsed) |
| `chevron-down` | `chevron-down` | game list headers (expanded) |
| `hard-drive-download` | `hard-drive-download` | File > Install Files to NAND |
| `file-input` | `file-input` | File > Load File |
| `folder-open` | `folder-open` | File > Load Folder |
| `history` | `history` | File > Recent Files |
| `nfc` | `nfc` | amiibo menus |
| `folders` | `folders` | File > Open Eglantine Folders |
| `folder-root` | `folder-root` | root data folder |
| `folder-cog` | `folder-cog` | mod folder |
| `scroll-text` | `scroll-text` | log folder |
| `log-out` | `log-out` | File > Exit |
| `pause` | `pause` | Emulation > Pause |
| `play` | `play` | Emulation > Continue, TAS > Start |
| `square` | `square` | Emulation > Stop |
| `rotate-ccw` | `rotate-ccw` | restart and TAS reset |
| `settings` | `settings` | Configure, Configure TAS |
| `sliders-vertical` | `sliders-vertical` | Configure Current Game |
| `sparkles` | `sparkles` | post-processing shaders |
| `scaling` | `scaling` | View > Reset Window Size |
| `bug` | `bug` | View > Debugging |
| `layout-list` | `layout-list` | View > Game List Mode, tree view button |
| `image` | `image` | View > Game Icon Size |
| `key-round` | `key-round` | Install Decryption Keys |
| `microchip` | `microchip` | Install Firmware |
| `file-archive` | `file-archive` | firmware from ZIP |
| `shield-check` | `shield-check` | Verify Installed Contents |
| `database` | `database` | Data Manager |
| `user-pen` | `user-pen` | amiibo nickname and owner |
| `archive-restore` | `archive-restore` | restore amiibo |
| `eraser` | `eraser` | format amiibo |
| `app-window` | `app-window` | Launch Applet |
| `house` | `house` | Home Menu applet |
| `smile` | `smile` | Mii Editor applet |
| `gamepad-2` | `gamepad-2` | Controller applet |
| `images` | `images` | Album applet |
| `link` | `link` | Create Home Menu Shortcut |
| `monitor` | `monitor` | desktop shortcut |
| `layout-grid` | `layout-grid` | application menu shortcut, grid view button |
| `camera` | `camera` | Capture Screenshot |
| `keyboard` | `keyboard` | TAS |
| `circle-dot` | `circle-dot` | TAS > Record |
| `globe` | `globe` | public game lobby |
| `circle-plus` | `circle-plus` | create room |
| `plug` | `plug` | direct connect |
| `users` | `users` | show current room |
| `door-open` | `door-open` | leave room |
| `puzzle` | `puzzle` | mods page |
| `book-open` | `book-open` | user handbook |
| `circle-fading-arrow-up` | `circle-fading-arrow-up` | check for updates |
| `layers` | `layers` | version manager |
| `package` | `package` | dependencies |
| `undo-2` | `undo-2` | restore previous version |
| `gallery-horizontal-end` | `gallery-horizontal-end` | carousel view button |
| `arrow-up-narrow-wide` | `arrow-up-narrow-wide` | ascending sort |
| `arrow-down-wide-narrow` | `arrow-down-wide-narrow` | descending sort |
| `search` | `search` | game list search |

## Control glyphs

`control/` holds the six PNGs that Qt style sheets cannot tint. They keep the
existing `@check-ink@` substitution from `widgets.qss`: `check-dark`,
`check-light`, `mixed-dark` and `mixed-light` carry the ink colour baked in, and
the chevrons use the neutral `#8a9097` of the old PNGs. They are rendered at
64x64 from the matching SVG sources beside them.
