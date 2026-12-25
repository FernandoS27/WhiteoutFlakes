#!/usr/bin/env python3
"""Build the WhiteoutFlakes guide (GUIDE_DESIGN.md).

    python scripts/guide.py build               write every generated file
    python scripts/guide.py check               fail if one differs from its sources
    python scripts/guide.py shots [name ...]    take the pictures: needs the viewer and the models
    python scripts/guide.py clips [name ...]    cut a tutorial's stills and clips out of its recordings
    python scripts/guide.py coverage [prefix]   what the guide has not named yet
    python scripts/guide.py web <dir>           the one-page edition, for publishing

Reads   guide/guide.json                   the chapters, in order, and the languages; a chapter
                                           with `parts` is a section, and each part a page of its own
        guide/shell.html                   what every page shares
        guide/pages/<chapter>.html         a chapter's structure: markup and tokens
        guide/strings/<lang>/<chapter>.json    its prose, one file a language
        guide/shots.json                   every picture, as a `--ui-shot`, or as a frame of a `model`
                                           alone (a `turn`), which needs that game installed
        guide/clips.json                   a tutorial's stills and clips, as parts of recordings
        guide/guide.css
        resources/lang/<lang>.ini          the interface's own words
        tools/editor/ui/hotkeys.*    its command keys
        tools/editor/documents/document.h    the workspaces' keys (`coverage`)

Writes  resources/guide/<lang>/<chapter>.html, resources/guide/guide.css,
        resources/guide/img/*.webp (`shots`, `clips`), GUIDE.md and guide/markdown/*.md

Tokens  {{T:key}}        prose, from the chapter's strings (or `_shell`'s)
        {{UI:key}}       a catalog value as the interface shows it, marked up; {{UIT:key}} as bare text
        {{KEY:command}}  that command's default keys, as key caps; {{KEYT:command}} as bare text;
                         {{KEY1:command}} the first of them alone, for a sentence
        {{IMG:name}}     a picture's address; its `<img>` also gets the picture's size

Nothing generated is edited by hand. The pictures are the one output `build`
does not make: WebP bytes depend on the Pillow version, so `shots` and `clips`
write them and `check` only asks that `img/` holds exactly the ones the pages use.

A clip is two pictures: `<name>.webp`, a still of where it ends, and
`<name>-play.webp`, the animation. A page links the first to the second, so
the clip plays when it is asked to and a reader with no script still reaches it.

`shots` runs the viewer named by `--exe` with that viewer's own settings, so take
the pictures with a private copy of it. The games' pictures were taken with
Exposure=1.6 under [Display] and Grid=0 under [Viewport].
"""

from __future__ import annotations

import html
import json
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GUIDE = ROOT / "guide"
OUT = ROOT / "resources" / "guide"
IMG = OUT / "img"
MARKDOWN = GUIDE / "markdown"
CATALOGS = ROOT / "resources" / "lang"
HOTKEYS = ROOT / "tools" / "editor" / "ui"
HOTKEY_ENUM = ROOT / "tools" / "editor" / "edit" / "hotkey.h"

QUALITY = 82  # as the Mill guide's: a fifth of the PNG, and 11 px text still reads
FRAME = (1120, 700)  # a model's picture: a card's 16:10, at twice the width a page gives one of a pair

T_TOKEN = re.compile(r"\{\{T:([\w.\-]+)\}\}")
UI_TOKEN = re.compile(r"\{\{(UIT?):([\w.\-]+)\}\}")
KEY_TOKEN = re.compile(r"\{\{(KEY[T1]?):(\w+)\}\}")
IMG_TOKEN = re.compile(r"\{\{IMG:([\w\-]+)\}\}")
IMG_TAG = re.compile(r'<img src="\{\{IMG:([\w\-]+)\}\}"')
ANY_TOKEN = re.compile(r"\{\{[^}]*\}\}")

# What a browser wants in `lang`, where it is not the catalog's own code.
HTML_LANG = {"pt-br": "pt-BR", "zh": "zh-Hans", "zh-hant": "zh-Hant"}


class GuideError(SystemExit):
    """A source the guide cannot be built from, said in one line."""

    def __init__(self, message: str):
        super().__init__(f"guide: {message}")


# ---------------------------------------------------------------------------------------------
# The interface's words
# ---------------------------------------------------------------------------------------------


def load_catalog(code: str) -> dict[str, str]:
    """`resources/lang/<code>.ini`, read as `Localizer::loadInto` reads it."""
    path = CATALOGS / f"{code}.ini"
    if not path.exists():
        raise GuideError(f"no catalog {path}")
    table: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        if not line or line[0] in "#;[" or "=" not in line:
            continue
        key, value = line.split("=", 1)
        table[key] = re.sub(r"\\([nt\\])", lambda m: {"n": "\n", "t": "\t", "\\": "\\"}[m.group(1)], value)
    ctrl = table.get("hotkey.mod.ctrl", "Ctrl")
    for key, value in table.items():
        if "{mod." in value:
            table[key] = value.replace("{mod.cmd}", ctrl).replace("{mod.alt}", "Alt")
    return table


# ---------------------------------------------------------------------------------------------
# The interface's keys
# ---------------------------------------------------------------------------------------------

# hotkeys.cpp's KeyCatalogName and KeyGlyph: the keys whose names the catalogs carry, and the
# punctuation keys as a US layout prints them. Every other key is its ImGui name.
KEY_CATALOG = {
    "PageUp": "hotkey.key.page_up", "PageDown": "hotkey.key.page_down", "Delete": "hotkey.key.delete",
    "Backspace": "hotkey.key.backspace", "Enter": "hotkey.key.enter", "KeypadEnter": "hotkey.key.keypad_enter",
    "Escape": "hotkey.key.escape", "Space": "hotkey.key.space", "Home": "hotkey.key.home",
    "End": "hotkey.key.end", "Insert": "hotkey.key.insert", "Tab": "hotkey.key.tab",
    "UpArrow": "hotkey.key.up", "DownArrow": "hotkey.key.down", "LeftArrow": "hotkey.key.left",
    "RightArrow": "hotkey.key.right",
}
KEY_GLYPH = {
    "Apostrophe": "'", "Comma": ",", "Minus": "-", "Period": ".", "Slash": "/", "Semicolon": ";",
    "Equal": "=", "LeftBracket": "[", "Backslash": "\\", "RightBracket": "]", "GraveAccent": "`",
}


def _strip_comments(text: str) -> str:
    return re.sub(r"//[^\n]*", "", text)


def _rows(body: str) -> list[str]:
    """The top-level `{...}` rows of a braced table."""
    rows, depth, start = [], 0, 0
    for at, ch in enumerate(body):
        if ch == "{":
            if depth == 0:
                start = at + 1
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                rows.append(" ".join(body[start:at].split()))
    return rows


