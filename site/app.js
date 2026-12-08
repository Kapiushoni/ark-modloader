// AmberModding site: language switch (Russian in the HTML, English here), the mod catalog
// (mods.js, made by tools/make_site.py) and download links of the newest GitHub release.
(function () {
  "use strict";
  var REPO = "Kapiushoni/ark-modloader";

  var EN = {
    nav_features: "Features", nav_mods: "Mods", nav_install: "Install", nav_modders: "Make a mod",
    hero_title: "Mods for ARK:&nbsp;Survival Evolved Mobile",
    hero_lead: "A mod loader for ARK Mobile 2.0.29. A MODS menu right in the game, graphics beyond the game's settings, cheats, spawning, teleports, playing with friends — and anything you write yourself.",
    cta_download: "Download", cta_make: "Make your own mod",
    hero_note: "Free and open source (GPL-3.0). For single player and unofficial servers.",
    features_title: "What it does",
    f1_t: "MODS menu in the game", f1: "Mods with icons and versions, on and off switches, mod settings and windows — in the main menu and in the middle of a game.",
    f2_t: "Scripts that reach the whole game", f2: "AngelScript: ARK's classes, fields and functions by name, as in the engine's C++. Hooks on game functions, calls into any engine code.",
    f3_t: "Your own assets and blueprints", f3: "Items, dino variants, structures and windows — in the Unreal Engine 4.17 editor, as children of the game's classes. Pak files in mods, replaced game assets.",
    f4_t: "Live reload", f4: "Save a mod file and it runs in the game a couple of seconds later. A script error goes to the log with its line number; the game keeps running.",
    f5_t: "Crash protection", f5: "If a mod crashes the game, the loader finds it and turns it off on the next start. The report is in the crashes folder.",
    f6_t: "In the game's language", f6: "Mods are translated with files in their folders; what is missing comes from ARK's own localization — 23 languages.",
    shots_title: "How it looks",
    shot1: "The MODS menu", shot2: "Developer Tools: any object of the game, its fields and functions",
    shot3: "Engine console and FPS counter",
    mods_title: "Bundled mods", mods_sub: "Installed with the loader. Turn off what you don't need in the MODS menu.",
    install_title: "Install", install_latest: "Latest version:", install_all: "all releases",
    way1_tag: "Android, root",
    way1: "The app installs, updates and removes the loader right on the device. Magisk, KernelSU, APatch or an emulator's root.",
    way1_s1: "Install the APK and open it.", way1_s2: "Tap Install — the app downloads the newest version.",
    way1_s3: "Start the game: MODS is under EXIT in the main menu.", dl_apk: "Download APK",
    way2_t: "Phone: Magisk module",
    way2: "For an arm64 phone with Android 7+ and Magisk with Zygisk (or KernelSU / APatch + ZygiskNext). Game files stay untouched.",
    way2_s1: "Magisk → Modules → Install from storage → the zip.", way2_s2: "Reboot the phone and start the game.",
    dl_magisk: "Download the module",
    way3_t: "MuMu emulator (Windows)",
    way3: "An installer for the PC: finds MuMu Player 12, installs the loader and the mods, starts the game.",
    way3_s1: "Turn on root in MuMu: Settings → Other.", way3_s2: "Unpack the archive and run install.bat (Python 3 needed).",
    dl_zip: "Download for MuMu",
    install_note: "ARK: Survival Evolved Mobile 2.0.29 is required. Mods and their settings live in Android/data/…/files/ArkMods and survive loader updates.",
    modders_title: "Your own mod in five minutes",
    modders_1: "A mod is a folder in ArkMods with a mod.json and a script. Nothing to build: save, and the loader reloads the mod on the fly.",
    modders_2: "Class and field names come from the SDK dump (MODS → DUMP SDK), and so does autocompletion in VS Code. Developer Tools shows any game object live.",
    devkit_title: "Mods in the Unreal editor: ARK Mobile Dev Kit",
    devkit_sub: "Blueprints instead of code: take a game class — stone, dodo, storage box — and change what you need in the editor. The model, AI, icons and the rest stay the game's.",
    devkit_1: "Install Unreal Engine 4.17 from the Epic Games Launcher (with the Android platform).",
    devkit_2: "Unpack the Dev Kit to a short folder such as C:\\ArkDevKit, put your game's .obb files into Game and run setup.bat — it makes editor stand-ins of every game class.",
    devkit_3: "Open the editor (open_editor.bat), make a child blueprint in Content/Mods/&lt;mod&gt; and change its Class Defaults.",
    devkit_4: "build_mod.bat &lt;mod&gt; builds a mod folder ready for ArkMods.",
    devkit_note: "No Visual Studio or Python needed. No game files are distributed: everyone prepares the editor from their own copy of the game. Examples inside: a window, an item, a dino, a structure.",
    dl_devkit: "Download the Dev Kit", devkit_guide: "Guide (Russian)",
    doc_guide: "Guide for mod makers (Russian)", doc_manifest: "The mod.json format", doc_examples: "Examples: hooks, spawning, UI", doc_template: "Mod templates",
    q1: "Can I use mods on official servers?", a1: "No. The loader is for single player and unofficial servers. The Netplay mod lets you play with friends on your own island.",
    q2: "Which game version is needed?", a2: "ARK: Survival Evolved Mobile 2.0.29 (versionCode 152). On other versions the loader may not work — the installers warn about it.",
    q3: "Does it work without root?", a3: "Not yet: the loader has to get into the game's process. On a PC the easiest is the MuMu emulator, where root is a setting.",
    q4: "How do I remove it?", a4: "With Uninstall in AmberInstaller, as a normal module in Magisk, or uninstall.bat on the PC. The game's file goes back to the original.",
    q5: "A mod broke the game — what now?", a5: "Restart the game: the loader turns off the mod that crashed it and marks it in the MODS menu. The report is in ArkMods/crashes.",
    footer_made: "we make ArkModLoader",
    footer_legal: "Not affiliated with Studio Wildcard. ARK: Survival Evolved is a trademark of Studio Wildcard. No game files are distributed."
  };
  var UI = {
    ru: { system: "системный", example: "пример", by: "автор: ", missing: "в этом релизе нет", title: document.title },
    en: { system: "system", example: "example", by: "by ", missing: "not in this release", title: "AmberModding — ArkModLoader, mods for ARK Mobile" }
  };

  var RU = {};
  var nodes = document.querySelectorAll("[data-t]");
  for (var i = 0; i < nodes.length; i++) RU[nodes[i].getAttribute("data-t")] = nodes[i].innerHTML;

  var lang = localStorage.getItem("lang") || ((navigator.language || "").toLowerCase().indexOf("ru") === 0 ? "ru" : "en");

  function esc(s) {
    return String(s).replace(/[&<>"]/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]; });
  }

  function renderMods() {
    var box = document.getElementById("mod-list");
    if (!box || !window.MODS) return;
    var html = "";
    window.MODS.forEach(function (m) {
      var ru = lang === "ru";
      var tag = m.system ? UI[lang].system : m.example ? UI[lang].example : "";
      html += '<article class="mod">' +
        (m.icon ? '<img src="' + esc(m.icon) + '" alt="" loading="lazy">' : "") +
        "<div><h3>" + esc(ru ? m.name_ru : m.name) + ' <span class="ver">' + esc(m.version) + "</span>" +
        (tag ? ' <span class="tag">' + tag + "</span>" : "") + "</h3>" +
        "<p>" + esc(ru ? m.description_ru : m.description) + "</p>" +
        (m.authors ? '<div class="by">' + UI[lang].by + esc(m.authors) + "</div>" : "") +
        "</div></article>";
    });
    box.innerHTML = html;
  }

  function apply() {
    document.documentElement.lang = lang;
    for (var i = 0; i < nodes.length; i++) {
      var k = nodes[i].getAttribute("data-t");
      var t = lang === "en" ? EN[k] : RU[k];
      if (t !== undefined) nodes[i].innerHTML = t;
    }
    document.title = UI[lang].title;
    document.getElementById("lang").textContent = lang === "ru" ? "EN" : "RU";
    renderMods();
  }

  document.getElementById("lang").addEventListener("click", function () {
    lang = lang === "ru" ? "en" : "ru";
    localStorage.setItem("lang", lang);
    apply();
  });
  apply();

  // newest release: version and direct download links (the buttons keep the releases page otherwise)
  fetch("https://api.github.com/repos/" + REPO + "/releases/latest", { headers: { Accept: "application/vnd.github+json" } })
    .then(function (r) { return r.ok ? r.json() : Promise.reject(r.status); })
    .then(function (rel) {
      var v = String(rel.tag_name || "").replace(/^v/, "");
      document.getElementById("latest").textContent = v;
      document.getElementById("hero-version").textContent = v;
      var pick = function (test) {
        return (rel.assets || []).filter(function (a) { return test(a.name); })[0];
      };
      var assets = {
        "dl-apk": pick(function (n) { return /\.apk$/i.test(n); }),
        "dl-magisk": pick(function (n) { return /-magisk\.zip$/i.test(n); }),
        "dl-zip": pick(function (n) { return /\.zip$/i.test(n) && !/-magisk\.zip$/i.test(n) && !/^ArkDevKit/i.test(n); }),
        "dl-devkit": pick(function (n) { return /^ArkDevKit.*\.zip$/i.test(n); })
      };
      Object.keys(assets).forEach(function (id) {
        var a = assets[id], el = document.getElementById(id);
        if (a) {
          el.href = a.browser_download_url;
          el.title = a.name + " · " + (a.size / 1048576).toFixed(1) + " MB";
        } else {
          el.title = UI[lang].missing;
        }
      });
    })
    .catch(function () { document.getElementById("latest").textContent = "—"; });
})();
