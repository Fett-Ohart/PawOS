/* Tests of core/, on any computer: tests/run.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/json.h"
#include "../core/words.h"

static int s_Bad;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); s_Bad++; } } while (0)

static char *Post(const char *html)
{
    TEXTBUF out = { 0 };
    Rtf_Post(&out, html);
    return out.Data;
}

static void Has(const char *html, const char *want, const char *never)
{
    char *rtf = Post(html);
    if (!strstr(rtf, want) || (never && strstr(rtf, never)))
    {
        printf("%s\n  became %s\n  wanted %s, never %s\n", html, rtf, want, never ? never : "-");
        s_Bad++;
    }
    free(rtf);
}

static void Random(unsigned seed)
{
    static const char *const bits[] = { "<", ">", "</", "a href=\"", "\"", "'", "&", "&#", "x41;", "&amp;", "=", " ", "script", "pre", "ul", "li",
        "{", "}", "\\", "\\u", "d83d", "[", "]", ",", ":", "\"a\"", "1", "true", "null", "\xF0", "\xC3", "\xA4", "!--", "-->", "img class=\"emoji\" alt=\"", "blockquote", "/", "strong" };
    char text[400] = "", *copy;
    TEXTBUF buf = { 0 };
    int i, count;
    srand(seed);
    for (i = 0, count = rand() % 30; i < count; i++)
        strcat(text, bits[rand() % (sizeof(bits) / sizeof(*bits))]);
    copy = malloc(strlen(text) + 1);            /* exactly as long, so that reading past it gets noticed */
    strcpy(copy, text);
    free(Post(copy));
    Js_Free(Js_Read(copy, strlen(copy)));
    Buf_Json(&buf, copy);
    Buf_Url(&buf, copy);
    free(buf.Data);
    memmove(copy, copy, strlen(copy));
    free(copy);
}

int main(int argc, char **argv)
{
    static const char json[] = "{\"data\":[{\"id\":\"7\",\"attributes\":{\"title\":\"Gr\\u00fc\\u00dfe \\ud83d\\udc3e \\\"x\\\"\",\"n\":12}},{}],\"ok\":true}";
    JS *js = Js_Read(json, strlen(json));
    TEXTBUF buf = { 0 };
    unsigned i;

    CHECK(js);
    CHECK(!strcmp(Js_Text(js, "data.0.attributes.title"), "Gr\xC3\xBC\xC3\x9F" "e \xF0\x9F\x90\xBE \"x\""));
    CHECK(Js_Number(js, "data.0.attributes.n") == 12);
    CHECK(!*Js_Text(js, "data.1.attributes.title") && !*Js_Text(js, "data.9") && !*Js_Text(NULL, "a"));
    Js_Free(js);
    CHECK(!Js_Read("{\"a\":1} x", 9) && !Js_Read("[1,", 3) && !Js_Read("\"\\", 2) && !Js_Read("\"\\u12\"", 6));
    for (i = 0; i < 5000; i++)
        Buf_Str(&buf, "[");
    CHECK(!Js_Read(buf.Data, buf.Size));
    buf.Size = 0;
    Buf_Json(&buf, "a\"b\\c\n");
    CHECK(!strcmp(buf.Data, "\"a\\\"b\\\\c\\u000a\""));
    buf.Size = 0;
    Buf_Url(&buf, "a b&\xC3\xA4");
    CHECK(!strcmp(buf.Data, "a%20b%26%C3%A4"));
    free(buf.Data);

    Has("<p>Hello <strong>you</strong> &amp; me</p>", "Hello\\b  you\\b0  & me\\par", NULL);
    Has("<p>{\\rtf1 \\object}</p>", "\\{\\\\rtf1 \\\\object\\}", NULL);
    Has("<p>a</p><script>alert(1)</script><p>b</p>", "b\\par", "alert");
    Has("<p><a href=\"https://evil.example/\">your bank</a></p>", "https://evil.example/", NULL);
    Has("<p><a href=\"https://a.example/?x=1&amp;y=2\">https://a.example/?x=1&amp;y=2</a></p>", "https://a.example/?x=1&y=2\\par", "(");
    Has("<p><a href=\"javascript:alert(1)\">x</a></p>", "x\\par", "alert");
    Has("<ol><li>one</li><li>two</li></ol>", "2. two", NULL);
    Has("<ul><li><p>one</p></li></ul>", "one\\par", NULL);
    Has("<pre><code>a\n  b</code></pre>", "a\\line   b", NULL);
    Has("<p><img class=\"emoji\" alt=\"\xF0\x9F\x98\x80\" src=\"https://x.example/1.png\"></p>", "\\u-10179?\\u-8704?", "x.example");
    Has("<p><img src=\"https://x.example/1.png\" alt=\"\"></p>", "Picture: https://x.example/1.png ]", NULL);
    Has("<blockquote><p>old</p></blockquote><p>new</p>", "\\cf2 old", NULL);
    Has("<p>\xE2\x80\xAEtxt.exe</p>", "txt.exe", "u8238");

    for (i = 0; i < (argc > 1 ? (unsigned)atoi(argv[1]) : 200000); i++)
        Random(i);
    printf(s_Bad ? "%d wrong\n" : "all fine\n", s_Bad);
    return s_Bad != 0;
}