def _bindings(text: str) -> list[dict]:
    out = []
    for chord, character in re.findall(r"K\(([^)]*)\)|C\('(.)'\)", text):
        if character:
            out.append({"mods": [], "key": None, "char": character})
            continue
        parts = [p.strip() for p in chord.split("|")]
        keys = [p[len("ImGuiKey_"):] for p in parts if p.startswith("ImGuiKey_")]
        mods = [p for p in parts if not p.startswith("ImGuiKey_")]
        if len(keys) != 1 or any(m not in ("kCtrl", "kShift", "kControl") for m in mods):
            raise GuideError(f"hotkeys.cpp: a binding this parser does not read: K({chord})")
        out.append({"mods": mods, "key": keys[0], "char": None})
    return out


def load_hotkeys() -> dict[str, dict]:
    """`kCommands`, parsed out of hotkeys.cpp.

    Out of the source rather than out of the program because the Mac's own
    defaults are compiled on a Mac alone, and a guide built on Windows names
    both. Strict: a row it cannot read stops the build, and the row count is
    held against the `Hotkey` enum as the file's own static_assert holds it.
    """
    header = _strip_comments((HOTKEYS / "hotkeys.h").read_text(encoding="utf-8"))
    source = _strip_comments((HOTKEYS / "hotkeys.cpp").read_text(encoding="utf-8"))
    names = _strip_comments(HOTKEY_ENUM.read_text(encoding="utf-8"))

    enum = re.search(r"enum class Hotkey : u16 \{(.*?)\};", names, re.S)
    table = re.search(r"constexpr Command kCommands\[\] = \{(.*?)\n\};", source, re.S)
    scopes = re.search(r"enum Scope : u16 \{(.*?)\};", header, re.S)
    if not (enum and table and scopes):
        raise GuideError("edit/hotkey.h / hotkeys.h / hotkeys.cpp no longer have the Hotkey enum, Scope or kCommands where they were")
    ids = [n for n in re.findall(r"(\w+)\s*,", enum.group(1)) if n != "Count"]

    bits: dict[str, int] = {}
    for name, value in re.findall(r"(k\w+)\s*=\s*([^,]+),", scopes.group(1)):
        value = value.strip()
        shift = re.fullmatch(r"1u << (\d+)", value)
        bits[name] = 1 << int(shift.group(1)) if shift else int(value.rstrip("u"), 16)
    for name, value in re.findall(r"constexpr u16 (k\w+) = ([^;]+);", source):
        bits[name] = 0
        for part in value.split("|"):
            bits[name] |= bits[part.strip()]

    row = re.compile(r'H::(\w+), "(\w+)", G::(\w+), ([^{]+?), \{(.*?)\}(?:, ([^,]+?))?(?:, (true|false))?')
    commands: dict[str, dict] = {}
    rows = _rows(table.group(1))
    for at, text in enumerate(rows):
        m = row.fullmatch(text)
        if not m:
            raise GuideError(f"hotkeys.cpp: a kCommands row this parser does not read: {{{text}}}")
        ident, name, group, scope, keys, _loose, held = m.groups()
        if at >= len(ids) or ids[at] != ident:
            raise GuideError(f"hotkeys.cpp: row {at} is {ident}, the enum says {ids[at] if at < len(ids) else 'nothing'}")
        mask = 0
        for part in scope.split("|"):
            mask |= bits[part.strip()]
        commands[name] = {"id": ident, "group": group, "scope": mask, "keys": _bindings(keys),
                          "held": held == "true", "mac": None}
    if len(rows) != len(ids):
        raise GuideError(f"hotkeys.cpp: {len(rows)} commands for {len(ids)} Hotkey values")

    mac = re.search(r"constexpr MacDefaults kMacDefaults\[\] = \{(.*?)\n\};", source, re.S)
    by_id = {c["id"]: c for c in commands.values()}
    for text in _rows(mac.group(1)) if mac else []:
        m = re.fullmatch(r"H::(\w+), \{(.*)\}", text)
        if not m or m.group(1) not in by_id:
            raise GuideError(f"hotkeys.cpp: a kMacDefaults row this parser does not read: {{{text}}}")
        by_id[m.group(1)]["mac"] = _bindings(m.group(2))
    return commands


def load_workspaces() -> list[str]:
    """`WorkspaceKey`'s names. Help > Guide opens `<key>.html` from a workspace (ui/help_guide.cpp)."""
    text = (ROOT / "tools" / "editor" / "documents" / "workspace.h").read_text(encoding="utf-8")
    table = re.search(r"kKeys\[kWorkspaceCount\]\s*=\s*\{(.*?)\};", text, re.S)
    keys = re.findall(r'"(\w+)"', table.group(1)) if table else []
    if not keys:
        raise GuideError("documents/workspace.h: WorkspaceKey's table is not where guide.py reads it")
    return keys


def binding_parts(binding: dict, catalog: dict[str, str]) -> list[str]:
    """One binding as the words `hotkeys::Label` joins with `+`."""
    if binding["char"]:
        return [binding["char"]]
    parts = []
    if "kControl" in binding["mods"]:
        parts.append("Control")  # the Mac's own third modifier
    if "kCtrl" in binding["mods"]:
        parts.append(catalog["hotkey.mod.ctrl"])
    if "kShift" in binding["mods"]:
        parts.append(catalog["hotkey.mod.shift"])
    key = binding["key"]
    parts.append(catalog[KEY_CATALOG[key]] if key in KEY_CATALOG else KEY_GLYPH.get(key, key))
    return parts


# ---------------------------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------------------------


