// OpenPete's iOS start screen, web version. All files and the game's boot belong to the native side
// (ios_web_launcher.mm); this page draws state and sends commands over one message handler.
"use strict";
(() => {
  const $ = (id) => document.getElementById(id);
  const pending = new Map();
  let next = 0;
  let S = null;            // the state last sent by the native side
  let tab = "games";
  let shown = 0;
  let busy = false;

  // Native -> page: a reply to a command, or a controller press.
  window.__reply = (id, ok, value) => {
    const p = pending.get(id);
    if (!p) return;
    pending.delete(id);
    ok ? p.resolve(value) : p.reject(new Error(String(value)));
  };

  function call(cmd, args) {
    return new Promise((resolve, reject) => {
      const id = ++next;
      pending.set(id, { resolve, reject });
      try {
        window.webkit.messageHandlers.openpete.postMessage({ id, cmd, args: args || {} });
      } catch (e) { pending.delete(id); reject(e); }
    });
  }

  async function act(cmd, args) {
    if (busy) return;
    busy = true;
    try {
      const r = await call(cmd, args);
      if (r && r.state) S = r.state;
      if (r && r.alert) await sheet({ title: r.alert.title, message: r.alert.message, actions: [["OK", "go"]] });
    } catch (e) {
      await sheet({ title: "Something went wrong", message: e.message, actions: [["OK", "go"]] });
    } finally { busy = false; }
    render();
  }

  // ---- A modal sheet: choices, a text field, or a message ----
  let closeSheet = null;
  function sheet({ title, message, choices, input, actions }) {
    return new Promise((resolve) => {
      $("sheet-title").textContent = title || "";
      $("sheet-msg").textContent = message || "";
      const body = $("sheet-body"), acts = $("sheet-actions");
      body.replaceChildren(); acts.replaceChildren();
      let field = null;
      const done = (v) => { $("sheet").hidden = true; closeSheet = null; resolve(v); };
      closeSheet = () => done(null);
      for (const c of choices || []) {
        const b = document.createElement("button");
        b.textContent = c.label; if (c.on) b.className = "on";
        b.onclick = () => done(c.value);
        body.append(b);
      }
      if (input) {
        field = document.createElement("input");
        field.placeholder = input.placeholder || ""; field.value = input.value || "";
        field.autocapitalize = "none"; field.autocomplete = "off"; field.spellcheck = false;
        body.append(field);
      }
      for (const [label, kind] of actions || [["Cancel", ""]]) {
        const b = document.createElement("button");
        b.textContent = label; if (kind) b.className = kind;
        b.onclick = () => done(field ? (kind === "go" ? field.value : null) : (kind === "go" ? true : null));
        acts.append(b);
      }
      $("sheet").hidden = false;
    });
  }

  // ---- Drawing the state ----
  const game = () => S.games[shown];
  const owned = (g) => g.owned;

  function setColors(g) {
    const r = document.documentElement.style;
    r.setProperty("--accent", g.accent); r.setProperty("--ink", g.ink);
    r.setProperty("--top", g.top); r.setProperty("--bottom", g.bottom);
  }

  function renderRail() {
    const rail = $("rail");
    if (rail.children.length !== S.games.length) {
      rail.replaceChildren(...S.games.map((g, i) => {
        const b = document.createElement("button");
        b.className = "disc"; b.setAttribute("aria-label", g.title);
        b.onclick = () => { shown = i; tab = "games"; render(); };
        const img = new Image();
        img.alt = ""; img.src = "openpete-art://disc/" + g.tag;
        img.onerror = () => {
          const d = document.createElement("div");
          d.className = "plain-disc"; d.style.setProperty("--c", g.accent); d.textContent = String(i + 1);
          img.replaceWith(d);
        };
        b.append(img);
        return b;
      }));
    }
    [...rail.children].forEach((b, i) => {
      b.classList.toggle("chosen", tab === "games" && i === shown);
      b.classList.toggle("off", !owned(S.games[i]));
    });
  }

  function step(text, done) {
    const li = document.createElement("li");
    li.textContent = text; if (done) li.className = "done";
    return li;
  }

  function render() {
    if (!S) return;
    const g = game();
    setColors(g);
    $("version").textContent = S.version || "?";
    $("art").style.backgroundImage = g.hasArt ? `url("openpete-art://hero/${g.tag}?v=${S.artStamp || 0}")` : "none";
    document.querySelectorAll("#tabs button").forEach((b) => b.classList.toggle("on", b.dataset.tab === tab));
    for (const t of ["games", "saves", "logs", "settings"]) $("pane-" + t).hidden = tab !== t;
    renderRail();

    if (tab === "games") {
      $("year").textContent = g.year;
      $("title").textContent = g.title;
      const have = !!g.picked, missing = g.missing || [];
      const ready = g.owned && have && !missing.length;
      const main = $("main");
      main.disabled = !g.owned;
      main.textContent = !g.owned ? "Not in this app" : ready ? "\u25B6  Play" : have ? "Add the missing track" : "Set up from your disc";
      const resLabel = S.resolution ? S.resolution + "\u00D7" : "Screen";
      $("res").textContent = resLabel; $("res").hidden = !g.owned;
      $("more").hidden = !g.owned;
      const note = $("note");
      if (!g.owned) { note.className = "accent"; note.textContent = `This app plays ${S.mineTitle}. ${g.title} is its own app: ${g.appName}.`; }
      else if (missing.length) { note.className = "warn"; note.textContent = `${g.picked} needs ${missing.join(", ")}. Add it with \u201CSet up from your disc\u201D.`; }
      else if (have) { note.className = ""; note.textContent = g.picked; }
      else { note.className = "hint"; note.textContent = `Choose your own ${g.title} disc image: the .cue with its .bin file(s), or one .bin. Nothing is downloaded.`; }
      const steps = $("steps");
      steps.hidden = !g.owned;
      steps.replaceChildren(step("Disc set up", have), step("Tracks found", have && !missing.length), step("Ready to play", ready));
    } else if (tab === "settings") {
      $("settings-list").replaceChildren(...S.settings.map((st) => {
        const box = document.createElement("div"); box.className = "setting";
        const row = document.createElement("div"); row.className = "row";
        const name = document.createElement("span"); name.className = "name"; name.textContent = st.label;
        const seg = document.createElement("div"); seg.className = "seg";
        for (const [value, label] of st.choices) {
          const b = document.createElement("button");
          b.textContent = label; if (value === st.value) b.className = "on";
          b.onclick = () => act("set_setting", { key: st.key, value });
          seg.append(b);
        }
        row.append(name, seg);
        const hint = document.createElement("div"); hint.className = "hint"; hint.textContent = st.hint;
        box.append(row, hint);
        return box;
      }));
    } else if (tab === "saves") {
      $("cards").replaceChildren(...S.cards.map((c) => {
        const li = document.createElement("li");
        li.textContent = `Card ${c.slot} \u2014 ` + (c.modified ? "last saved " + c.modified : "empty (made the first time the game saves)");
        return li;
      }));
    }
  }

  // ---- Actions ----
  const mainPress = () => {
    const g = game();
    if (!g.owned) return;
    if (!g.picked || (g.missing && g.missing.length)) return act("add_discs", { tag: g.tag });
    return act("play", { tag: g.tag });
  };

  async function morePress() {
    const g = game();
    if (!g.owned) return;
    const choices = [{ label: "Add a disc image\u2026", value: "add" }];
    if (g.discs.length > 1) for (const d of g.discs) choices.push({ label: "Play: " + d, value: "disc:" + d, on: d === g.picked });
    choices.push({ label: "Get background from SteamGridDB", value: "art" },
                 { label: "SteamGridDB API key\u2026", value: "key" },
                 { label: "Where are my files?", value: "files" });
    const v = await sheet({ title: g.title, choices, actions: [["Close", ""]] });
    if (!v) return;
    if (v === "add") return act("add_discs", { tag: g.tag });
    if (v.startsWith("disc:")) return act("select_disc", { tag: g.tag, disc: v.slice(5) });
    if (v === "art") {
      if (!S.hasKey) return keyPrompt(() => act("fetch_artwork", { tag: g.tag }));
      return act("fetch_artwork", { tag: g.tag });
    }
    if (v === "key") return keyPrompt();
    if (v === "files")
      await sheet({ title: "Your files", message: `Open the Files app \u2192 On My iPhone \u2192 ${S.appName || "OpenPete"}.\n\nArtwork: backgrounds (spyro1.jpg \u2026), or drop your own\nSpyro Game: your disc images\nSaves: memory cards\nLogs: one pair per launch`, actions: [["OK", "go"]] });
  }

  async function keyPrompt(then) {
    const k = await sheet({ title: "SteamGridDB API key", message: "Free at steamgriddb.com \u2192 Preferences \u2192 API. It stays on this device.",
      input: { placeholder: "API key" }, actions: [["Cancel", ""], ["Save", "go"]] });
    if (k === null) return;
    await act("set_key", { key: k.trim() });
    if (k.trim() && then) then();
  }

  async function resPress() {
    const v = await sheet({ title: "Resolution", choices: S.resolutions.map(([value, label]) => ({ label, value: "r:" + value, on: value === S.resolution })), actions: [["Close", ""]] });
    if (v) return act("set_resolution", { value: v.slice(2) });
  }

  async function importPress() {
    const v = await sheet({ title: "Import into which card?", message: "The card there now is backed up first.",
      choices: [1, 2].map((n) => ({ label: "Memory card " + n, value: n })), actions: [["Cancel", ""]] });
    if (v) return act("import_card", { slot: v });
  }

  $("main").onclick = mainPress;
  $("more").onclick = morePress;
  $("res").onclick = resPress;
  $("export").onclick = () => act("export_cards");
  $("import").onclick = importPress;
  $("sharelog").onclick = () => act("share_log");
  $("reset").onclick = () => act("reset_settings");
  document.querySelectorAll("#tabs button").forEach((b) => (b.onclick = () => { tab = b.dataset.tab; render(); }));

  // A controller (relayed by the native side, which reads GCController): up/down game, L1/R1 tab, A main, X more, B back.
  window.__pad = (a) => {
    if (!S) return;
    if (!$("sheet").hidden) { if (a === "back" && closeSheet) closeSheet(); return; }
    const tabs = ["games", "saves", "logs", "settings"];
    if (a === "up" || a === "down") { tab = "games"; shown = Math.max(0, Math.min(S.games.length - 1, shown + (a === "up" ? -1 : 1))); render(); }
    else if (a === "prev" || a === "nextTab") { tab = tabs[Math.max(0, Math.min(3, tabs.indexOf(tab) + (a === "prev" ? -1 : 1)))]; render(); }
    else if (a === "main") { tab === "games" ? mainPress() : tab === "saves" ? act("export_cards") : tab === "logs" ? act("share_log") : null; }
    else if (a === "more" && tab === "games" && game().owned) act("add_discs", { tag: game().tag });
  };

  window.addEventListener("DOMContentLoaded", async () => {
    try {
      S = await call("state");
      shown = S.shown || 0;
      render();
    } catch (e) {
      document.body.insertAdjacentText("beforeend", "The launcher could not start: " + e.message);
    }
  });
})();
