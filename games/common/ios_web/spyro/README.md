# OpenPete iOS start screen (web version)

A small, self-contained start screen (no build step, no npm) shown in a WKWebView by
`games/common/ios_web_launcher.mm`. It replaces the UIKit `ios_launcher.mm` when the game is
configured with `-DOPENPETE_IOS_WEB_LAUNCHER=ON`. Same entry points (`ios_launcher.h`), same saved
settings, so switching back and forth keeps the disc choices.

- `index.html`, `launcher.css`, `launcher.js`: the page. It draws state and sends commands.
- `mock.js`: stands in for the native side when `index.html` is opened in a desktop browser
  (`?all` for the all-games app, `?disc=none|ready|missing`, `?game=0|1|2`).
- Commands (page to native, `webkit.messageHandlers.openpete.postMessage({id, cmd, args})`):
  `state`, `select_disc`, `add_discs`, `play`, `set_resolution`, `set_key`, `fetch_artwork`,
  `export_cards`, `import_card`, `share_log`. Replies arrive as `window.__reply(id, ok, value)`;
  controller presses as `window.__pad(action)`.
- Pictures: `openpete-art://disc/<tag>` (bundled disc scan) and `openpete-art://hero/<tag>` (Artwork/).

The page is original to OpenPete. `../launcher/` is an unused copy of OpenRAC's launcher frontend
(GPL-3.0-or-later) kept for reference; nothing here is built from it.
