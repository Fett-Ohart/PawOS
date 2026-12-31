#pragma once
#include <stddef.h>

#define MATCH_IGNORE_CASE   1
#define MATCH_PATTERN       2
#define MATCH_AT_START      4
#define MATCH_AT_END        8

int MatchLine(const char *What, const char *Line, size_t Length, int Flags);
int LooksLikePattern(const char *What);
void PlainString(char *What);
