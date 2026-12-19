// What a Compact view theme may contain (menu/rml/ThemeRules.h), and every theme in themes/ against it. No GPU.
// Run from the repo root (tools/run_host_tests.ps1 does).
#include "menu/rml/ThemeRules.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

static int failures = 0;

static void expect(bool ok, const char* what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

// The reason must name the file and say what is wrong
static void refused(const std::string& reason, const char* part, const char* what)
{
    if (reason.empty() || reason.find(part) == std::string::npos)
    {
        std::printf("FAIL: %s (reason: \"%s\")\n", what, reason.c_str());
        failures++;
    }
}

static std::string slurp(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

int main()
{
    using namespace ThemeRules;
    Info info;

    // theme.ini
    expect(ReadIni("[Theme]\nname = Street\nauthor = A\nversion = 1.0\nlicence = GPL-3.0\napi = 1\nfollow_accent = true\n",
                   "folder", info)
                   .empty() &&
               info.name == "Street" && info.api == 1 && info.followAccent && info.author == "A" &&
               info.licence == "GPL-3.0",
           "a good theme.ini is read");
    expect(ReadIni("\xEF\xBB\xBF[Theme]\r\n; note\r\nname=Tech\r\napi=1\r\n", "tech", info).empty() && info.name == "Tech" &&
               !info.followAccent,
           "BOM, CRLF, comments");
    expect(ReadIni("[Theme]\napi = 1\n", "my-folder", info).empty() && info.name == "my-folder",
           "no name: the folder name");
    ReadIni("[Theme]\nname = " + std::string(60, 'x') + "\x01\x02y\napi = 1\n", "f", info);
    expect(info.name == std::string(40, 'x'), "name cut to 40 characters, control characters removed");
    ReadIni("[Theme]\nname = " + std::string(39, 'x') + "\xC3\xA9\xC3\xA9\napi = 1\n", "f", info);
    expect(info.name == std::string(39, 'x') + "\xC3\xA9", "name cut between characters, not inside one");
    refused(ReadIni("[Theme]\nname = A\n", "f", info), "api is missing", "api missing");
    refused(ReadIni("[Theme]\nname = A\napi = two\n", "f", info), "not a number", "api not a number");
    refused(ReadIni("[Theme]\nname = A\napi = 2\n", "f", info), "newer", "api above 1");
    refused(ReadIni("[Theme]\nname = A\napi = 0\n", "f", info), "api", "api 0");
    expect(info.name == "A", "the name is set even when the theme is refused");
    refused(ReadIni("[Other]\napi = 1\n", "f", info), "api is missing", "api outside [Theme] does not count");

    // Folder names
    expect(ValidFolderName("street") && ValidFolderName("My Theme 2"), "plain folder names");
    expect(!ValidFolderName("") && !ValidFolderName("..") && !ValidFolderName("a/b") && !ValidFolderName("a\\b") &&
               !ValidFolderName("C:") && !ValidFolderName("a..b") && !ValidFolderName(".hidden"),
           "folder names that are paths");

    // RCSS
    expect(CheckRcss("body { --a: #fff; color: var(--a); width: 100dp; } /* 99999 */ .x { content: \"99999\"; }").empty(),
           "plain RCSS, numbers in comments and strings do not count");
    expect(CheckRcss("body { width: 8192dp; margin: -8192px; --c: #ff00ff99; }").empty(), "8192 is allowed, colours are not numbers");
    refused(CheckRcss("body { color: red; }\nbody { width: 8193dp; }"), "theme.rcss line 2", "number over 8192");
    refused(CheckRcss("body { width: 1e9px; }"), "over 8192", "exponent number");
    refused(CheckRcss("body { margin: -9000px; }"), "over 8192", "negative number");
    refused(CheckRcss(std::string(300u << 10, ' ')), "256 KB", "RCSS over 256 KB");
    refused(CheckRcss("@import \"other.rcss\";"), "@import", "@import");

    std::string many = "body {\n";
    for (int i = 0; i < 129; i++)
        many += "--p" + std::to_string(i) + ": 1;\n";
    many += "}";
    {
        const std::string r = CheckRcss(many);
        refused(r, "more than 128 custom properties", "129 custom properties");
        refused(r, "line 130", "line of the 129th property");
    }
    expect(CheckRcss(many.substr(0, many.rfind("--p128")) + "}").empty(), "128 custom properties are fine");

    refused(CheckRcss("body { --a: var(--b); --b: var(--a); }"), "uses itself", "var() cycle");
    refused(CheckRcss("body { --a: var(--a); }"), "uses itself", "var() cycle on itself");

    std::string chain = "body {";
    for (int i = 0; i < 9; i++)
        chain += " --v" + std::to_string(i) + ": var(--v" + std::to_string(i + 1) + ");";
    chain += " --v9: 1; color: var(--v0); }";
    refused(CheckRcss(chain), "nested more than 8", "var() nesting over 8");
    expect(CheckRcss("body { --v0: var(--v1); --v1: var(--v2); --v2: 1; color: var(--v0); }").empty(), "shallow nesting is fine");

    // Doubling: each level uses the one below twice; 12 levels reach 4096 only through var()
    std::string doubling = "body { --d0: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;";
    for (int i = 1; i < 8; i++)
        doubling += " --d" + std::to_string(i) + ": var(--d" + std::to_string(i - 1) + ") var(--d" + std::to_string(i - 1) + ");";
    doubling += " }";
    refused(CheckRcss(doubling), "4096", "var() doubling over 4 KB");

    std::string wide = "body { --w: " + std::string(2500, 'x') + "; margin: var(--w) var(--w); }";
    refused(CheckRcss(wide), "4096", "an ordinary property that expands over 4 KB");
    expect(CheckRcss("body { --w: abc; margin: var(--w) var(--nothing, 1dp); }").empty(), "fallbacks and unknown names");
    // RmlUi fills in var() inside a string too: a string holds no bracket, so no var() can hide in one
    refused(CheckRcss("body { --x: \"var(--x)\"; }"), "inside quotes", "var() inside a string");
    refused(CheckRcss("body { --w: " + std::string(2500, 'x') + "; content: \"var(--w) var(--w)\"; }"), "inside quotes",
            "growth hidden in a string");
    refused(CheckRcss("body { --x: 1dp; content: \"var(--x)\"; }"), "inside quotes", "var() in a string, even harmless");
    refused(CheckRcss("body { --a: var(--b, var(--c, var(--d, var(--e, var(--f, var(--g, var(--h, var(--i, var(--j, 1)))))))))); }"),
            "nested more than 8", "var() fallbacks nested over 8");

    // RCSS: the text RmlUi reads is the text that was checked
    {
        std::string clean;
        expect(CheckRcss("a { /* one\ntwo */ color: red; }\n/* 99999 */ b { width: 4dp; }", "theme.rcss", &clean).empty() &&
                   clean.find("one") == std::string::npos && clean.find("99999") == std::string::npos &&
                   std::count(clean.begin(), clean.end(), '\n') == 2 && clean.find("color: red;") != std::string::npos &&
                   clean.find("width: 4dp") != std::string::npos,
               "comments are cut out and the lines are kept");
        refused(CheckRcss("a { x: \"/* \"; }"), "/*", "a comment's start inside quotes");
        refused(CheckRcss("a { x: \"line\nbreak\"; }"), "line 1: a line break inside quotes", "a line break inside quotes");
        refused(CheckRcss("a { x: \"line\\\nbreak\"; }"), "backslash", "an escaped line break inside quotes");
        refused(CheckRcss("a { x: 'quoted'; }"), "single quote", "a single quote outside comments");
        refused(CheckRcss("a { x: \"it's\"; }"), "single quote", "a single quote inside a string");
        expect(CheckRcss("a { x: \"quoted\"; } /* it's fine here */").empty(), "a single quote in a comment");
        refused(CheckRcss("a { x: \"never closed"), "not closed", "a quote that never closes");
        refused(CheckRcss("a { x: ((((((((( 1 ))))))))); }"), "nested more than 8", "brackets nested over 8");
        expect(CheckRcss("a { x: (((((((( 1 )))))))); y: rgba(1, 2, 3, 4); }").empty(), "brackets nested 8 deep");
        refused(CheckRcss("a { x: \"b\\\"c\"; }"), "backslash", "a backslash inside quotes");
        refused(CheckRcss("a { x: 1\\2; }"), "backslash", "a backslash outside quotes");
        refused(CheckRcss("a { content: \"x{y\"; }"), "inside quotes", "a brace inside quotes");
        refused(CheckRcss("a { content: \"x;y\"; }"), "inside quotes", "a semicolon inside quotes");
        refused(CheckRcss("a { content: \"x(y\"; }"), "inside quotes", "a bracket inside quotes");
        expect(CheckRcss("a { content: \"x y\"; } /* \\ ( ; */").empty(), "a plain string, odd characters in a comment");
        // Outside a block RmlUi still reads one selector: ; and } do not start the count again there
        refused(CheckRcss(":not(:not(;:not(:not(;:not(:not(;:not(:not(;:not(:not(; a { x: 1; }"), "nested more than 8",
                "brackets in a selector, with ; between");
        expect(CheckRcss("a:not(.b) { x: (1); } c:not(.d) { y: (2); }").empty(), "brackets in selectors, closed");
        refused(CheckRcss("a { --a: 1000; --b: 1000; width: var(--a)var(--b); }"), "var() must have", "var() glued to var()");
        refused(CheckRcss("a { --a: 1000; width: 1var(--a); }"), "var() must have", "var() glued to a number before it");
        refused(CheckRcss("a { --a: 1000; width: var(--a)dp; }"), "var() must have", "var() glued to a unit after it");
        expect(CheckRcss("a { --a: 10; width: var(--a) var(--a); margin: 0 var(--a); x: f(var(--a), 2); }").empty(),
               "var() with spaces, commas and brackets around it");
        refused(CheckRcss("a { --w: a; margin: var(--w, " + std::string(2500, 'x') + ") var(--w, " + std::string(2500, 'x') + "); }"),
                "4096", "a fallback longer than the definition");
        expect(CheckRcss("a { --w: a; margin: var(--w, bb) var(--none, 1); }").empty(), "short fallbacks");
    }

    // SVG
    const char* head = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"92\" height=\"46\" viewBox=\"0 0 92 46\">";
    expect(CheckSvg(std::string(head) + "<path d=\"M0 0H9\"/><!-- <use> --></svg>", "a.svg").empty(), "a plain SVG");
    refused(CheckSvg(std::string(head) + "<use href=\"#a\"/></svg>", "a.svg"), "<use>", "<use>");
    refused(CheckSvg(std::string(head) + "<svg:use href=\"#a\"/></svg>", "a.svg"), "<use>", "<use> with a prefix");
    refused(CheckSvg(std::string(head) + "<image href=\"x.png\"/></svg>", "a.svg"), "<image>", "<image>");
    refused(CheckSvg("<!DOCTYPE svg [<!ENTITY a \"b\">]>" + std::string(head) + "</svg>", "a.svg"), "doctype", "DOCTYPE");
    refused(CheckSvg(std::string(head) + "<![CDATA[ x ]]></svg>", "a.svg"), "<!", "CDATA");
    refused(CheckSvg(std::string(head) + "<path stroke-dasharray=\"0.001\" d=\"M0 0H9\"/></svg>", "a.svg"), "dasharray",
            "stroke-dasharray as an attribute");
    refused(CheckSvg(std::string(head) + "<path style=\"fill:none;Stroke-Dasharray:.001\" d=\"M0 0H9\"/></svg>", "a.svg"),
            "dasharray", "stroke-dasharray in style");
    refused(CheckSvg(std::string(head) + "<path d=\"M0 0H&#57;999999\"/></svg>", "a.svg"), "&", "an entity in a value");
    expect(CheckSvg(std::string(head) + "<path style=\"fill:none;stroke-width:2\" d=\"M0 0H9\"/></svg>", "a.svg").empty(),
           "style with a stroke width is fine");
    refused(CheckSvg("<?xml version=\"1.0\"?><!entity a \"b\">" + std::string(head) + "</svg>", "a.svg"), "entity", "ENTITY");
    refused(CheckSvg(std::string(300u << 10, ' '), "a.svg"), "256 KB", "SVG over 256 KB");

    std::string deep = head;
    for (int i = 0; i < 40; i++)
        deep += "<g>";
    refused(CheckSvg(deep, "deep.svg"), "deep.svg line 1: elements nested more than 16", "SVG nesting over 16");
    std::string fine = head;
    for (int i = 0; i < 14; i++)
        fine += "<g>";
    expect(CheckSvg(fine, "a.svg").empty(), "nesting 15 is fine");
    expect(CheckSvg(fine + "<g>", "a.svg").empty(), "nesting 16 is fine");
    refused(CheckSvg(fine + "<g><g>", "a.svg"), "more than 16", "nesting 17");

    // Only a flat picture: shapes, groups, gradients
    expect(CheckSvg(std::string(head) + "<defs><linearGradient id=\"g\" x1=\"0\" x2=\"1\"><stop offset=\"0\" stop-color=\"#ff00aa12\"/>"
                                        "</linearGradient><radialGradient id=\"r\" cx=\"4\" r=\"9\"/></defs><title>t</title><desc>d</desc>"
                                        "<g transform=\"translate(4 4) scale(2)\"><rect width=\"4\" height=\"4\" fill=\"url(#g)\"/>"
                                        "<circle r=\"3\"/><ellipse rx=\"2\" ry=\"1\"/><line x2=\"9\"/><polyline points=\"0,0 5,5\"/>"
                                        "<polygon points=\"0,0 5,5 0,5\"/><path d=\"M1 2L3 4z\"/></g></svg>",
                   "a.svg")
                   .empty(),
           "every element of the list");
    for (const char* bad : { "text", "tspan", "style", "pattern", "filter", "mask", "clipPath", "marker", "symbol", "foreignObject",
                             "script", "a", "animate", "switch", "SVG", "feGaussianBlur", "textPath" })
    {
        const std::string tag = std::string("<") + bad + (std::string(bad) == "text" ? ">x</text>" : "/>");
        refused(CheckSvg(std::string(head) + tag + "</svg>", "a.svg"), "is not allowed", (std::string("element ") + bad).c_str());
    }
    refused(CheckSvg(std::string(head) + "<svg width=\"4\"/></svg>", "a.svg"), "second <svg>", "an svg inside the svg");
    refused(CheckSvg("<g/>", "a.svg"), "must start with <svg>", "a first element that is not svg");
    refused(CheckSvg(std::string(head) + "<path d=\"M5000 5000\"/></svg>", "a.svg"), "d has a number over 4096", "a path number glued to its command");
    expect(CheckSvg(std::string(head) + "<path d=\"M4096 0L-4096 12.5e2h9.5v3z\"/></svg>", "a.svg").empty(), "path numbers at the limit");
    refused(CheckSvg(std::string(head) + "<radialGradient r=\"1e9\"/></svg>", "a.svg"), "number over 4096", "a gradient number");
    refused(CheckSvg(std::string(head) + "<g transform=\"translate(9999 0)\"/></svg>", "a.svg"), "transform", "a transform number");
    refused(CheckSvg(std::string(head) + "<g transform=\"scale(4000)\"><g transform=\"scale(4000)\"><g/></g></g></svg>", "a.svg"),
            "over a million", "nested transforms that multiply");
    refused(CheckSvg(std::string(head) + "<g gradientTransform=\"skewX(90)\"/></svg>", "a.svg"), "not usable", "a skew of 90 degrees");
    expect(CheckSvg(std::string(head) + "<g transform=\"scale(100)\"><g transform=\"matrix(1 0 0 1 4000 4000) rotate(45) skewX(30)\"/></g></svg>", "a.svg").empty(),
           "transforms that stay small");
    refused(CheckSvg("<svg viewBox=\"0 0 0.001 4\"></svg>", "a.svg"), "viewBox is smaller", "a viewBox that blows the picture up");

    // Comments end where lunasvg ends them: its search starts after the "<!--"
    expect(CheckSvg(std::string(head) + "<!--><use href=\"#a\"/>--></svg>", "a.svg").empty(),
           "<!--> does not close itself: what follows is still comment");
    refused(CheckSvg(std::string(head) + "<!----><use href=\"#a\"/></svg>", "a.svg"), "<use>", "a comment that closes at once");

    std::string lots = std::string(head);
    for (int i = 0; i < 5001; i++)
        lots += "<g/>";
    refused(CheckSvg(lots + "</svg>", "a.svg"), "5000", "SVG with over 5000 elements");
    refused(CheckSvg("<svg width=\"5000\" height=\"4\"></svg>", "a.svg"), "width", "width over 4096");
    refused(CheckSvg("<svg width=\"4\" height='99999px'></svg>", "a.svg"), "height", "height over 4096");
    refused(CheckSvg("<svg viewBox=\"0 0 92 100000\"></svg>", "a.svg"), "viewBox", "viewBox over 4096");
    expect(CheckSvg("<svg viewBox=\"-10 -10 4096 100\" width=\"100%\"></svg>", "a.svg").empty(), "viewBox at 4096");
    refused(CheckSvg("<svg width=\"4\"><g", "a.svg"), "inside a tag", "cut off tag");

    // Fonts
    expect(CheckFont(std::string("\0\1\0\0abcd", 8), "a.ttf").empty() && CheckFont("OTTOabcd", "a.otf").empty() &&
               CheckFont("trueabcd", "a.ttf").empty(),
           "TrueType and OpenType magic");
    refused(CheckFont("PK\3\4zipzip", "a.ttf"), "a.ttf", "a zip named .ttf");
    refused(CheckFont("<svg></svg>", "a.ttf"), "not a TrueType", "text named .ttf");
    refused(CheckFont(std::string("\0\1\0\0", 4) + std::string(2u << 20, 'x'), "big.ttf"), "1 MB", "font over 1 MB");

    // Budget
    {
        Budget b;
        for (int i = 0; i < 64; i++)
            expect(b.Add("f" + std::to_string(i) + ".png", 10).empty(), "64 files fit");
        expect(b.Add("f3.png", 10).empty(), "a file read again costs nothing");
        refused(b.Add("f64.png", 10), "64 files", "the 65th file");
    }
    {
        Budget b;
        expect(b.Add("a.png", 10u << 20).empty(), "10 MB fits");
        refused(b.Add("b.png", 7u << 20), "16 MB", "over 16 MB");
    }
    {
        Budget b;
        for (int i = 0; i < 4; i++)
            expect(b.Add("f" + std::to_string(i) + ".ttf", 10).empty(), "4 fonts fit");
        refused(b.Add("f4.ttf", 10), "4 fonts", "the 5th font");
        expect(b.Add("x.png", 10).empty(), "an image after the fonts");
    }

    // Controls
    const Rect panel { 100, 50, 336, 500 };
    expect(ControlFault("Close", true, { 300, 500, 50, 22 }, panel, 1.0f).empty(), "a good control");
    expect(ControlFault("Close", true, { 300, 500, 50, 22 }, panel, 2.0f).find("smaller") != std::string::npos,
           "22 px is under 16 dp at scale 2 only when below 32 px");
    expect(ControlFault("Close", true, { 300, 500, 50, 40 }, panel, 2.0f).empty(), "scaled");
    refused(ControlFault("Close", false, { 300, 500, 50, 22 }, panel, 1.0f), "Close is hidden", "not shown");
    refused(ControlFault("Close", true, { 300, 500, 0, 22 }, panel, 1.0f), "hidden", "no width");
    refused(ControlFault("Save", true, { 300, 500, 12, 22 }, panel, 1.0f), "Save is smaller than 16", "too small");
    refused(ControlFault("Full menu", true, { 90, 500, 50, 22 }, panel, 1.0f), "outside the panel", "off the panel");
    expect(TooLarge(5000, 10) && TooLarge(3000, 3000) && !TooLarge(1344, 2000), "element size bound");
    expect(!TooLarge(3648, 2052, false) && TooLarge(3648, 2052, true) && TooLarge(5000, 10, false),
           "the area limit is for elements drawn with an SVG; the side limit is for all");
    expect(EffectLength(5000) == 16.0f && EffectLength(-5000) == -16.0f && EffectLength(3.5f) == 3.5f &&
               EffectLength(std::nanf("")) == 0.0f,
           "font effect lengths are clamped");

    // Messages
    expect(Problem("Street", "theme.rcss line 4: Bad.\n", "Showing Tech.") == "Street: theme.rcss line 4: Bad. Showing Tech.",
           "problem text");

    // Every theme of ours must pass its own rules
    std::error_code error;
    int themes = 0;

    for (const auto& entry : std::filesystem::directory_iterator("themes", error))
    {
        if (!entry.is_directory(error))
            continue;

        themes++;
        const std::string folder = entry.path().filename().string();
        Info own;
        const std::string ini = slurp(entry.path() / "theme.ini");
        const std::string reason = ReadIni(ini, folder, own);
        if (!reason.empty())
            std::printf("FAIL: %s: %s\n", folder.c_str(), reason.c_str()), failures++;

        Budget budget;
        for (const auto& file : std::filesystem::recursive_directory_iterator(entry.path(), error))
        {
            if (!file.is_regular_file(error))
                continue;

            const std::string name = std::filesystem::relative(file.path(), entry.path(), error).generic_string();
            const std::string data = slurp(file.path());
            std::string problem = budget.Add(name, data.size());

            switch (KindOf(name))
            {
            case Kind::Rcss:
                problem += CheckRcss(data, name);
                break;
            case Kind::Svg:
                problem += CheckSvg(data, name);
                break;
            case Kind::Font:
                problem += CheckFont(data, name);
                break;
            default:
                break;
            }

            if (!problem.empty())
                std::printf("FAIL: theme %s: %s\n", folder.c_str(), problem.c_str()), failures++;
        }
    }

    expect(themes >= 5, "the five public themes were found (run from the repo root)");

    if (failures == 0)
        std::printf("theme_rules_smoke: all passed\n");

    return failures == 0 ? 0 : 1;
}