class Sources:
    def __init__(self) -> None:
        config = json.loads((GUIDE / "guide.json").read_text(encoding="utf-8"))
        self.languages: list[str] = config["languages"]
        # Every page in reading order, a section's parts after it; `parent` says whose part one is.
        self.chapters: list[str] = []
        self.parent: dict[str, str] = {}
        self.stays: set[str] = set()  # sections whose parts the rail always lists (`"open": true`)
        for entry in config["chapters"]:
            section, parts = (entry, []) if isinstance(entry, str) else (entry["id"], entry["parts"])
            if not isinstance(entry, str) and entry.get("open"):
                self.stays.add(section)
            self.chapters.append(section)
            for part in parts:
                self.chapters.append(part)
                self.parent[part] = section
        if repeated := sorted({c for c in self.chapters if self.chapters.count(c) > 1}):
            raise GuideError(f"guide.json names {repeated} twice")
        if self.chapters[:1] != ["index"]:
            raise GuideError("guide.json: the first chapter is `index`, the page Help > Guide falls back to")
        self.shell = (GUIDE / "shell.html").read_text(encoding="utf-8")
        self.css = (GUIDE / "guide.css").read_text(encoding="utf-8")
        self.pages = {c: (GUIDE / "pages" / f"{c}.html").read_text(encoding="utf-8") for c in self.chapters}
        self.shots: dict[str, dict] = json.loads((GUIDE / "shots.json").read_text(encoding="utf-8"))
        clips = GUIDE / "clips.json"
        self.clips: dict[str, dict] = ({k: v for k, v in json.loads(clips.read_text(encoding="utf-8")).items()
                                        if not k.startswith("_")} if clips.exists() else {})
        if both := sorted(set(self.shots) & self.clip_pictures()):
            raise GuideError(f"shots.json and clips.json both make {both[:6]}")
        self.hotkeys = load_hotkeys()
        self.catalogs = {code: load_catalog(code) for code in self.languages}
        self.strings = {code: self._strings(code) for code in self.languages}
        self._parity()

    def _strings(self, code: str) -> dict[str, dict[str, str]]:
        tables = {}
        for part in ["_shell", *self.chapters]:
            path = GUIDE / "strings" / code / f"{part}.json"
            if not path.exists():
                raise GuideError(f"missing strings file {path.relative_to(ROOT)}")
            tables[part] = {k: v for k, v in json.loads(path.read_text(encoding="utf-8")).items()
                            if not k.startswith("_")}
        return tables

    def _parity(self) -> None:
        """English says which keys exist; every other language has exactly those."""
        for code in self.languages:
            for part, table in self.strings[code].items():
                want, have = set(self.strings["en"][part]), set(table)
                if missing := sorted(want - have):
                    raise GuideError(f"strings/{code}/{part}.json is missing {missing[:6]}")
                if extra := sorted(have - want):
                    raise GuideError(f"strings/{code}/{part}.json has keys English does not: {extra[:6]}")
                if empty := sorted(k for k in have if not table[k].strip()):
                    raise GuideError(f"strings/{code}/{part}.json leaves {empty[:6]} empty")

    def clip_pictures(self) -> set[str]:
        """Every picture `clips` writes: an entry's still, and its animation when it has a length."""
        names = set(self.clips)
        names.update(f"{name}-play" for name, clip in self.clips.items() if "at" not in clip and _moving(clip))
        return names

    def used_images(self) -> list[str]:
        names: set[str] = set()
        for text in self.pages.values():
            names.update(IMG_TOKEN.findall(text))
        return sorted(names)

    def used_ui_keys(self) -> set[str]:
        found: set[str] = set()
        texts = [self.shell, *self.pages.values()]
        for tables in self.strings["en"].values():
            texts.extend(tables.values())
        for text in texts:
            found.update(key for _, key in UI_TOKEN.findall(text))
        return found


# ---------------------------------------------------------------------------------------------
# Rendering
# ---------------------------------------------------------------------------------------------


class Renderer:
    """One language's tokens."""

    def __init__(self, sources: Sources, code: str) -> None:
        self.s = sources
        self.code = code
        self.catalog = sources.catalogs[code]

    def ui_text(self, key: str) -> str:
        if key not in self.catalog:
            raise GuideError(f"{{{{UI:{key}}}}}: no such key in {self.code}.ini")
        value = self.catalog[key]
        if re.search(r"%[-+ #0-9.]*[a-zA-Z]", value):
            raise GuideError(f"{{{{UI:{key}}}}} is a format string ({value!r}); write the sentence in the strings")
        # A tooltip that ends on its command's token ends on its key; a page's table has a column for it.
        value = re.sub(r"\s*\{(\w+)\}$", lambda m: "" if m.group(1) in self.s.hotkeys else m.group(0), value)
        # A hint names its keys as {command} tokens (hotkeys::Expand).
        value = re.sub(r"\{(\w+)\}", lambda m: self.key_text(m.group(1)) if m.group(1) in self.s.hotkeys else m.group(0),
                       value)
        value = re.sub(r"(\.\.\.|…)$", "", value).rstrip(":：").strip()
        return " ".join(value.split())

    def keys(self, name: str) -> list[list[str]]:
        if name not in self.s.hotkeys:
            raise GuideError(f"{{{{KEY:{name}}}}}: hotkeys.cpp has no such command")
        bindings = self.s.hotkeys[name]["keys"]
        if not bindings:
            raise GuideError(f"{{{{KEY:{name}}}}}: the command has no default key")
        return [binding_parts(b, self.catalog) for b in bindings]

    def key_text(self, name: str) -> str:
        return ", ".join("+".join(parts) for parts in self.keys(name))

    def key_html(self, name: str, first: bool = False) -> str:
        return ", ".join("+".join(f"<kbd>{html.escape(p)}</kbd>" for p in parts)
                         for parts in self.keys(name)[:1 if first else None])

    def text(self, template: str, part: str) -> str:
        """@p template with every token but the pictures' filled in."""
        tables = self.s.strings[self.code]

        def prose(m: re.Match[str]) -> str:
            key = m.group(1)
            for table in (tables[part], tables["_shell"]):
                if key in table:
                    return table[key]
            raise GuideError(f"{part}: {{{{T:{key}}}}} is in no strings file")

        out = T_TOKEN.sub(prose, template)
        out = UI_TOKEN.sub(lambda m: (f'<span class="ui">{html.escape(self.ui_text(m.group(2)))}</span>'
                                      if m.group(1) == "UI" else html.escape(self.ui_text(m.group(2)))), out)
        out = KEY_TOKEN.sub(lambda m: html.escape(self.key_text(m.group(2))) if m.group(1) == "KEYT"
                            else self.key_html(m.group(2), first=m.group(1) == "KEY1"), out)
        return out

    def title(self, chapter: str) -> str:
        return re.sub(r"<[^>]+>", "", self.s.strings[self.code][chapter]["title"])

    def nav_title(self, chapter: str) -> str:
        """What the rail calls a chapter: its `nav` string, where its title says more than the rail needs."""
        table = self.s.strings[self.code][chapter]
        return re.sub(r"<[^>]+>", "", table.get("nav") or table["title"])

    def sections(self, chapter: str) -> list[tuple[str, str]]:
        """A chapter's `<h2 id>`s and their words, for the rail."""
        body = self.text(self.s.pages[chapter], chapter)
        return [(ident, re.sub(r"<[^>]+>", "", inner).strip())
                for ident, inner in re.findall(r'<h2 id="([\w\-]+)">(.*?)</h2>', body, re.S)]


def image_sizes() -> dict[str, tuple[int, int]]:
    """Each shipped picture's size, read from its WebP header: no Pillow needed."""
    sizes = {}
    for path in IMG.glob("*.webp") if IMG.exists() else []:
        data = path.read_bytes()[:32]
        if data[12:16] == b"VP8 ":
            sizes[path.stem] = (int.from_bytes(data[26:28], "little") & 0x3FFF,
                                int.from_bytes(data[28:30], "little") & 0x3FFF)
        elif data[12:16] == b"VP8L":
            n = int.from_bytes(data[21:25], "little")
            sizes[path.stem] = ((n & 0x3FFF) + 1, ((n >> 14) & 0x3FFF) + 1)
        elif data[12:16] == b"VP8X":
            sizes[path.stem] = (int.from_bytes(data[24:27], "little") + 1, int.from_bytes(data[27:30], "little") + 1)
    return sizes


def place_images(body: str, base: str, sizes: dict[str, tuple[int, int]]) -> str:
    def tag(m: re.Match[str]) -> str:
        name = m.group(1)
        size = f' width="{sizes[name][0]}" height="{sizes[name][1]}"' if name in sizes else ""
        return f'<img src="{base}{name}.webp"{size} loading="lazy"'

    return IMG_TOKEN.sub(lambda m: f"{base}{m.group(1)}.webp", IMG_TAG.sub(tag, body))


