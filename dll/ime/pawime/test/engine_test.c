/* gcc -O1 -g -fsanitize=address,undefined -o /tmp/engine_test test/engine_test.c engine.c && /tmp/engine_test dict */
#include "../engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static ENGINE Open(const char *Dir, const char *Name)
{
    char Path[512]; FILE *f; long n; void *p; ENGINE e;
    snprintf(Path, sizeof(Path), "%s/pawime_%s.dic", Dir, Name);
    f = fopen(Path, "rb"); fseek(f, 0, SEEK_END); n = ftell(f); rewind(f);
    p = malloc(n); if (fread(p, 1, n, f) != (size_t)n) abort(); fclose(f);
    if (!Engine_Open(&e, p, n)) { puts("can't open"); exit(1); }
    e.cMaxUser = 1000; e.User = calloc(e.cMaxUser, sizeof(*e.User));
    return e;
}
static int W(const char *s, WCHAR *o)
{
    int n = 0;
    while (*s) {
        unsigned c = (unsigned char)*s++;
        if (c >= 0xE0) { c = (c & 15) << 12 | (s[0] & 63) << 6 | (s[1] & 63); s += 2; }
        else if (c >= 0xC0) { c = (c & 31) << 6 | (s[0] & 63); s++; }
        o[n++] = (WCHAR)c;
    }
    o[n] = 0; return n;
}
static char *U(const WCHAR *s)
{
    static char b[4][2000]; static int k; char *o = b[k = (k + 1) & 3], *p = o;
    for (; *s; s++) {
        unsigned c = *s;
        if (c >= 0xD800 && c < 0xDC00) { c = 0x10000 + ((c - 0xD800) << 10) + (*++s - 0xDC00);
            *p++ = 0xF0 | c >> 18; *p++ = 0x80 | (c >> 12 & 63); *p++ = 0x80 | (c >> 6 & 63); *p++ = 0x80 | (c & 63); }
        else if (c < 0x80) *p++ = c;
        else if (c < 0x800) { *p++ = 0xC0 | c >> 6; *p++ = 0x80 | (c & 63); }
        else { *p++ = 0xE0 | c >> 12; *p++ = 0x80 | (c >> 6 & 63); *p++ = 0x80 | (c & 63); }
    }
    *p = 0; return o;
}
static int Bad;
static void Try(ENGINE *e, const char *in, const char *want)
{
    WCHAR w[200]; ENGINE_CLAUSE c[50]; static ENGINE_CANDIDATE k[200]; int n = W(in, w), i, m; char all[1000] = "";
    clock_t t = clock();
    m = Engine_Convert(e, w, n, c, 0, 50);
    for (i = 0; i < m; i++) strcat(all, U(c[i].Text));
    printf("%s %s ->", want && strcmp(all, want) ? "??" : "ok", in);
    if (want && strcmp(all, want)) Bad++;
    for (i = 0; i < m; i++) printf(" [%s]", U(c[i].Text));
    if (want && strcmp(all, want)) printf("  wanted %s", want);
    m = Engine_Candidates(e, w, n, 0, e->Kind == ENGINE_PINYIN ? n : c[0].Length, k, 200);
    printf("  | %d:", m); for (i = 0; i < m && i < 8; i++) printf(" %s", U(k[i].Text));
    printf("  (%.1f ms)\n", (clock() - t) * 1000.0 / CLOCKS_PER_SEC);
}
static int Zh(const char *keys, WCHAR *o) /* zhuyin text to codes */
{
    WCHAR w[200], t[8]; int n = W(keys, w), i, a, b, c, d, m = 0, p = 0;
    while (p < n) {
        int best = 0; WCHAR code = 0;
        for (a = 0; a < 22; a++) for (b = 0; b < 4; b++) for (c = 0; c < 14; c++) for (d = 0; d < 5; d++) {
            WCHAR x = Engine_ZhuyinCode(a, b, c, d); int l = Engine_ZhuyinText(x, t);
            for (i = 0; i < l && p + i < n && t[i] == w[p + i]; i++);
            if (i == l && l > best) best = l, code = x;
        }
        if (!best) { p++; continue; }
        o[m++] = code; p += best;
    }
    o[m] = 0; return m;
}
int main(int argc, char **argv)
{
    ENGINE ja = Open(argv[1], "ja"), zh = Open(argv[1], "zh"), tw = Open(argv[1], "tw"), ko = Open(argv[1], "ko");
    Try(&ja, "わたしはがくせいです", "私は学生です");
    Try(&ja, "きょうはいいてんきですね", "今日はいい天気ですね");
    Try(&ja, "とうきょうとにすんでいます", "東京都に住んでいます");
    Try(&ja, "にほんごをべんきょうしています", "日本語を勉強しています");
    Try(&ja, "きしゃのきしゃがきしゃできしゃした", NULL);
    Try(&ja, "ありがとうございます", "ありがとうございます");
    Try(&ja, "しんぶんをよむ", "新聞を読む");
    Try(&ja, "ぱそこんでげーむをする", "パソコンでゲームをする");
    Try(&ja, "あしたのかいぎはなんじからですか", "明日の会議は何時からですか");
    Try(&ja, "はし", NULL); Try(&ja, "いぬ", "犬"); Try(&ja, "ねこがいる", "猫がいる"); Try(&ja, "おちゃをのみませんか", "お茶を飲みませんか"); Try(&ja, "へやをかたづける", "部屋を片付ける"); Try(&ja, "さくら", NULL);
    Try(&zh, "nihao", "你好"); Try(&zh, "woshixuesheng", "我是学生"); Try(&zh, "zhongguo", "中国");
    Try(&zh, "jintiantianqihenhao", "今天天气很好"); Try(&zh, "woxihuanchipingguo", "我喜欢吃苹果");
    Try(&zh, "nh", "你好"); Try(&zh, "xi'an", "西安"); Try(&zh, "zhongg", "中国"); Try(&zh, "nv'ren", "女人");
    Try(&zh, "beijingdaxue", "北京大学"); Try(&zh, "xiexie", "谢谢"); Try(&zh, "qqq???", NULL);
    {
        const char *t[][2] = { {"ㄋㄧˇㄏㄠˇ","你好"}, {"ㄨㄛˇㄕˋㄒㄩㄝˊㄕㄥ","我是學生"}, {"ㄊㄞˊㄨㄢ","台灣"},
            {"ㄐㄧㄣㄊㄧㄢㄊㄧㄢㄑㄧˋㄏㄣˇㄏㄠˇ","今天天氣很好"}, {"ㄉㄧㄢˋㄋㄠˇ","電腦"} };
        unsigned i; int m, j, n; WCHAR w[100]; ENGINE_CLAUSE c[50]; ENGINE_CANDIDATE k[60];
        for (i = 0; i < 5; i++) {
            char all[500] = ""; n = Zh(t[i][0], w); m = Engine_Convert(&tw, w, n, c, 0, 50);
            for (j = 0; j < m; j++) strcat(all, U(c[j].Text));
            if (strcmp(all, t[i][1])) Bad++;
            printf("%s %s -> %s (%d clauses)", strcmp(all, t[i][1]) ? "??" : "ok", t[i][0], all, m);
            m = Engine_Candidates(&tw, w, n, c[0].Start, c[0].Length, k, 60); printf(" |"); for (j = 0; j < m && j < 8; j++) printf(" %s", U(k[j].Text)); puts("");
        }
    }
    Try(&ko, "한국", NULL); Try(&ko, "가", NULL); Try(&ko, "ㅁ", NULL);
    {   /* learning */
        WCHAR a[50], b[50], s[100]; int n = W("はし", a);
        W("箸", b); Engine_Learn(&ja, a, n, b); Try(&ja, "はし", "箸");
        n = W("wangxiaoming", a); W("王小鸣", b); if (!Engine_Learn(&zh, a, n, b)) Bad++; Try(&zh, "wangxiaoming", "王小鸣"); Try(&zh, "woshiwangxiaoming", "我是王小鸣");
        n = W("zhongguorenmin", a); Engine_SpacePinyin(&zh, a, n, s, 100); puts(U(s));
    }
    {   /* resizing the first clause, and nonsense of every length */
        WCHAR a[200]; ENGINE_CLAUSE c[50]; ENGINE_CANDIDATE k[200]; int n = W("ここではきものをぬぐ", a), m, i, r; srand(1);
        c[0].Start = 0; c[0].Length = 3; m = Engine_Convert(&ja, a, n, c, 1, 50); for (i = 0; i < m; i++) printf("[%s]", U(c[i].Text)); puts("");
        for (r = 0; r < 300; r++) { ENGINE *e = r % 3 == 0 ? &ja : r % 3 == 1 ? &zh : &tw; n = 1 + rand() % 100;
            for (i = 0; i < n; i++) a[i] = e == &ja ? 0x3041 + rand() % 0x58 : e == &zh ? "abcdeghinouxz'"[rand() % 14] : Engine_ZhuyinCode(rand() % 22, rand() % 4, rand() % 14, rand() % 5);
            m = Engine_Convert(e, a, n, c, 0, 50); if (m < 1) Bad++; Engine_Candidates(e, a, n, 0, c[0].Length, k, 200); Engine_Learn(e, a, c[0].Length, c[0].Text); }
    }
    printf("%d wrong\n", Bad); return Bad != 0;
}
