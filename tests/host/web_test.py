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

int main(void) {
    const char *p = "<!doctype html><!-- x --><A HREF='a>b&amp;c' disabled Id=Link>"
                    "2 &lt; 3 &#x1f600; &#233;</a><BR><script>1 < 2; '</scriptx>'</SCRIPT>"
                    "<style>a {color: red}</style>3 < 4<!--unfinished";
    html_token_t t;
    char s[80];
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
    return 0;
}
""")
    subprocess.run([exe], check=True)
    print("HTML tokens, attributes, raw text, UTF-8 entities and CSS cascade: OK")
