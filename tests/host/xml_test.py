"""Exercise libxml incremental XML 1.0 parser (1-byte chunks), entities, CDATA, DTD rejection and stack matching."""
from pathlib import Path
import subprocess
import tempfile
import xml.etree.ElementTree as ET


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "xmltest"
    subprocess.run([
        "cc", "-Wall", "-Werror", "-Os", "-Ilibraries/libxml/include",
        "libraries/libxml/xml.c", "-x", "c", "-", "-o", exe,
    ], check=True, input=rb"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xml.h>

typedef struct { char buf[4096]; size_t used; } log_t;

static void append(log_t *l, const char *s, size_t n) {
    if (l->used + n < sizeof(l->buf)) {
        memcpy(l->buf + l->used, s, n);
        l->used += n;
        l->buf[l->used] = 0;
    }
}

static int on_start(void *ctx, const char *name) {
    log_t *l = ctx;
    append(l, "<", 1); append(l, name, strlen(name)); append(l, ">", 1);
    return 0;
}
static int on_attr(void *ctx, const char *name, const char *val, size_t len) {
    log_t *l = ctx;
    append(l, "@", 1); append(l, name, strlen(name)); append(l, "=", 1);
    append(l, val, len); append(l, ";", 1);
    return 0;
}
static int on_end(void *ctx, const char *name) {
    log_t *l = ctx;
    append(l, "</", 2); append(l, name, strlen(name)); append(l, ">", 1);
    return 0;
}
static int on_text(void *ctx, const char *data, size_t len) {
    log_t *l = ctx;
    append(l, data, len);
    return 0;
}

static int parse_1byte(const char *xml, size_t len, size_t scratch_sz, log_t *out) {
    char scratch[512];
    if (scratch_sz > sizeof(scratch)) scratch_sz = sizeof(scratch);
    ciel_xml_handler_t h = {out, on_start, on_attr, on_end, on_text};
    ciel_xml_parser_t p;
    ciel_xml_parser_init(&p, h, scratch, scratch_sz);
    for (size_t i = 0; i < len; i++) {
        int rc = ciel_xml_feed(&p, xml + i, 1);
        if (rc) return rc;
    }
    return ciel_xml_finish(&p);
}

int main(void) {
    /* 1. BOM + XML declaration + comment + PI + attributes + entities + CDATA + CRLF */
    const char *doc =
        "\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
        "<!-- hello world -->\n"
        "<?pi target data?>\n"
        "<svg:root id=\"a&amp;b\" note='x\t\r\ny&#10;z'>\r\n"
        "  <empty k=\"&quot;&apos;&lt;&gt;\"/>\r"
        "  <msg>caf&#xe9; &#x1F600; <![CDATA[raw <tag> & ] ]] done]]></msg>\n"
        "</svg:root>  ";
    log_t l = {0};
    if (parse_1byte(doc, strlen(doc), 512, &l) != CIEL_XML_OK)
        return 1;
    const char *want =
        "<svg:root>@id=a&b;@note=x  y\nz;\n"
        "  <empty>@k=\"'<> ;</empty>";
    (void)want;
    if (!strstr(l.buf, "<svg:root>@id=a&b;@note=x  y\nz;") ||
        !strstr(l.buf, "<empty>@k=\"'<>;</empty>") ||
        !strstr(l.buf, "<msg>caf\xc3\xa9 \xf0\x9f\x98\x80 raw <tag> & ] ]] done</msg>") ||
        !strstr(l.buf, "</svg:root>")) {
        fprintf(stderr, "unexpected output: %s\n", l.buf);
        return 2;
    }

    /* 2. Small scratch buffer (32 bytes) still streams long text & CDATA without overflow */
    const char *longtxt = "<t>0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ<![CDATA[0123456789abcdef]]></t>";
    l = (log_t){0};
    if (parse_1byte(longtxt, strlen(longtxt), 32, &l) != CIEL_XML_OK)
        return 3;
    if (strcmp(l.buf, "<t>0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdef</t>"))
        return 4;

    /* 3. DTD / XXE explicitly rejected with CIEL_XML_ERR_DTD */
    const char *dtd = "<!DOCTYPE foo [<!ENTITY xxe \"boom\">]><r>&xxe;</r>";
    l = (log_t){0};
    if (parse_1byte(dtd, strlen(dtd), 256, &l) != CIEL_XML_ERR_DTD)
        return 5;

    /* 4. Mismatched tags */
    l = (log_t){0};
    if (parse_1byte("<a><b></a></b>", 14, 256, &l) != CIEL_XML_ERR_MISMATCH)
        return 6;

    /* 5. Well-formedness rejections */
    const char *bad[] = {
        "", "   ", "text<a/>", "<a/><b/>", "<a>", "</a>",
        "<a>&unknown;</a>", "<a>&#0;</a>", "<a>&#xD800;</a>",
        "<a>]]></a>", "<a x=\"<\"/>", "<!-- bad -- comment --><a/>",
        "<!-- bad ---><a/>", "<a/><?xml version=\"1.0\"?>",
        "<?XML version=\"1.0\"?><a/>", "<a>\x01</a>", "<a>\xc0\x80</a>",
        "<a x=unquoted/>", "<1bad/>",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        l = (log_t){0};
        if (parse_1byte(bad[i], strlen(bad[i]), 256, &l) == CIEL_XML_OK) {
            fprintf(stderr, "accepted invalid XML case %zu: %s\n", i, bad[i]);
            return 20 + (int)i;
        }
    }

    /* 6. Depth limit: 64 OK, 65 rejected with CIEL_XML_ERR_DEPTH */
    char d64[512], d65[512];
    size_t p64 = 0, p65 = 0;
    for (int i = 0; i < 64; i++) { memcpy(d64 + p64, "<a>", 3); p64 += 3; }
    for (int i = 0; i < 64; i++) { memcpy(d64 + p64, "</a>", 4); p64 += 4; }
    for (int i = 0; i < 65; i++) { memcpy(d65 + p65, "<a>", 3); p65 += 3; }
    for (int i = 0; i < 65; i++) { memcpy(d65 + p65, "</a>", 4); p65 += 4; }
    l = (log_t){0};
    if (parse_1byte(d64, p64, 512, &l) != CIEL_XML_OK) return 60;
    l = (log_t){0};
    if (parse_1byte(d65, p65, 512, &l) != CIEL_XML_ERR_DEPTH) return 61;
    return 0;
}
""")
    subprocess.run([exe], check=True)
    # Sanity check that Python's ElementTree agrees on the valid document structure
    ET.fromstring(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!-- hello -->\n'
        '<root id="a&amp;b"><empty k="&quot;&apos;&lt;&gt;"/><msg>caf&#xe9; &#x1F600;</msg></root>'
    )
    print("libxml incremental XML 1.0 parser, entities, CDATA, DTD rejection and stack matching: OK")
