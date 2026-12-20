"""python tools/theme/test_theme.py: the checks accept our themes and catch a broken one. No network, no preview."""

import re
import subprocess
import tempfile
from pathlib import Path

from PIL import Image
from theme import ROOT, contrast, full_problems, main, preview, problems

assert round(contrast("#000000", "#ffffff"), 1) == 21
for theme in (ROOT / "themes").iterdir():
    assert problems(theme, public=True) == ([], []), (theme.name, problems(theme, public=True))

with tempfile.TemporaryDirectory() as temp:
    bad = Path(temp) / "bad"
    main(["new", str(bad), "Bad \1 (personal)"])
    assert "name = Bad \1 (personal)" in (bad / "theme.ini").read_text("utf-8")
    css = (bad / "theme.rcss").read_text("utf-8").replace("--dim: #8b979c;", "--dim: #20262a;").replace("--warn: #ffb347;", "")
    css += '#a { decorator: image("images/none.png" fill), image("../../x.png" fill), svg("images/b.svg"); }\n'
    (bad / "theme.rcss").write_text(css, "utf-8")
    (bad / "images").mkdir()
    (bad / "images/b.svg").write_text("<svg/>")
    Image.new("RGB", (4000, 4)).save(bad / "images/wide.png")
    (bad / "run.exe").write_bytes(b"MZ")
    (bad / "fonts").mkdir()
    (bad / "fonts/x.ttf").write_bytes(b"")
    found = "\n".join(problems(bad, public=True)[0])
    for part in ("personal", "--dim on --bg", "--warn is missing", "none.png: no such file", "x.png: leaves",
                 'b.svg: SVG paths', "wide.png: 4000", "run.exe: this kind", "x.ttf: the font's licence"):  # fmt: skip
        assert part in found, (part, found)

    picture = Image.new("RGBA", (40, 40))
    picture.paste((30, 30, 30, 255), (10, 10, 30, 20))
    picture.save(Path(temp) / "in.png")
    main(["art", f"{temp}/in.png", f"{temp}/out.png", "--height", "20", "--lift"])
    with Image.open(Path(temp) / "out.png") as out:
        assert out.size == (40, 20) and out.getpixel((20, 10))[0] == 165

# The ids and classes a theme can rely on: the control samples the full menu stamps, and the classes they carry
parts = (ROOT / "OptiScaler/menu/rml/parts.rml").read_text("utf-8")
for sample in ("p-nav", "p-head", "p-check", "p-range", "p-btn", "p-select"):
    assert f'id="{sample}"' in parts, sample
for needle in ('class="nav-row"', 'class="head"', 'class="check"', 'class="box"', 'class="tick"', 'type="range"',
               'class="btn"', "<select"):
    assert needle in parts, needle
base = (ROOT / "OptiScaler/menu/rml/base.rcss").read_text("utf-8")
for rule in ("body.parts #p-select.no-arrow selectarrow", "body.parts #p-range.only-track"):
    assert rule in base, rule
for doc in (ROOT / "docs/THEMES.md", ROOT / "tools/theme/GUIDE.md"):
    text = doc.read_text("utf-8")
    for name in (".btn", ".btn.on", ".check", ".box", ".tick", "input.range", "slidertrack", "sliderprogress",
                 "sliderbar", "select", "selectarrow", ".head", ".nav-row", "body.full", "body.parts"):
        assert name in text, (doc.name, name)