TUTORIAL_MARK = "\u25b8"

# A clip is a still linked to its animation (`figure.clip`). A click puts the animation in
# the still's place and a second click puts the still back; with no script the link opens it.
CLIP_SCRIPT = """<script>
document.addEventListener('click', function (event) {
  var link = event.target.closest ? event.target.closest('figure.clip a') : null;
  var picture = link ? link.querySelector('img') : null;
  if (!picture) { return; }
  event.preventDefault();
  if (link.classList.toggle('playing')) {
    picture.setAttribute('data-still', picture.getAttribute('src'));
    picture.setAttribute('src', link.getAttribute('href'));
  } else {
    picture.setAttribute('src', picture.getAttribute('data-still'));
  }
});
</script>"""


# Help > Guide opens a page with `?theme=dark` or `?theme=light`, the interface's own
# (ui/help_guide.cpp). The page wears it, over whatever the system prefers, and hands it on to
# every page it links to. In the head, so the first paint is already the right one.
THEME_SCRIPT = r"""<script>
(function () {
  var theme = /[?&]theme=(dark|light)(&|$)/.exec(location.search);
  if (!theme) { return; }
  document.documentElement.setAttribute('data-theme', theme[1]);
  document.addEventListener('DOMContentLoaded', function () {
    [].forEach.call(document.querySelectorAll('a[href]'), function (link) {
      var page = /^([\w\-]+\.html)(#.*)?$/.exec(link.getAttribute('href'));
      if (page) { link.setAttribute('href', page[1] + '?theme=' + theme[1] + (page[2] || '')); }
    });
  });
})();
</script>"""

# The rail: a section's fold button lists and hides its parts, and the row of the page being
# read is scrolled to where it can be seen.
RAIL_SCRIPT = """<script>
(function () {
  document.addEventListener('click', function (event) {
    var fold = event.target.closest ? event.target.closest('button.fold') : null;
    if (!fold) { return; }
    var open = fold.closest('.nav-group').classList.toggle('open');
    fold.setAttribute('aria-expanded', open ? 'true' : 'false');
  });
  var rail = document.querySelector('.rail');
  var row = document.querySelector('.nav-ch.current');
  if (rail && row && rail.scrollHeight > rail.clientHeight) {
    var top = row.getBoundingClientRect().top - rail.getBoundingClientRect().top;
    if (top < 0 || top > rail.clientHeight - 80) { rail.scrollTop += top - rail.clientHeight / 3; }
  }
})();
</script>"""


def nav(r: Renderer, current: str | None, web: bool) -> str:
    """The rail: every chapter, a section's parts under it, and the headings of the page being read."""
    parent = r.s.parent
    out = []
    number = 0
    group = None  # the section whose parts are being listed
    for chapter in r.s.chapters:
        part = chapter in parent
        if group and not part:
            out.append("</div>")
            group = None
        folds = False  # whether this row is a section with a fold button
        if not part and chapter in parent.values():
            group = chapter
            # A section's parts are listed while it or one of them is being read, while its
            # fold button says so, and always for a section guide.json keeps open.
            stays = chapter in r.s.stays
            is_open = stays or chapter in (current, parent.get(current or ""))
            folds = not stays
            out.append(f'<div class="nav-group{" stay" if stays else ""}{" open" if is_open else ""}">')
        here = " current" if chapter == current else ""
        href = f"#{chapter}" if web else f"{chapter}.html"
        # The tutorials are not numbered chapters: their section carries a mark instead. A part
        # carries none, and stands under its section's number or mark.
        mark = "" if part else TUTORIAL_MARK if chapter.startswith("tutorial") else str(number)
        number += mark.isdigit()
        out.append(f'<div class="nav-ch{" part" if part else ""}{" folds" if folds else ""}{here}" data-ch="{chapter}">')
        out.append(f'<a class="ch" href="{href}"><span class="n">{mark}</span>{html.escape(r.nav_title(chapter))}</a>')
        if folds:
            label = html.escape(re.sub(r"<[^>]+>", "", r.s.strings[r.code]["_shell"]["shell.fold"]), quote=True)
            out.append(f'<button class="fold" type="button" aria-label="{label}" '
                       f'aria-expanded="{"true" if is_open else "false"}"></button>')
        for ident, words in r.sections(chapter):
            target = f"#{chapter}-{ident}" if web else f"{chapter}.html#{ident}"
            out.append(f'<a class="sec" href="{target}">{html.escape(words)}</a>')
        out.append("</div>")
    if group:
        out.append("</div>")
    return "\n".join(out)


def leftovers(text: str, where: str) -> None:
    if rest := sorted(set(ANY_TOKEN.findall(text))):
        raise GuideError(f"{where}: tokens nothing fills: {rest[:6]}")


def page(r: Renderer, chapter: str, sizes: dict[str, tuple[int, int]]) -> str:
    """One chapter as a whole file, for the copy staged beside the viewer."""
    shell = r.text(r.s.shell, "_shell")
    body = place_images(r.text(r.s.pages[chapter], chapter), "../img/", sizes)
    shell = shell.replace("{{NAV}}", nav(r, chapter, web=False)).replace("{{HOME}}", f"{r.s.chapters[0]}.html")
    shell = shell.replace("{{CONTENT}}", f'<article class="chapter" id="{chapter}">\n{body}\n</article>')
    leftovers(shell, f"{r.code}/{chapter}")
    title = f"{r.title(chapter)} - {re.sub(r'<[^>]+>', '', r.s.strings[r.code]['_shell']['shell.name'])}"
    return ("<!doctype html>\n"
            f'<html lang="{HTML_LANG.get(r.code, r.code)}">\n<head>\n<meta charset="utf-8">\n'
            '<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            f"<title>{html.escape(title)}</title>\n"
            '<link rel="stylesheet" href="../guide.css">\n' + THEME_SCRIPT + "\n</head>\n<body>\n" + shell + "\n"
            + RAIL_SCRIPT + "\n" + (CLIP_SCRIPT + "\n" if 'class="clip"' in body else "") + "</body>\n</html>\n")


# The one-page edition keeps every chapter in the file and shows one at a time, because a
# published page is handed its anchor and nothing else: no path, no query.
WEB_SCRIPT = """<script>
(function () {
  var chapters = [].slice.call(document.querySelectorAll('article.chapter'));
  function show() {
    var id = (location.hash || '').slice(1);
    var el = id ? document.getElementById(id) : null;
    var chapter = el ? el.closest('article.chapter') : null;
    if (!chapter) { chapter = chapters[0]; el = null; }
    chapters.forEach(function (c) { c.hidden = c !== chapter; });
    [].forEach.call(document.querySelectorAll('.nav-ch'), function (n) {
      n.classList.toggle('current', n.getAttribute('data-ch') === chapter.id);
    });
    [].forEach.call(document.querySelectorAll('.nav-group'), function (g) {
      var open = g.classList.toggle('open', g.classList.contains('stay') || !!g.querySelector('.nav-ch.current'));
      var fold = g.querySelector('button.fold');
      if (fold) { fold.setAttribute('aria-expanded', open ? 'true' : 'false'); }
    });
    if (el && el !== chapter) { el.scrollIntoView(); } else { window.scrollTo(0, 0); }
  }
  window.addEventListener('hashchange', show);
  show();
})();
</script>"""


