"""Exercise the public parsers without a desktop or network."""
from pathlib import Path
import subprocess
import tempfile

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "web"
    subprocess.run([
        "cc", "-Wall", "-Wextra", "-Werror", "-Os", "-Ilibraries/libhtml/include",
        "-Ilibraries/libcss/include", "libraries/libhtml/html.c", "libraries/libcss/css.c",
        "-x", "c", "-", "-o", exe,
    ], check=True, input=rb"""
#include <assert.h>
#include <string.h>
#include <html.h>
#include <css.h>

static unsigned background(void *ctx, const char *url) {
    assert(!strcmp(url, "icons/Tile.GIF"));
    return *(unsigned *)ctx;
}

int main(void) {
    const char *p = "<!doctype html><!-- x --><A HREF='a>b&amp;c' disabled Id=Link>"
                    "2 &lt; 3 &#x1f600; &#233;</a><BR><script>1 < 2; '</scriptx>'</SCRIPT>"
                    "<style>a {color: red}</style>3 < 4<!--unfinished";
    html_token_t t;
    char s[80];
    const char entities[] = "&laquo;2&times;3&raquo;";
    assert(html_decode((html_span_t){entities, sizeof(entities)-1}, s, sizeof(s)));
    assert(!strcmp(s, "\xc2\xab" "2\xc3\x97" "3\xc2\xbb"));
    assert(html_next(&p, &t) && t.kind == HTML_START && !strcmp(t.tag, "a"));
    assert(html_attribute(&t, "href", s, sizeof(s)) && !strcmp(s, "a>b&c"));
    assert(!html_attribute(&t, "href", s, 4) && !*s);
    assert(html_attribute(&t, "disabled", s, sizeof(s)) && !*s);
    assert(html_attribute(&t, "id", s, sizeof(s)) && !strcmp(s, "Link"));
    assert(html_next(&p, &t) && t.kind == HTML_TEXT && html_decode(t.text, s, sizeof(s)));
    assert(!strcmp(s, "2 < 3 \xf0\x9f\x98\x80 \xc3\xa9"));
    assert(html_next(&p, &t) && t.kind == HTML_END);
    assert(html_next(&p, &t) && t.empty);
    assert(html_next(&p, &t) && t.kind == HTML_RAW && !strcmp(t.tag,"script"));
    assert(html_next(&p, &t) && t.kind == HTML_RAW && !strcmp(t.tag,"style"));
    assert(html_next(&p, &t) && t.text.size == 2);
    assert(html_next(&p, &t) && t.text.size == 3 && !html_next(&p, &t));
    p = "<img src=/example/logo.png><a href='missing end";
    assert(html_next(&p, &t) && html_attribute(&t, "src", s, sizeof(s)) && !strcmp(s, "/example/logo.png"));
    assert(html_next(&p, &t) && !html_next(&p, &t));

    css_rule_t rules[8];
    css_sheet_t sheet = {rules, 8, 0};
    char source[] = "#Link{color:#abc} a, b {color:red; font-weight:bold}"
                    "/* ignored */ section .box a.Hot {background:rgb(4, 5, 6);font-size:22px}"
                    "@media screen{a {display:none}} a:hover {display:none}"
                    ".Ho {display:none} b{color:green} b{color:broken; color:blue}";
    assert(css_parse(&sheet, source));
    css_element_t path[] = {{"section",0,0},{"div",0,"box"},{"span",0,0},{"a","Link","x Hot"}};
    css_style_t style = {0};
    css_apply(&sheet, path, 4, NULL, &style);
    assert(style.color == 0xaabbcc && style.background == 0x040506 && style.bold);
    assert(style.display == CSS_INLINE && style.size == 22);
    char local[] = "color: white; font-weight: normal; padding: 8px; margin: 999999px";
    css_apply(&sheet, path, 4, local, &style);
    assert(style.color == 0xffffff && !style.bold && style.padding == 8 && !style.margin);
    path[3].tag = "b"; path[3].id = NULL;
    css_apply(&sheet, path, 4, NULL, &style);
    assert(style.color == 255);
    char more[] = "x,y,z{display:none}";
    assert(!css_parse(&sheet, more) && sheet.count == 8);
    char layout[] = "section{display:grid;grid-template-columns:160px 2fr 1fr;gap:1rem}"
                    ".box{display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center}"
                    "span{max-width:26em;margin:0 auto;padding:25vh 2em 2em;background:light-dark(#eee,#222)}";
    sheet.count = 0;
    assert(css_parse(&sheet, layout));
    style = (css_style_t){0};
    css_apply(&sheet, path, 1, NULL, &style);
    assert(style.display == CSS_GRID && style.columns == 3 && style.fixed[0] == 160);
    assert(style.tracks[1] == 2 && style.tracks[2] == 1 && css_pixels(style.gap,640,12,640,360)==16);
    char grid[] = "grid-template-columns:repeat(auto-fit,minmax(12em,1fr))";
    css_apply(&sheet, path, 1, grid, &style);
    assert(!style.columns && css_pixels(style.min_track,640,16,640,360)==192);
    css_apply(&sheet, path, 2, NULL, &style);
    assert(style.display == CSS_FLEX && style.wrap && style.justify == CSS_BETWEEN && style.items == CSS_MIDDLE);
    css_apply(&sheet, path, 3, NULL, &style);
    assert(style.auto_margin && style.background == 0xeeeeee && css_pixels(style.max_width,640,16,640,360)==416);
    assert(css_pixels(style.inset[0],640,16,640,360)==90 && css_pixels(style.inset[3],640,16,640,360)==32);
    char table[] = "th,td{font: bold 14px/19px Arial; background:#789 url('icons/Tile.GIF') center top repeat-x;"
                   "border:1px solid #333; vertical-align:middle} td{border-left:0;border-top:2px dotted #abc}";
    sheet.count = 0;
    unsigned id = 3;
    assert(css_parse_images(&sheet, table, background, &id));
    style = (css_style_t){0};
    css_apply(&sheet, &(css_element_t){"td",0,0}, 1, NULL, &style);
    assert(style.size == 14 && style.line == 19 && style.bold && style.vertical == CSS_MIDDLE);
    assert(style.image == id && style.pattern == (CSS_REPEAT_X | CSS_CENTER_X));
    assert(style.background == 0x778899 && style.border[0] == 2 && style.border_color[0] == 0xaabbcc);
    assert(style.border[1] == 1 && style.border[3] == 0 && style.dotted == 1);
    char responsive[] =
        ":root{--accent:#425566;--Tint:#abc8}"
        ".panel{color:var(--accent);background:var(--wash,#fff);display:grid;"
        "grid-template-columns:1fr 1.2fr;gap:4px 8px;font:600 14px/1.5 sans-serif}"
        ".dark{--wash:linear-gradient(160deg,#123,#456)}"
        "@media screen and (max-width: 740px){.panel{color:var(--Tint);grid-template-columns:1fr}}"
        "@media (width<=560px){.panel{order:-1;grid-column:1 / -1}}"
        "@media (width >= 900px){.panel{display:flex}}"
        "@media (prefers-color-scheme: dark){.panel{display:none}}";
    sheet.count = 0;
    assert(css_parse(&sheet, responsive));
    css_element_t panel = {"div",NULL,"panel dark"};
    style = (css_style_t){0};
    css_apply_viewport(&sheet, &panel, 1, NULL, &style, 740);
    assert(style.display == CSS_GRID && style.columns == 1 && style.color == 0x77aabbcc);
    assert(style.bold && style.size == 14 && style.line == 21 && style.row_gap.value == 40 && style.gap.value == 80);
    assert(style.gradient && style.background == 0x112233 && style.gradient_end == 0x445566);
    assert(!style.order && !style.full_row);
    css_apply_viewport(&sheet, &panel, 1, NULL, &style, 560);
    assert(style.order == -1 && style.full_row);
    panel.classes = "panel";
    style = (css_style_t){0};
    css_apply_viewport(&sheet, &panel, 1, NULL, &style, 900);
    assert(style.display == CSS_FLEX && style.color == 0x425566 && style.background == 0xffffff);
    assert(style.columns == 2 && style.tracks[0] == 10 && style.tracks[1] == 12);
    return 0;
}
""")
    subprocess.run([exe], check=True)
    print("HTML tokens, attributes, raw text, UTF-8 entities and CSS cascade: OK")