with tempfile.TemporaryDirectory() as temp:
    # A colour the full menu puts text on: the text of buttons and fields has to read on --track
    low = Path(temp) / "lowtrack"
    main(["new", str(low), "Low track"])
    css = (low / "theme.rcss").read_text("utf-8")
    css = css.replace("--bg: #0b0e10;", "--bg: #101418;").replace("--text: #dfe6e8;", "--text: #e8eef2;")
    (low / "theme.rcss").write_text(css.replace("--track: #1a2023;", "--track: #8a97a0;"), "utf-8")
    assert any("--text on --track" in w for w in problems(low)[1]), problems(low)

    # The oldest form of a theme: Compact rules only, nothing for the full menu
    old = Path(temp) / "oldest"
    main(["new", str(old), "Oldest"])
    css = (old / "theme.rcss").read_text("utf-8")
    assert "/* 3. The full menu" in css
    (old / "theme.rcss").write_text(css.split("/* 3. The full menu")[0], "utf-8")
    assert "body.full" not in (old / "theme.rcss").read_text("utf-8")
    assert problems(old) == ([], []), problems(old)

    exe = preview()
    if exe is None:
        print("note: theme_preview.exe not found, the full menu checks were not run")
    else:
        assert full_problems(old) == ([], []), full_problems(old)
        run = subprocess.run([exe, str(old), "--check-full"], capture_output=True, text=True, timeout=300).stdout
        stamps = int(re.search(r"control stamps (\d+)", run).group(1))
        assert stamps >= 8, run  # checkbox, three slider parts, buttons, list and field were all made
        for theme in (ROOT / "themes").iterdir():
            assert full_problems(theme) == ([], []), (theme.name, full_problems(theme))

        # Each full menu check has a theme that fails it
        def broken(name, edit):
            folder = Path(temp) / name
            main(["new", str(folder), name])
            (folder / "theme.rcss").write_text(edit((folder / "theme.rcss").read_text("utf-8")), "utf-8")
            return full_problems(folder)

        errors, _ = broken("huge", lambda c: c + "\nbody.full { width: 99999dp; }\n")
        assert errors and "99999" in errors[0], errors  # rules that do not load: an error
        _, warnings = broken("tinybox", lambda c: c + "\n.check .box { width: 1dp; height: 1dp; }\n")
        assert any("could not be made" in w for w in warnings), warnings  # a control that cannot be stamped
        _, warnings = broken("fieldtext", lambda c: c.replace("--bg: #0b0e10;", "--bg: #101418;")
                             .replace("--text: #dfe6e8;", "--text: #e8eef2;").replace("--track: #1a2023;", "--track: #8a97a0;"))
        assert any(w.startswith("text on a field is ") and ":1" in w for w in warnings), warnings
        # Hostile files end at once with a message: an SVG element outside the allow-list, brackets nested too deep,
        # an effect length that is far too big (cut, not refused). Each has a neighbour that is accepted.
        def with_svg(name, svg):
            folder = Path(temp) / name
            main(["new", str(folder), name])
            (folder / "images").mkdir(exist_ok=True)
            (folder / "images/x.svg").write_text(svg, "utf-8")
            css = (folder / "theme.rcss").read_text("utf-8") + '\n.head { decorator: svg("/theme/images/x.svg"); }\n'
            (folder / "theme.rcss").write_text(css, "utf-8")
            return full_problems(folder)

        errors, _ = with_svg("svgbad", '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><pattern/></svg>')
        assert errors and "pattern" in errors[0], errors
        errors, _ = with_svg("svggood", '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><path d="M0 0L8 8"/></svg>')
        assert not errors, errors
        errors, _ = broken("nested", lambda c: c + "\n#n { width: calc(" * 1 + "(" * 9 + "1dp" + ")" * 9 + "); }\n")
        assert errors and "nested" in errors[0], errors
        errors, _ = broken("nestok", lambda c: c + "\n#n { width: 16dp; }\n")
        assert not errors, errors
        errors, _ = broken("bigfx", lambda c: c + "\n#b { font-effect: outline(40dp #fff); }\n")
        assert not errors, errors  # too long an effect is cut to 16 px at the instancer, not refused (theme_rules_smoke)
        errors, _ = broken("fxok", lambda c: c + "\n#b { font-effect: outline(2dp #fff); }\n")
        assert not errors, errors
print("theme tools: ok")