def web_page(r: Renderer, sizes: dict[str, tuple[int, int]]) -> str:
    """Every chapter in one file: a fragment, as a published page is written."""
    articles = []
    for at, chapter in enumerate(r.s.chapters):
        body = place_images(r.text(r.s.pages[chapter], chapter), "img/", sizes)
        # Ids and links are a page's own; in one file they are the chapter's.
        body = re.sub(r'(<h[23]) id="([\w\-]+)"', rf'\1 id="{chapter}-\2"', body)
        body = re.sub(r'href="#([\w\-]+)"', rf'href="#{chapter}-\1"', body)
        body = re.sub(r'href="([\w\-]+)\.html#([\w\-]+)"', r'href="#\1-\2"', body)
        body = re.sub(r'href="([\w\-]+)\.html"', r'href="#\1"', body)
        hidden = "" if at == 0 else " hidden"
        articles.append(f'<article class="chapter" id="{chapter}"{hidden}>\n{body}\n</article>')
    shell = r.text(r.s.shell, "_shell")
    shell = shell.replace("{{NAV}}", nav(r, r.s.chapters[0], web=True)).replace("{{HOME}}", f"#{r.s.chapters[0]}")
    shell = shell.replace("{{CONTENT}}", "\n".join(articles))
    leftovers(shell, "the one-page edition")
    name = re.sub(r"<[^>]+>", "", r.s.strings[r.code]["_shell"]["shell.name"])
    # The interface's own face, where there is a network to fetch it over.
    fonts = ('<link rel="stylesheet" href="https://fonts.googleapis.com/css2?'
             'family=Noto+Sans:wght@400;500;600&display=swap">')
    return (f"<title>{html.escape(name)}</title>\n{fonts}\n<style>\n{r.s.css}</style>\n{shell}\n"
            f"{WEB_SCRIPT}\n{RAIL_SCRIPT}\n{CLIP_SCRIPT}\n")


# ---------------------------------------------------------------------------------------------
# Markdown: the page rendered down, for whoever reads the repository
# ---------------------------------------------------------------------------------------------


def _inline(el: ET.Element, link) -> str:
    out = [el.text or ""]
    for child in el:
        inner = _inline(child, link)
        tag, cls = child.tag, child.get("class", "")
        if tag == "kbd":
            out.append(f"<kbd>{inner}</kbd>")
        elif tag == "code":
            out.append(f"`{inner}`")
        elif tag in ("strong", "b"):
            out.append(f"**{inner}**" if inner.strip() else inner)
        elif tag == "em" or (tag == "span" and cls == "ui"):
            out.append(f"*{inner}*" if inner.strip() else inner)
        elif tag == "a":
            out.append(f"[{inner}]({link(child.get('href', ''))})")
        elif tag == "br":
            out.append(" ")
        else:
            out.append(inner)
        out.append(child.tail or "")
    return re.sub(r"\s+", " ", "".join(out)).strip()


def markdown(body: str, title: str, image_base: str, link) -> str:
    """A chapter's markup as CommonMark with tables. Strict: an element it has
    no rule for stops the build, so a new one is given a rule on purpose."""
    out = [f"<!-- Generated by scripts/guide.py from guide/. Do not edit: edit the sources. -->", f"# {title}"]

    def cell(el: ET.Element) -> str:
        return _inline(el, link).replace("|", "\\|")

    def walk(el: ET.Element) -> None:
        tag, cls = el.tag, el.get("class", "")
        if tag in ("div", "section") and cls in ("", "tw", "cols", "pair"):
            for child in el:
                walk(child)
        elif cls == "cards":
            # A page to choose from: each card is a link round a picture and its lines.
            for card in el.findall("a"):
                img = card.find("img")
                lines = [_inline(span, link) for span in card.findall("span")]
                out.append(f"### [{lines[0]}]({link(card.get('href', ''))})")
                if img is not None:
                    alt = re.sub(r"\s+", " ", img.get("alt", "")).strip()
                    out.append(f"![{alt}]({image_base}{Path(img.get('src', '')).name})")
                out.extend(lines[1:])
        elif cls in ("note", "note warn"):
            paras = [_inline(p, link) for p in el.findall("p")] or [_inline(el, link)]
            out.append("\n>\n".join("> " + p for p in paras))
        elif tag == "h1":
            pass  # the title, already written
        elif tag in ("h2", "h3"):
            anchor = f'<a id="{el.get("id")}"></a>\n' if el.get("id") else ""
            out.append(f"{anchor}{'#' * int(tag[1])} {_inline(el, link)}")
        elif tag == "p":
            out.append(_inline(el, link))
        elif tag in ("ul", "ol"):
            mark = (lambda i: f"{i}.") if tag == "ol" else (lambda i: "-")
            first = int(el.get("start", "1"))  # a list that goes on after a picture
            out.append("\n".join(f"{mark(i)} {_inline(li, link)}" for i, li in enumerate(el.findall("li"), first)))
        elif tag == "table":
            head = el.find("thead/tr")
            rows = [[cell(td) for td in tr] for tr in el.findall("tbody/tr")]
            cols = [cell(th) for th in head] if head is not None else [""] * (len(rows[0]) if rows else 0)
            out.append("\n".join(["| " + " | ".join(cols) + " |", "|" + "---|" * len(cols)]
                                 + ["| " + " | ".join(r) + " |" for r in rows]))
        elif tag == "figure":
            caption = el.find("figcaption")
            img = el.find("img")
            plays = el.find("a")
            if img is None and plays is not None:
                img = plays.find("img")  # a clip: the still, linked to its animation
            if img is not None:
                alt = re.sub(r"\s+", " ", img.get("alt", "")).strip()
                picture = f"![{alt}]({image_base}{Path(img.get('src', '')).name})"
                if plays is not None and plays.find("img") is not None:
                    picture = f"[{picture}]({image_base}{Path(plays.get('href', '')).name})"
                out.append(picture)
            # A drawing does not survive the trip; the table after it says the same.
            if caption is not None and img is not None:
                out.append(_inline(caption, link))
        else:
            raise GuideError(f"the markdown has no rule for <{tag} class='{cls}'>")

    tree = ET.fromstring("<div>" + re.sub(r"<(img|br)\b([^>]*?)/?>", r"<\1\2/>", body) + "</div>")
    for child in tree:
        walk(child)
    return "\n\n".join(x for x in out if x.strip()) + "\n"


