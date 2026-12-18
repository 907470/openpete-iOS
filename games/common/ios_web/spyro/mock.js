// Browser preview only: with no native side, stand in for it. Open index.html in a browser.
"use strict";
(() => {
  if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.openpete) return;
  const q = new URLSearchParams(location.search);
  const all = q.has("all");
  const games = [
    { tag: "spyro1", title: "Spyro the Dragon", year: "1998", appName: "OpenPete Spyro 1", accent: "#D9B04A", ink: "#1A1405", top: "#1B2550", bottom: "#090C1C" },
    { tag: "spyro2", title: "Spyro 2: Ripto's Rage!", year: "1999", appName: "OpenPete Spyro 2", accent: "#E8DDBE", ink: "#2A1A2C", top: "#4A2552", bottom: "#170C1A" },
    { tag: "spyro3", title: "Spyro: Year of the Dragon", year: "2000", appName: "OpenPete Spyro 3", accent: "#F2D400", ink: "#1E1500", top: "#2E1866", bottom: "#0F0820" },
  ];
  const disc = q.get("disc");   // ?disc=none|ready|missing
  const S = {
    version: "1.0.0", appName: "OpenPete", mineTitle: games[0].title, shown: +(q.get("game") || 0), resolution: "", artStamp: 0, hasKey: false,
    resolutions: [["", "Screen (default)"], ["1", "1\u00D7 original"], ["2", "2\u00D7"], ["3", "3\u00D7"], ["4", "4\u00D7"]],
    settings: [
      { key: "resolution", label: "Resolution", value: "", hint: "How many pixels the 3D scene is drawn with.", choices: [["", "Screen (default)"], ["1", "1\u00D7 original"], ["2", "2\u00D7"], ["3", "3\u00D7"], ["4", "4\u00D7"]] },
      { key: "render_fps", label: "Frame rate", value: "", hint: "Auto draws up to the refresh rate; 30 runs coolest.", choices: [["", "Auto"], ["0", "Original"], ["30", "30"], ["60", "60"]] },
      { key: "ssaa", label: "Supersampling", value: "", hint: "Smoother edges at N\u00D7N the work.", choices: [["", "Auto"], ["1", "Off"], ["2", "2\u00D7"], ["3", "3\u00D7"]] },
      { key: "vsync", label: "VSync", value: "", hint: "Locks pictures to the refresh.", choices: [["", "Auto"], ["1", "On"], ["0", "Off"]] },
      { key: "perf_stats", label: "Frame counter", value: "", hint: "The corner readout.", choices: [["", "Auto"], ["off", "Off"], ["fps", "FPS"], ["detailed", "Detailed"]] },
    ],
    cards: [{ slot: 1, modified: "Dec 12, 2026 at 8:14 PM" }, { slot: 2, modified: null }],
    games: games.map((g, i) => ({
      ...g, owned: all || i === 0, hasArt: false,
      discs: disc && disc !== "none" && (all || i === 0) ? ["Spyro the Dragon.cue"] : [],
      picked: disc && disc !== "none" && (all || i === 0) ? "Spyro the Dragon.cue" : null,
      missing: disc === "missing" && (all || i === 0) ? ["Spyro the Dragon (Track 1).bin"] : [],
    })),
  };
  const run = (cmd, a) => {
    if (cmd === "state") return S;
    if (cmd === "set_resolution") { S.resolution = a.value; return { state: S }; }
    if (cmd === "set_setting") { const st = S.settings.find((x) => x.key === a.key); if (st) st.value = a.value; if (a.key === "resolution") S.resolution = a.value; return { state: S }; }
    if (cmd === "reset_settings") { S.settings.forEach((x) => (x.value = "")); S.resolution = ""; return { state: S }; }
    if (cmd === "set_key") { S.hasKey = !!a.key; return { state: S }; }
    if (cmd === "play") return { alert: { title: "Preview", message: "Play " + a.tag } };
    return { alert: { title: "Preview", message: cmd + " runs on the device." } };
  };
  window.webkit = { messageHandlers: { openpete: { postMessage: ({ id, cmd, args }) =>
    setTimeout(() => window.__reply(id, true, JSON.parse(JSON.stringify(run(cmd, args)))), 10) } } };
})();
