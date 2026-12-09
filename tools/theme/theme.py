"""Tools for making a Compact view theme. GUIDE.md next to this file says when to use which.

  theme.py refs OUT --steam APPID          store screenshots, the logo and a contact sheet of a game
  theme.py refs OUT --files A.png B.jpg    the same from your own screenshots
  theme.py zoom IMAGE X Y W H OUT          a part of a picture, enlarged, and its main colours
  theme.py fonts OUT "Press Start 2P" ...  a sheet that compares fonts from Google Fonts (OFL only)
  theme.py add-font THEME "Press Start 2P" puts the font and its licence into the theme
  theme.py new FOLDER "Name" [--from THEME] a new theme that starts as a copy of another one
  theme.py art IMAGE OUT --height 110 [--lift]  trims and shrinks a picture with clear edges; --lift lightens dark greys
  theme.py check THEME [--public]          finds mistakes: colours too close, missing files, licences, size, and in the
                                           full menu: rules that do not load, controls that cannot be made, text that
                                           does not read on the window, a card or a field
  theme.py shot THEME OUT [--beside REF]   pictures at 1x and 2x, with a reference beside them
  theme.py shot THEME OUT --full           also the full menu, the side page and the Compact view in one picture

Needs Python 3.9 or newer and Pillow. check and shot also need theme_preview.exe: built from tools/theme_preview,
or named by the THEME_PREVIEW environment variable.
"""

import argparse
import configparser
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.parse
import urllib.request
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
COLOURS = "bg text dim accent accent-text track line edge ok warn error".split()
SAMPLE = "40 real 120 shown  Neural Rendering  Model resolution 1.00 80%"
MAX_DOWNLOAD = 40 << 20


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "theme-tool"})
    with urllib.request.urlopen(request, timeout=60) as reply:
        data = reply.read(MAX_DOWNLOAD + 1)
    if len(data) > MAX_DOWNLOAD:
        raise SystemExit(f"too large: {url}")
    return data


def palette(image, count=10):
    """The main colours, most used first."""
    small = image.convert("RGB").resize((160, 90)).quantize(count)
    rgb = small.getpalette()
    used = sorted(small.getcolors(), reverse=True)
    return ["#%02x%02x%02x" % tuple(rgb[i * 3 : i * 3 + 3]) for _, i in used]