def markdown_outputs(r: Renderer) -> dict[Path, str]:
    """English, for GitHub: the first chapter is GUIDE.md, the rest sit in guide/markdown."""
    first = r.s.chapters[0]
    out = {}
    for chapter in r.s.chapters:
        root = chapter == first

        def link(href: str, root: bool = root) -> str:
            m = re.fullmatch(r"([\w\-]+)\.html(#[\w\-]+)?", href)
            if not m:
                return href
            if m.group(1) == first:
                target = "GUIDE.md" if root else "../../GUIDE.md"
            else:
                target = f"guide/markdown/{m.group(1)}.md" if root else f"{m.group(1)}.md"
            return target + (m.group(2) or "")

        body = place_images(r.text(r.s.pages[chapter], chapter), "", {})
        text = markdown(body, r.title(chapter), "resources/guide/img/" if root else "../../resources/guide/img/", link)
        out[ROOT / "GUIDE.md" if root else MARKDOWN / f"{chapter}.md"] = text
    return out


# ---------------------------------------------------------------------------------------------
# build, check
# ---------------------------------------------------------------------------------------------


def text_outputs(sources: Sources) -> dict[Path, str]:
    sizes = image_sizes()
    outputs: dict[Path, str] = {OUT / "guide.css": sources.css}
    for code in sources.languages:
        r = Renderer(sources, code)
        for chapter in sources.chapters:
            outputs[OUT / code / f"{chapter}.html"] = page(r, chapter, sizes)
        if code == "en":
            outputs.update(markdown_outputs(r))
    return outputs


def cmd_build(sources: Sources) -> int:
    outputs = text_outputs(sources)
    for path, text in outputs.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
    missing = [n for n in sources.used_images() if not (IMG / f"{n}.webp").exists()]
    print(f"wrote {len(outputs)} files: {len(sources.chapters)} chapter(s) in {len(sources.languages)} language(s)")
    if missing:
        print(f"{len(missing)} picture(s) not taken yet (guide.py shots): {', '.join(missing)}")
    return 0


def cmd_check(sources: Sources) -> int:
    bad = 0
    for path, text in text_outputs(sources).items():
        if not path.exists() or path.read_text(encoding="utf-8") != text:
            print(f"stale: {path.relative_to(ROOT)}")
            bad += 1
    want = set(sources.used_images())
    have = {p.stem for p in IMG.glob("*.webp")} if IMG.exists() else set()
    for name in sorted(want - have):
        print(f"no picture: resources/guide/img/{name}.webp")
    for name in sorted(have - want):
        print(f"a picture no page uses: resources/guide/img/{name}.webp")
    made = set(sources.shots) | sources.clip_pictures()
    for name in sorted(want - made):
        print(f"neither guide/shots.json nor guide/clips.json says how {name} is made")
    bad += len(want ^ have) + len(want - made)
    if bad:
        print("the guide differs from its sources: run `python scripts/guide.py build` "
              "(and `shots` or `clips` for a picture)")
        return 1
    print("the guide is current")
    return 0


def cmd_web(sources: Sources, target: Path) -> int:
    sizes = image_sizes()
    target.mkdir(parents=True, exist_ok=True)
    (target / "index.html").write_text(web_page(Renderer(sources, "en"), sizes), encoding="utf-8", newline="\n")
    (target / "img").mkdir(exist_ok=True)
    names = sources.used_images()
    for name in names:
        (target / "img" / f"{name}.webp").write_bytes((IMG / f"{name}.webp").read_bytes())
    print(f"wrote {target / 'index.html'} and {len(names)} picture(s)")
    return 0


def cmd_coverage(sources: Sources, prefix: str | None) -> int:
    """Every control the interface explains (a label with a `.tip`) that no page names."""
    catalog = sources.catalogs["en"]
    explained = {k for k in catalog if f"{k}.tip" in catalog}
    used = sources.used_ui_keys()
    named = {k for k in explained if k in used or f"{k}.tip" in used}
    skip_file = GUIDE / "skip.txt"
    skipped = {line.split()[0] for line in skip_file.read_text(encoding="utf-8").splitlines()
               if line.strip() and not line.startswith("#")} if skip_file.exists() else set()
    left = sorted(explained - named - skipped)
    print(f"{len(named)} of {len(explained)} explained controls are named in the guide"
          + (f", {len(skipped & explained)} left out on purpose" if skipped else ""))
    by_family: dict[str, int] = {}
    for key in left:
        by_family[key.split(".")[0]] = by_family.get(key.split(".")[0], 0) + 1
    for family, count in sorted(by_family.items(), key=lambda kv: -kv[1]):
        print(f"  {count:4d}  {family}")
    if unwritten := [w for w in load_workspaces() if w not in sources.chapters]:
        print(f"workspaces Help > Guide has no chapter for yet (a chapter named by the key): {', '.join(unwritten)}")
    if prefix:
        for key in left:
            if key.startswith(prefix):
                print(f"{key} = {catalog[key]}")
    return 0


# ---------------------------------------------------------------------------------------------
# shots
# ---------------------------------------------------------------------------------------------


def _find(windows: list[dict], name: str) -> dict:
    """A window by its ImGui name, or by its `###id`, which every language shares."""
    for w in windows:
        if w["name"] == name or (name.startswith("###") and w["name"].endswith(name)):
            return w
    raise GuideError(f"the shot drew no window {name!r}; it drew {[w['name'] for w in windows]}")


def _box(spec: dict, rects: dict) -> tuple[float, float, float, float]:
    """A crop or a callout's ground, as (x0, y0, x1, y1) in the capture."""
    windows = rects["windows"]

    def around(boxes: list) -> tuple[float, float, float, float]:
        return (min(b[0] for b in boxes), min(b[1] for b in boxes),
                max(b[0] + b[2] for b in boxes), max(b[1] + b[3] for b in boxes))

    if "box" in spec:
        x0, y0, x1, y1 = around([spec["box"]])
    elif "window" in spec:
        x0, y0, x1, y1 = around([_find(windows, spec["window"])["rect"]])
    elif spec.get("view"):
        x0, y0, x1, y1 = around([rects["view"]])
    elif spec.get("popups"):
        boxes = [w["rect"] for w in windows if w["popup"] or w["menu"]]
        if not boxes:
            raise GuideError("the shot has no popup open")
        x0, y0, x1, y1 = around(boxes)
    elif spec.get("tooltip"):
        x0, y0, x1, y1 = around([w["rect"] for w in windows if w["tooltip"]][-1:])
    elif "union" in spec:
        parts = [_box(part, rects) for part in spec["union"]]
        x0, y0 = min(p[0] for p in parts), min(p[1] for p in parts)
        x1, y1 = max(p[2] for p in parts), max(p[3] for p in parts)
    else:
        raise GuideError(f"a crop names nothing: {spec}")
    pad = spec.get("pad", 0)
    left, top, right, bottom = pad if isinstance(pad, list) else [pad] * 4
    return (x0 - left, y0 - top, x1 + right, y1 + bottom)


