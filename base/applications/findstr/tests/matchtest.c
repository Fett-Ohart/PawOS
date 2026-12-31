/* Runs anywhere: cc -fsanitize=address,undefined -I.. matchtest.c ../match.c && ./a.out */
#include <stdio.h>
#include <string.h>
#include "../match.h"
#define P MATCH_PATTERN
#define I MATCH_IGNORE_CASE
#define B MATCH_AT_START
#define E MATCH_AT_END
int main(void)
{
    static const struct { const char *What, *Line; int Flags, Hit; } T[] =
    {
        { "^[0-9][0-9]*\\.[0-9][0-9]*\\.[0-9][0-9]*", "2.1.358", P, 1 },
        { "^[0-9][0-9]*\\.[0-9][0-9]*\\.[0-9][0-9]*", "<html>2.1.3", P, 0 },
        { "^[0-9][0-9]*\\.[0-9][0-9]*\\.[0-9][0-9]*", "2x1.3", P, 0 },
        { "\"checksum\":", "  \"checksum\": \"ab\"", 0, 1 }, { "}", "  },", 0, 1 }, { "}", "x", 0, 0 },
        { "abc", "xABCx", 0, 0 }, { "abc", "xABCx", I, 1 }, { "abc", "abcd", B, 1 }, { "abc", "xabc", B, 0 },
        { "abc", "xabc", E, 1 }, { "abc", "abcx", E, 0 }, { "abc", "abc", B|E, 1 }, { "abc", "abcabc", B|E, 0 },
        { "a.c", "abc", P, 1 }, { "a.c", "ac", P, 0 }, { "a.*c$", "a--c", P, 1 }, { "a.*c$", "a--cd", P, 0 },
        { "\\<cat\\>", "a cat.", P, 1 }, { "\\<cat\\>", "concat", P, 0 }, { "[^a-c]", "abc", P, 0 }, { "[^a-c]", "abcd", P, 1 },
        { "[A-Z]", "q", P|I, 1 }, { "[A-Z]", "q", P, 0 }, { "", "x", P, 1 }, { "$", "", P, 1 }, { "^$", "", P, 1 }, { "^$", "a", P, 0 },
        { "[", "a[b", P, 1 }, { "x*", "", P, 1 }, { "a\\*b", "a*b", P, 1 }, { "a\\*b", "aab", P, 0 }, { ".c", "abc", P|B, 0 }, { "a", "ba", P|E, 1 },
        { "", "", 0, 0 },
    };
    char s[] = "C:\\\\a\\\"b\\c";
    int i, Bad = 0;
    for (i = 0; i < (int)(sizeof(T) / sizeof(T[0])); ++i)
        if (MatchLine(T[i].What, T[i].Line, strlen(T[i].Line), T[i].Flags) != T[i].Hit)
            printf("wrong: %s in %s (%d)\n", T[i].What, T[i].Line, T[i].Flags), Bad++;
    PlainString(s);
    if (strcmp(s, "C:\\a\"b\\c")) printf("wrong: %s\n", s), Bad++;
    if (!LooksLikePattern("a.b") || LooksLikePattern("a\\.b") || LooksLikePattern("ab")) puts("wrong: pattern or not"), Bad++;
    puts(Bad ? "NOT all right" : "all right");
    return Bad;
}
