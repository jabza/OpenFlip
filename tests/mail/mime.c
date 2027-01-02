// Checks native/mail/mime.c. With an argument it writes a mail, which
// tests/mail/mail.py reads again with Python's own parser.
#include "mail/mime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;
#define SAME(got, want) do { const char *g = (got); if (strcmp(g, want)) { ++failed; \
    printf("%s:%d\n  got  [%s]\n  want [%s]\n", __FILE__, __LINE__, g, want); } } while (0)

static char links[4096];
static void keep(void *ctx, const char *text, const char *url)
{
    (void)ctx;
    size_t n = strlen(links);
    snprintf(links + n, sizeof links - n, "%s=%s;", text, url);
}
static const char *html(const char *in)
{
    static struct text out;
    text_free(&out);
    *links = 0;
    mime_html(&out, in, strlen(in), keep, NULL);
    return out.data;
}
static const char *plain(const char *in)
{
    static struct text out;
    text_free(&out);
    *links = 0;
    mime_plain(&out, in, strlen(in), keep, NULL);
    return out.data;
}
static bool take(void *ctx, const char *bytes, size_t size) { text_add(ctx, bytes, size); return true; }
static bool refuse(void *ctx, const char *bytes, size_t size) { (void)bytes, (void)size; ++*(int *)ctx; return false; }
static const char *header(const char *in)
{
    static char out[100];
    mime_header(out, sizeof out, in, strlen(in));
    return out;
}
static const char *utf8(const char *in, size_t size, const char *charset)
{
    static struct text out;
    text_free(&out);
    mime_utf8(&out, in, size, charset);
    return out.data ? out.data : "";
}