def _capture(name: str, shot: dict, exe: Path, roots: dict[str, str], work: Path) -> None:
    def path(text: str) -> str:
        for root, where in roots.items():
            text = text.replace(f"${root}", where)
        if "$" in text:
            raise GuideError(f"{name}: {text} names a root this machine was not given (--root NAME=path)")
        return text

    if "turn" in shot:
        return _frame(name, shot, path(shot["model"]), exe, work)
    png, rects = work / f"{name}.png", work / f"{name}.json"
    argv = [str(exe), *(path(m) for m in ([shot["model"]] if "model" in shot else []) + shot.get("models", [])),
            "--ui-shot", str(png), "--ui-shot-rects", str(rects), "--ui-shot-panel", shot["panel"],
            "--ui-shot-width", str(shot.get("width", 1600)), "--ui-shot-height", str(shot.get("height", 900))]
    if shot.get("scene"):
        argv.append("--ui-shot-scene")
    for flag in ("pointer", "drag"):
        if flag in shot:
            argv += [f"--ui-shot-{flag}", *(str(v) for v in shot[flag])]
    if shot.get("drop"):
        argv.append("--ui-shot-drop")
    for flag in ("key", "hold", "button", "interface", "theme", "hand"):
        if flag in shot:
            argv += [f"--ui-shot-{flag}", str(shot[flag])]
    argv += shot.get("args", [])
    for stale in (png, rects):
        stale.unlink(missing_ok=True)
    run = subprocess.run(argv, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300,
                         env={**os.environ, **{k: path(v) for k, v in shot.get("env", {}).items()}})
    if f"[uishot] {shot['panel']}:" not in run.stdout or not png.exists() or not rects.exists():
        tail = (run.stderr or run.stdout).strip().splitlines()[-3:]
        raise GuideError(f"{name}: the viewer took no picture of {shot['panel']}: {' | '.join(tail)}")


def _frame(name: str, shot: dict, model: str, exe: Path, work: Path) -> None:
    """One frame of a model alone: `turn` is the camera's yaw, pitch and distance, `after` the
    milliseconds it plays first, `outfit` what the wardrobe puts on it."""
    yaw, pitch, distance = (str(v) for v in shot["turn"])
    folder, png = work / f"{name}.frames", work / f"{name}.png"
    folder.mkdir(parents=True, exist_ok=True)
    for stale in [png, *folder.glob("*.png")]:
        stale.unlink(missing_ok=True)
    argv = [str(exe), model, "--export-anim", "0", "30", str(folder), "--export-duration", "34",
            "--export-orbit", "0", "--export-orbit-start", yaw, "--export-orbit-pitch", pitch,
            "--export-orbit-dist", distance, "--res", *(str(v) for v in FRAME)]
    if shot.get("after"):
        argv += ["--export-preroll", str(shot["after"])]
    if "outfit" in shot:
        argv += ["--outfit", shot["outfit"]]
    run = subprocess.run(argv, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
    frames = sorted(folder.glob("*.png"))
    if run.returncode or not frames:
        tail = (run.stderr or run.stdout).strip().splitlines()[-3:]
        raise GuideError(f"{name}: the viewer drew no frame of {model}: {' | '.join(tail)}")
    frames[-1].replace(png)


def cmd_shots(sources: Sources, names: list[str], exe: Path, roots: dict[str, str], work: Path) -> int:
    from PIL import Image, ImageDraw, ImageFont  # only here: build and check run without Pillow

    if not exe.exists():
        raise GuideError(f"no viewer at {exe} (--exe)")
    work.mkdir(parents=True, exist_ok=True)
    IMG.mkdir(parents=True, exist_ok=True)
    shots = sources.shots
    used = set(sources.used_images())
    wanted = set(names) if names else used & set(shots)
    if unknown := sorted(wanted - set(shots)):
        raise GuideError(f"guide/shots.json has no {unknown}")

    def capture_of(name: str) -> str:
        return capture_of(shots[name]["from"]) if "from" in shots[name] else name

    # Always retaken: a cut-out of an old capture is an old picture.
    for name in sorted({capture_of(n) for n in wanted}):
        print(f"  shot  {name}  ({shots[name].get('panel') or shots[name]['model']})")
        _capture(name, shots[name], exe, roots, work)

    font = ImageFont.load_default(size=17)
    for name in sorted(wanted):
        shot = shots[name]
        source = capture_of(name)
        rects = {} if "turn" in shots[source] else json.loads((work / f"{source}.json").read_text(encoding="utf-8"))
        image = Image.open(work / f"{source}.png").convert("RGB")
        ox = oy = 0.0
        if "crop" in shot:
            x0, y0, x1, y1 = _box(shot["crop"], rects)
            x0, y0 = max(0, round(x0)), max(0, round(y0))
            x1, y1 = min(image.width, round(x1)), min(image.height, round(y1))
            image = image.crop((x0, y0, x1, y1))
            ox, oy = x0, y0
        draw = ImageDraw.Draw(image)
        for mark in shot.get("callouts", []):
            x0, y0, x1, y1 = _box(mark, rects)
            fx, fy = mark.get("at", [0.5, 0.5])
            cx, cy = x0 + (x1 - x0) * fx - ox + mark.get("dx", 0), y0 + (y1 - y0) * fy - oy + mark.get("dy", 0)
            radius = 14
            draw.ellipse((cx - radius - 2, cy - radius - 2, cx + radius + 2, cy + radius + 2), fill=(12, 16, 22))
            draw.ellipse((cx - radius, cy - radius, cx + radius, cy + radius), fill=(71, 142, 255),
                         outline=(255, 255, 255), width=2)
            draw.text((cx, cy), str(mark["n"]), fill=(255, 255, 255), font=font, anchor="mm")
        out = IMG / f"{name}.webp"
        image.save(out, format="WEBP", quality=QUALITY, method=6)
        print(f"  {name:28s} {image.width}x{image.height}  {out.stat().st_size / 1024:6.0f} KB")
    for stray in sorted({p.stem for p in IMG.glob('*.webp')} - used):
        print(f"  not used by any page: resources/guide/img/{stray}.webp")
    return 0


# ---------------------------------------------------------------------------------------------
# clips: a tutorial's pictures, cut out of screen recordings
# ---------------------------------------------------------------------------------------------

VIDEO = (".mp4", ".mkv", ".mov", ".webm")


def _moving(clip: dict) -> bool:
    return str(clip.get("source", "")).lower().endswith(VIDEO)


def cmd_clips(sources: Sources, names: list[str], folder: Path) -> int:
    """`guide/clips.json` into WebP. A recording's dead time is where the size goes, so a clip
    is sampled at `fps`, a frame in which nothing changed is dropped and its time given to the
    one before it, and no pause lasts longer than `hold`. The rest of it goes on what moves by
    itself behind the step, a model playing: `calm` names such rectangles, in the recording's
    pixels, and they are redrawn `calm_fps` times a second."""
    try:
        import cv2
        import numpy as np
        from PIL import Image
    except ImportError as error:
        raise GuideError(f"clips needs Pillow, numpy and opencv-python: {error}") from None

    wanted = names or list(sources.clips)
    if unknown := sorted(set(wanted) - set(sources.clips)):
        raise GuideError(f"guide/clips.json has no {unknown}")
    IMG.mkdir(parents=True, exist_ok=True)

    def fitted(frame, clip: dict):
        """A frame cropped and scaled as the entry asks, RGB."""
        if "crop" in clip:
            x, y, w, h = clip["crop"]
            frame = frame[y:y + h, x:x + w]
        width = min(clip.get("width", 960), frame.shape[1])
        if width != frame.shape[1]:
            height = round(frame.shape[0] * width / frame.shape[1])
            frame = cv2.resize(frame, (width, height), interpolation=cv2.INTER_AREA)
        return cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)

    def calm_mask(clip: dict, shape):
        """Where the fitted picture is `calm`, or None."""
        if not clip.get("calm"):
            return None
        cx, cy, cw, ch = clip.get("crop") or (0, 0, 0, 0)
        sx, sy = (shape[1] / cw, shape[0] / ch) if cw and ch else (1.0, 1.0)
        mask = np.zeros(shape[:2], bool)
        for x, y, w, h in clip["calm"]:
            mask[max(0, round((y - cy) * sy)):max(0, round((y + h - cy) * sy)),
                 max(0, round((x - cx) * sx)):max(0, round((x + w - cx) * sx))] = True
        return mask if mask.any() else None

    def still(name: str, rgb) -> None:
        out = IMG / f"{name}.webp"
        Image.fromarray(rgb).save(out, format="WEBP", quality=QUALITY, method=6)
        print(f"  {name:28s} {rgb.shape[1]}x{rgb.shape[0]}  {out.stat().st_size / 1024:6.0f} KB")

    total = 0
    for name in wanted:
        clip = sources.clips[name]
        source = folder / clip["source"]
        if not source.exists():
            raise GuideError(f"{name}: no {source} (--source names the folder the recordings are in)")
        if not _moving(clip):
            frame = cv2.imread(str(source), cv2.IMREAD_COLOR)
            if frame is None:
                raise GuideError(f"{name}: {source} is not a picture this build of OpenCV reads")
            still(name, fitted(frame, clip))
            continue

        video = cv2.VideoCapture(str(source))
        rate = video.get(cv2.CAP_PROP_FPS) or 30.0
        length = video.get(cv2.CAP_PROP_FRAME_COUNT) / rate

        def read(seconds: float):
            video.set(cv2.CAP_PROP_POS_FRAMES, round(seconds * rate))
            ok, frame = video.read()
            if not ok:
                raise GuideError(f"{name}: {clip['source']} has no frame at {seconds} s")
            return frame

        if "at" in clip:
            still(name, fitted(read(clip["at"]), clip))
            video.release()
            continue

        fps, hold = clip.get("fps", 10), clip.get("hold", 0.6)
        step = 1.0 / fps
        every = max(1, round(fps / clip.get("calm_fps", 2.5)))  # sampled frames a calm redraw
        calm, since = None, 0
        frames, times = [], []  # what is shown, and for how long (s)
        for start, end in clip.get("cuts") or [[clip.get("from", 0.0), clip.get("to", length)]]:
            pause = 0.0  # how long the picture has stood still
            at = start
            first = True  # a cut's first frame is always shown: it is where the story jumps
            while at < min(end, length) - 1e-6:
                rgb = fitted(read(at), clip)
                if not frames:
                    calm = calm_mask(clip, rgb.shape)
                elif calm is not None:
                    # A calm part keeps the last picture until its turn. When most of the rest
                    # changes too, a dialog has dimmed the window, and all of it is shown at once.
                    since += 1
                    rest = (np.abs(rgb.astype(np.int16) - frames[-1].astype(np.int16)) > 4).any(axis=2) & ~calm
                    if since < every and not first and int(rest.sum()) * 2 < int((~calm).sum()):
                        rgb = np.where(calm[..., None], frames[-1], rgb)
                    else:
                        since = 0
                if frames:
                    # What the recording's own codec moved is put back, so a part of the
                    # picture that stood still is the same bytes in both and costs nothing.
                    # No more than its noise: a wider margin leaves a ghost of what was there.
                    moved = (np.abs(rgb.astype(np.int16) - frames[-1].astype(np.int16)) > 4).any(axis=2)
                    rgb = np.where(moved[..., None], rgb, frames[-1])
                    changed = int(moved.sum()) > 6
                else:
                    changed = True
                if changed or first:
                    frames.append(rgb)
                    times.append(step)
                    pause = 0.0
                elif pause < hold:
                    times[-1] += step
                    pause += step
                first = False
                at += step
        video.release()
        if not frames:
            raise GuideError(f"{name}: nothing between its times in {clip['source']}")
        times[-1] = clip.get("end", 2.0)

        still(name, frames[-1])
        out = IMG / f"{name}-play.webp"
        images = [Image.fromarray(f) for f in frames]
        images[0].save(out, format="WEBP", save_all=True, append_images=images[1:], loop=0,
                       duration=[round(t * 1000) for t in times], quality=clip.get("quality", 60), method=6,
                       minimize_size=True)
        size = out.stat().st_size
        total += size
        print(f"  {name + '-play':28s} {frames[0].shape[1]}x{frames[0].shape[0]}  {size / 1024:6.0f} KB  "
              f"{len(frames)} frames, {sum(times):.1f} s")
    if total:
        print(f"  clips: {total / 1048576:.1f} MB")
    for stray in sorted({p.stem for p in IMG.glob('*.webp')} - set(sources.used_images())):
        print(f"  not used by any page: resources/guide/img/{stray}.webp")
    return 0