def refs(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    pictures = [Path(f) for f in a.files or []]

    if a.steam:
        reply = json.loads(fetch(f"https://store.steampowered.com/api/appdetails?appids={a.steam}"))[str(a.steam)]
        if not reply.get("success"):
            raise SystemExit(f"Steam knows no game {a.steam}")
        print(reply["data"]["name"])
        for i, shot in enumerate(reply["data"].get("screenshots", [])[:24]):
            pictures.append(out / f"{a.steam}_{i:02}.jpg")
            pictures[-1].write_bytes(fetch(shot["path_full"]))
        try:
            url = f"https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/{a.steam}/logo.png"
            (out / "logo.png").write_bytes(fetch(url))
            print("logo.png: personal themes only")
        except OSError as e:
            print("no logo:", e)

    if not pictures:
        raise SystemExit("nothing to show: give --steam or --files")

    sheet = Image.new("RGB", (1920, 270 * ((len(pictures) + 3) // 4)))
    draw = ImageDraw.Draw(sheet)
    for i, path in enumerate(pictures):
        image = Image.open(path).convert("RGB")
        print(path.name, image.size, *palette(image, 6))
        image.thumbnail((480, 270))
        at = (i % 4 * 480, i // 4 * 270)
        sheet.paste(image, at)
        draw.text((at[0] + 4, at[1] + 4), path.name, fill="white", stroke_width=2, stroke_fill="black")
    sheet.save(out / "sheet.png")
    print("look at", out / "sheet.png")


def zoom(a):
    part = Image.open(a.image).convert("RGB").crop((a.x, a.y, a.x + a.w, a.y + a.h))
    print(*palette(part))
    k = max(1, min(1600 // a.w, 1000 // a.h))
    part.resize((a.w * k, a.h * k), Image.NEAREST).save(a.out)


def google_font(name, folder):
    """Downloads the regular style and the licence. Only the OFL part of Google Fonts is used."""
    key = re.sub(r"[^a-z0-9]", "", name.lower())
    files = json.loads(fetch(f"https://api.github.com/repos/google/fonts/contents/ofl/{key}"))
    fonts = [f["name"] for f in files if f["name"].endswith(".ttf") and "Italic" not in f["name"]]
    if not fonts:
        raise SystemExit(f"no font file for {name}")
    pick = next((f for f in fonts if "Regular" in f), fonts[0])
    folder.mkdir(parents=True, exist_ok=True)
    base = f"https://raw.githubusercontent.com/google/fonts/main/ofl/{key}/"
    font = folder / (re.sub(r"\[.*\]", "", pick[:-4]) + ".ttf")
    font.write_bytes(fetch(base + urllib.parse.quote(pick)))
    (folder / f"OFL-{key}.txt").write_bytes(fetch(base + "OFL.txt"))
    return font


def fonts(a):
    out = Path(a.out)
    sheet = Image.new("RGB", (1700, 70 * len(a.names) + 10), "#101820")
    draw = ImageDraw.Draw(sheet)
    for i, name in enumerate(a.names):
        try:
            font = google_font(name, out)
        except (OSError, SystemExit) as e:
            print(name, "-", e)
            continue
        draw.text((10, 10 + 70 * i), SAMPLE, font=ImageFont.truetype(str(font), 38), fill="white")
        draw.text((10, 57 + 70 * i), f"{name}, {font.stat().st_size >> 10} KB", fill="yellow")
    sheet.save(out / "fonts.png")
    print("look at", out / "fonts.png")


def add_font(a):
    font = google_font(a.name, Path(a.theme) / "fonts")
    print(f'@font-face {{ font-family: mine; src: "fonts/{font.name}"; }}')


def new(a):
    folder = Path(a.folder)
    if folder.exists():
        raise SystemExit(f"{folder} is already there")
    shutil.copytree(a.start, folder)
    ini = folder / "theme.ini"
    ini.write_text(re.sub(r"(?m)^name = .*$", lambda _: f"name = {a.name}", ini.read_text("utf-8")), "utf-8")
    print(folder)


def art(a):
    image = Image.open(a.image).convert("RGBA")
    box = image.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox()
    if box is None:
        raise SystemExit("the picture is empty")
    image = image.crop(box)
    if a.lift:
        # Greys move up to silver, colours stay
        data = [
            (*[min(255, 120 + max(p[:3]) * 3 // 2)] * 3, p[3]) if max(p[:3]) - min(p[:3]) < 40 else p
            for p in (image.get_flattened_data if hasattr(image, "get_flattened_data") else image.getdata)()
        ]
        image.putdata(data)
    image = image.resize((max(1, round(image.width * a.height / image.height)), a.height), Image.LANCZOS)
    image.save(a.out, optimize=True)
    print(f"{image.width} x {image.height} px = {image.width / 2:g} x {image.height / 2:g}dp at 2 px per dp")


def contrast(a, b):
    def light(colour):
        c = [int(colour[i : i + 2], 16) / 255 for i in (1, 3, 5)]
        c = [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c]
        return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]

    high, low = sorted((light(a), light(b)), reverse=True)
    return (high + 0.05) / (low + 0.05)


def problems(theme, public=False):
    """(errors, warnings) found by reading the files."""
    errors, warnings = [], []
    theme = Path(theme)
    for name in ("theme.ini", "theme.rcss"):
        if not (theme / name).is_file():
            return [f"{name} is missing"], []

    ini = configparser.ConfigParser()
    try:
        ini.read(theme / "theme.ini", "utf-8")
    except configparser.Error as e:
        return [f"theme.ini: {e}"], []
    about = ini["Theme"] if ini.has_section("Theme") else {}
    for key in ("name", "author", "version", "licence", "api"):
        if not about.get(key):
            errors.append(f"theme.ini: {key} is missing")
    if public and "personal" in f"{about.get('name', '')} {about.get('licence', '')}".lower():
        errors.append("theme.ini says this theme is personal")

    css = re.sub(r"/\*.*?\*/", "", (theme / "theme.rcss").read_text("utf-8"), flags=re.S)
    colours = {k: v for k, v in re.findall(r"--([\w-]+):\s*(#[0-9a-fA-F]{6})(?:[0-9a-fA-F]{2})?\s*;", css)}
    for name in COLOURS:
        if name not in colours:
            errors.append(f"colour --{name} is missing")
    for front, back in [(c, "bg") for c in ("text", "dim", "ok", "warn", "error")] + [("accent-text", "accent")]:
        if front in colours and back in colours and (ratio := contrast(colours[front], colours[back])) < 4.5:
            errors.append(f"--{front} on --{back}: contrast {ratio:.1f}, needs 4.5")

    # Buttons and fields sit on --track: the text the full menu puts there has to read on it too
    if all(k in colours for k in ("text", "bg", "track")) and contrast(colours["text"], colours["bg"]) >= 4.5:
        if (ratio := contrast(colours["text"], colours["track"])) < 4.5:
            warnings.append(f"--text on --track (the colour of buttons and fields): contrast {ratio:.1f}, needs 4.5")

    used = set()
    for path in re.findall(r'"([^"]+\.\w+)"', css) + re.findall(r"src:\s*([^\s\";]+\.\w+)\s*;", css):
        if path.startswith("/builtin/"):
            continue
        if path.endswith(".svg") and not path.startswith("/theme/"):
            errors.append(f'{path}: SVG paths start with "/theme/"')
        inside = path[len("/theme/") :] if path.startswith("/theme/") else path
        file = (theme / inside).resolve()
        if re.match(r"[/\\]|\w+:", inside) or theme.resolve() not in file.parents:
            errors.append(f"{path}: leaves the theme folder")
        elif not file.is_file():
            errors.append(f"{path}: no such file")
        used.add(file)

    total = 0
    for file in (f for f in theme.rglob("*") if f.is_file()):
        total += file.stat().st_size
        kind = file.suffix.lower()
        name = file.relative_to(theme).as_posix()
        if kind not in (".ini", ".rcss", ".txt", ".png", ".svg", ".ttf"):
            errors.append(f"{name}: this kind of file does not belong in a theme")
        if kind in (".png", ".svg", ".ttf") and file.resolve() not in used and name != "preview.png":
            warnings.append(f"{name} is not used")
        if kind == ".png":
            with Image.open(file) as image:
                if max(image.size) > 2048:
                    errors.append(f"{name}: {image.width} x {image.height}, the limit is 2048")
        if kind == ".ttf" and not list(file.parent.glob("*.txt")):
            errors.append(f"{name}: the font's licence text is missing")
    if total > 4 << 20:
        warnings.append(f"{total / (1 << 20):.1f} MB, try to stay under 4")
    return errors, warnings


def preview():
    for path in (os.environ.get("THEME_PREVIEW"), ROOT / "x64/Release/theme_preview/theme_preview.exe",
                 ROOT / "tools/theme_preview/x64/Release/theme_preview/theme_preview.exe"):
        if path and Path(path).is_file():
            return str(path)
    return None


def full_problems(theme):
    """(errors, warnings) of the full menu in this theme, from theme_preview --check-full; None without the preview."""
    exe = preview()
    if exe is None:
        return None
    errors, warnings = [], []
    try:
        run = subprocess.run([exe, str(theme), "--check-full"], capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired:
        return ["the full menu check did not finish; build theme_preview again if it is older than this script"], []
    for line in run.stdout.splitlines():
        if line.startswith("ERROR:"):
            errors.append(line[6:].strip())
        elif line.startswith("WARNING:") and line[8:].strip() not in warnings:
            warnings.append(line[8:].strip())
    if run.returncode and not errors:
        errors.append(f"theme_preview --check-full failed ({run.returncode}): {run.stdout.strip()[-200:]}")
    return errors, warnings


def check(a):
    errors, warnings = problems(a.theme, a.public)
    for line in warnings:
        print("note: ", line)
    for line in errors:
        print("ERROR:", line)
    exe = preview()
    if exe is None:
        print("note:  theme_preview.exe not found, the theme was not loaded")
    elif subprocess.run([exe, str(a.theme), "--check"]).returncode:
        errors.append("preview")
        print("ERROR: theme_preview does not accept it")
    elif (full := full_problems(a.theme)) is not None:
        for line in full[1]:
            print("warning: full menu:", line)
        for line in full[0]:
            print("ERROR: full menu:", line)
        errors += full[0]
    print("problems found" if errors else "ok")
    return 1 if errors else 0


def shot(a):
    exe = preview()
    if exe is None:
        raise SystemExit("theme_preview.exe not found: build tools/theme_preview or set THEME_PREVIEW")
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    name = Path(a.theme).resolve().name
    for scale in ("1", "2"):
        if subprocess.run([exe, str(a.theme), "--shot", str(out / f"{name}-{scale}x.png"), scale]).returncode:
            return 1
    print("look at", out / f"{name}-1x.png", "and", out / f"{name}-2x.png")
    if a.full:
        # The full menu, then the Compact view with its side page beside it, one under the other
        page, side = out / f"{name}-full-1x.png", out / f"{name}-side-1x.png"
        if subprocess.run([exe, str(a.theme), "--full", "--shot", str(page), "1"]).returncode:
            return 1
        if subprocess.run([exe, str(a.theme), "--shot", str(side), "1"]).returncode:
            return 1
        top, bottom = (Image.open(p).convert("RGB") for p in (page, side))
        both = Image.new("RGB", (max(top.width, bottom.width), top.height + bottom.height + 12), (37, 46, 53))
        both.paste(top, (0, 0))
        both.paste(bottom, (0, top.height + 12))
        both.save(out / f"{name}-all.png")
        print("look at", out / f"{name}-all.png", "(the full menu, the side page and the Compact view)")
    if a.beside:
        left, right = (Image.open(p).convert("RGB") for p in (out / f"{name}-2x.png", a.beside))
        right = right.resize((round(right.width * left.height / right.height), left.height), Image.LANCZOS)
        both = Image.new("RGB", (left.width + right.width + 20, left.height))
        both.paste(left, (0, 0))
        both.paste(right, (left.width + 20, 0))
        both.save(out / f"{name}-beside.png")
        print("look at", out / f"{name}-beside.png")
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(required=True, metavar="command")

    def command(name, function, *arguments):
        p = sub.add_parser(name)
        p.set_defaults(run=function)
        for names, options in arguments:
            p.add_argument(*names.split(), **options)

    command("refs", refs, ("out", {}), ("--steam", {"type": int}), ("--files", {"nargs": "+"}))
    command("zoom", zoom, ("image", {}), *((n, {"type": int}) for n in "xywh"), ("out", {}))
    command("fonts", fonts, ("out", {}), ("names", {"nargs": "+"}))
    command("add-font", add_font, ("theme", {}), ("name", {}))
    command("new", new, ("folder", {}), ("name", {}), ("--from", {"dest": "start", "default": ROOT / "themes/tech"}))
    command("art", art, ("image", {}), ("out", {}), ("--height", {"type": int, "default": 110}),
            ("--lift", {"action": "store_true"}))  # fmt: skip
    command("check", check, ("theme", {}), ("--public", {"action": "store_true"}))
    command("shot", shot, ("theme", {}), ("out", {}), ("--beside", {}), ("--full", {"action": "store_true"}))
    a = parser.parse_args(argv)
    return a.run(a) or 0


if __name__ == "__main__":
    sys.exit(main())
