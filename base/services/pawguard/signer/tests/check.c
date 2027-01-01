/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tries sign.c on Linux. check TIME question...   prints who signed it (TIME 0 = now)
 *                                      check -f ROUNDS question...   breaks them in many ways
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../sign.h"

int mbedtls_hardclock_poll(void *a, unsigned char *b, size_t c, size_t *d) { return -1; }
int mbedtls_platform_entropy_poll(void *a, unsigned char *b, size_t c, size_t *d) { return -1; }

/* In memory of exactly that size, so that reading too far is noticed */
static int
Try(const unsigned char *Data, size_t Size, long long Now)
{
    unsigned char *Message;
    SIGN_ASK Ask;
    int Maker;

    memcpy(&Ask, Data, sizeof(Ask));
    Ask.Size = Size - sizeof(Ask);
    Message = malloc(Ask.Size);
    memcpy(Message, Data + sizeof(Ask), Ask.Size);
    Maker = SignFindMaker(&Ask, Message, Now);
    free(Message);
    return Maker;
}

int
main(int argc, char **argv)
{
    int bBreak = argc > 3 && !strcmp(argv[1], "-f"), i, Rounds = bBreak ? atoi(argv[2]) : 0, r, k;
    long long Now = bBreak || !atoll(argv[1]) ? time(NULL) : atoll(argv[1]);

    for (i = bBreak ? 3 : 2; i < argc; i++)
    {
        unsigned char *Data, *Copy;
        int Maker, Same = 0;
        size_t Size, Cut;
        FILE *f = fopen(argv[i], "rb");

        if (!f)
            return 1;
        fseek(f, 0, SEEK_END);
        Size = ftell(f);
        rewind(f);
        Data = malloc(Size);
        Copy = malloc(Size);
        if (fread(Data, 1, Size, f) != Size || Size < sizeof(SIGN_ASK))
            return 1;
        fclose(f);

        Maker = Try(Data, Size, Now);
        printf("%s: %s\n", strrchr(argv[i], '/') ? strrchr(argv[i], '/') + 1 : argv[i],
               Maker < 0 ? "nobody" : SignMakers[Maker].Name);
        for (r = 0; r < Rounds; r++)
        {
            memcpy(Copy, Data, Size);
            Cut = Size;
            for (k = rand() % 3; k >= 0; k--)
                Copy[sizeof(SIGN_ASK) + rand() % (Size - sizeof(SIGN_ASK))] ^= rand() % 4 ? 1 << rand() % 8 : rand();
            if (rand() % 8 == 0)
                Cut = sizeof(SIGN_ASK) + rand() % (Size - sizeof(SIGN_ASK));
            Same += Try(Copy, Cut, Now) >= 0;
        }
        /* Some bytes don't matter: a certificate that isn't needed, the attributes that nobody signed */
        if (Rounds)
            printf("  broken %d times, still counted %d times\n", Rounds, Same);
        /* Another file must never pass */
        for (r = 0; r < 52; r++)
        {
            memcpy(Copy, Data, Size);
            Copy[8 + r] ^= 1;
            if (r < 20 ? 0 : Maker >= 0 && Try(Copy, Size, Now) >= 0)
                Same = -1;
        }
        memset(Copy, 0, sizeof(SIGN_ASK));
        if (Try(Copy, Size, Now) >= 0)
            printf("  WRONG: counted for another file\n");
        free(Data);
        free(Copy);
    }
    return 0;
}