# ---------------------------------------------------------------------------------------------


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    command, rest = argv[0], argv[1:]
    options: dict[str, list[str]] = {"--exe": [], "--root": [], "--work": [], "--source": []}
    plain = []
    while rest:
        arg = rest.pop(0)
        if arg in options:
            if not rest:
                raise GuideError(f"{arg} needs a value")
            options[arg].append(rest.pop(0))
        else:
            plain.append(arg)
    sources = Sources()
    if command == "build":
        return cmd_build(sources)
    if command == "check":
        return cmd_check(sources)
    if command == "coverage":
        return cmd_coverage(sources, plain[0] if plain else None)
    if command == "web":
        if not plain:
            raise GuideError("web needs the folder to write into")
        return cmd_web(sources, Path(plain[0]))
    if command == "shots":
        exe = Path((options["--exe"] or [os.environ.get("WDX_GUIDE_EXE", str(ROOT / "build/standalone/WhiteoutFlakes.exe"))])[0])
        # The samples ship with the sources; every other root is this machine's to name.
        roots = {"SAMPLES": str(ROOT / "resources" / "samples")}
        roots.update({k[len("WDX_GUIDE_ROOT_"):]: v for k, v in os.environ.items() if k.startswith("WDX_GUIDE_ROOT_")})
        for pair in options["--root"]:
            key, _, value = pair.partition("=")
            roots[key] = value
        work = Path((options["--work"] or [str(ROOT / "build-guide" / "shots")])[0])
        return cmd_shots(sources, plain, exe, roots, work)
    if command == "clips":
        folder = (options["--source"] or [os.environ.get("WDX_GUIDE_CLIPS", "")])[0]
        if not folder:
            raise GuideError("clips needs --source <folder>, where the recordings are")
        return cmd_clips(sources, plain, Path(folder))
    raise GuideError(f"no command {command!r}; see --help")


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
