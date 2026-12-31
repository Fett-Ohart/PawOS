/*
 * PROJECT:     PawOS Reader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Loose ends of PDFium's helper libraries: functions the linker asks for but the reader never uses
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Each of them would bring half of ICU or Abseil along.
 */

#include <stdlib.h>
#include <unicode/unistr.h>
#include <cstring.h>
#include <absl/container/internal/hashtablez_sampler.h>
#include <core/fpdfapi/edit/cpdf_fontsubsetter.h>
#include <core/fpdfapi/parser/cpdf_dictionary.h>
#include <core/fpdfapi/parser/cpdf_document.h>
#include <core/fpdfapi/parser/cpdf_stream.h>

U_CAPI void U_EXPORT2 u_charsToUChars(const char *from, UChar *to, int32_t length)
{
    for (; length > 0; length--)
        *to++ = (unsigned char)*from++;
}

U_CAPI char U_EXPORT2 uprv_asciitolower(char c)
{
    return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c;
}

U_NAMESPACE_BEGIN
UnicodeString &UnicodeString::setTo(UBool, ConstChar16Ptr, int32_t)
{
    abort();
}
U_NAMESPACE_END

/* statistics about hash tables */
namespace absl::container_internal
{
HashtablezInfoHandle ForcedTrySample(const HashtableTypeInfo &)
{
    return HashtablezInfoHandle(nullptr);
}
}

/* Saving can leave unused letters out of fonts that were put in, with HarfBuzz. The reader puts no fonts in */
CPDF_FontSubsetter::CPDF_FontSubsetter(CPDF_Document *doc) : doc_(doc) {}
CPDF_FontSubsetter::~CPDF_FontSubsetter() = default;
CPDF_FontSubsetter::SubsetCandidate::~SubsetCandidate() = default;

std::map<uint32_t, RetainPtr<const CPDF_Object>> CPDF_FontSubsetter::GenerateObjectOverrides(pdfium::span<const uint32_t>)
{
    return {};
}