int main(int argc, char **argv)
{
    (void)argv;
    SAME(header("Hello there"), "Hello there");
    SAME(header("=?UTF-8?B?R3LDvMOfZQ==?= aus =?iso-8859-1?q?K=F6ln?="), "Grüße aus Köln");
    SAME(header("=?utf-8?Q?one_?=\r\n =?utf-8?Q?two?="), "one two");
    SAME(header("=?utf-8?B?4oKs4oI=?= =?utf-8?B?rA==?="), "€â‚¬"); // A letter cut in half stays readable around it.
    SAME(header("a =?broken"), "a =?broken");
    SAME(header("one\r\n\ttwo   three\x01"), "one two three");
    SAME(header("=?x-unknown?Q?abc?="), "abc");
    SAME(utf8("\x80 \xe9", 3, "windows-1252"), "€ é");
    SAME(utf8("\xa4 \xb9", 3, "iso-8859-2"), "¤ š");
    SAME(utf8("\xe9t\xe9", 3, "utf-8"), "été");
    SAME(utf8("\xff\xfe" "h\0i\0", 6, "utf-16"), "hi");

    SAME(html("<p>One &amp; two</p><p>Three<br>four</p>"), "One & two\n\nThree\nfour");
    SAME(html("<html><head><title>x</title><style>p{a:b>c}</style></head><body>\n <div>a</div>\n <div>b</div></body>"), "a\nb");
    SAME(html("<div style=\"display: none; x\">secret <div>more</div></div>seen"), "seen");
    SAME(html("<script>if (a<b) x('</p>')</script>ok"), "ok");
    SAME(html("<ul><li>a<li>b</ul>c"), "- a\n- b\n\nc");
    SAME(html("new<blockquote type=cite>old<br>older<blockquote>oldest</blockquote></blockquote>newer"), "new\n> old\n> older\n>> oldest\nnewer");
    SAME(html("a<table><tr><td>x</td><td>y</td></tr><tr><td>z</table>"), "a\n\nx y\nz");
    SAME(html("2 < 3 &euro;5 &#8211; &#x41; &unknown; &#150;"), "2 < 3 €5 – A &unknown; –");
    SAME(html("see <a href='https://example.org/?a=1&amp;b=2'>our <b>page</b></a>."), "see our page.");
    SAME(links, "our page=https://example.org/?a=1&b=2;");
    SAME(html("<a href=javascript:x>no</a><a href=\"https://e.org/\"><img src=x alt=Shop></a>"), "noShop");
    SAME(links, "Shop=https://e.org/;");
    SAME(html("<pre>a  b\n c</pre>"), "a b\nc");
    SAME(html("&zwnj;&nbsp;\xe2\x80\x8b\xcd\x8f hi"), "hi");
    SAME(html("<a href=\"https://e.org/never closed>text</a>"), "text");
    SAME(html(""), "");
    SAME(html("<"), "<");

    SAME(plain("One \r\n\r\n\r\n\r\ntwo\tthree\r\n> old\r\n"), "One\n\ntwo  three\n> old");
    SAME(plain("Look (http://e.org/a_(b)) or https://e.org/x.\n"), "Look (http://e.org/a_(b)) or https://e.org/x.");
    SAME(links, "=http://e.org/a_(b);=https://e.org/x;");
    // So many brackets took minutes when each one was counted again.
    size_t most = 160 << 10;
    char *many = malloc(most + 1);
    memset(many, ')', most);
    memcpy(many, "http://e.org/(a)", 16);
    many[most] = 0;
    plain(many);
    free(many);
    SAME(links, "=http://e.org/(a);");
    for (const char **s = (const char *[]){ "a@b", "a.b+c@d.example", NULL }; *s; ++s) if (!mime_mailbox(*s)) return puts(*s), 1;
    for (const char **s = (const char *[]){ "", "a", "@b", "a@", "a@b,c@d", "a@b c@d", "a@b\r\nDATA", "a@b>", "a\t@b", "a@b;c", NULL }; *s; ++s) if (mime_mailbox(*s)) return puts(*s), 1;

    char quoted[] = "a=3D=\r\nb=C3=A9=zz=";
    quoted[mime_quoted(quoted, strlen(quoted))] = 0;
    SAME(quoted, "a=bé=zz");
    char b64[] = "aGk=\r\naGk=";
    b64[mime_base64(b64, strlen(b64))] = 0;
    SAME(b64, "hihi");

    char name[40], address[40];
    const char *list = "\"Berg, Anna\" <anna@example.com>, ben@example.org,, Ömer <o@example.net>";
    if (!mime_address(list, 0, name, sizeof name, address, sizeof address)) ++failed;
    SAME(name, "Berg, Anna");
    SAME(address, "anna@example.com");
    if (!mime_address(list, 2, name, sizeof name, address, sizeof address)) ++failed;
    SAME(name, "Ömer");
    if (mime_address(list, 3, name, sizeof name, address, sizeof address)) ++failed;

    // Anything cut short or changed on its way may look odd but never breaks.
    const char *seed = "<div style='display:none'>=?utf-8?B?4oKs?=<a href=\"https://e.org/?a&amp;b\">x</a><blockquote>&#x41;&euro;\xc3\xa9</blockquote><!-- x --><style>a</style>";
    srand(1);
    for (int round = 0; round < 20000; ++round) {
        char bytes[200];
        size_t n = (size_t)rand() % strlen(seed) + 1;
        memcpy(bytes, seed, n);
        for (int k = 0; k < 4; ++k) bytes[(size_t)rand() % n] = k & 1 ? "<>&\"'=/?\0 "[rand() % 10] : (char)rand();
        char *exact = malloc(n); // So that a read past the end is caught
        memcpy(exact, bytes, n);
        struct text out = {0};
        *links = 0;
        mime_html(&out, exact, n, keep, NULL);
        mime_header(name, sizeof name, exact, n);
        text_free(&out);
        mime_plain(&out, exact, n, NULL, NULL);
        text_free(&out);
        mime_utf8(&out, exact, n, round & 1 ? "utf-16" : "utf-8");
        text_free(&out);
        mime_quoted(exact, n);
        free(exact);
    }

    if (argc > 1) {
        struct text out = {0};
        struct mime_mail m = {
            .from_name = "Zoë \"Z\" Berg", .from = "zoe@example.com", .to = "Ömer Öz <o@example.net>, \"Berg, Anna\" <anna@example.com>",
            .subject = "Ein ziemlich langer Betreff über Äpfel und Birnen, der nicht in ein Wort passt\r\nBcc: x@example.com",
            .text = "Grüße\nzwei\n.\n", .id = "<1@example.com>", .reply_to_id = "<0@example.net>", .references = "<a@example.net>",
            .when = 1798869600, .file_count = 1, .files = { { "Öl 1.jpg", "image/jpeg", "\xff\xd8\x00\x01", 4 } }
        };
        if (!mime_write(&m, take, &out) || mime_size(&m) != out.size) ++failed;
        // Nothing more is made once nobody takes it.
        static char large[1 << 20];
        int asked = 0;
        m.files[0].data = large, m.files[0].size = sizeof large;
        if (mime_write(&m, refuse, &asked) || asked != 1) ++failed;
        fwrite(out.data, 1, out.size, stdout);
        text_free(&out);
        return failed != 0;
    }
    puts(failed ? "OPENFLIP_MAIL_MIME_FAILED" : "OPENFLIP_MAIL_MIME_OK");
    return failed != 0;
}
