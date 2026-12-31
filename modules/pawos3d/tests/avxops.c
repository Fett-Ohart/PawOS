/* avxops.c : the same sums with many AVX2 instructions, one checksum each. Run it on two machines and compare:
 * a line that differs is an instruction that one of them (or an emulator) gets wrong. GPL-2.0-or-later. -mavx2 -mfma -mf16c -mbmi2 */
#include <immintrin.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static __m256i ri(void) { uint64_t v[4]; for (int i = 0; i < 4; i++) v[i] = rnd(); return _mm256_loadu_si256((void *)v); }
static __m256 rf(void) { float v[8]; for (int i = 0; i < 8; i++) v[i] = (float)((int)(rnd() >> 40) - 8000000) / 1000.f; return _mm256_loadu_ps(v); }
static int table[4096];
static uint64_t hash; static void add(__m256i v) { uint64_t x[4]; _mm256_storeu_si256((void *)x, v); for (int i = 0; i < 4; i++) hash = (hash ^ x[i]) * 0x100000001b3ull, hash ^= hash >> 29; }
#define I(e) ({ __m256i r_ = (e); r_; })
#define F(e) _mm256_castps_si256(e)
#define T(name, e) do { hash = 1469598103934665603ull; seed = 88172645463325252ull; for (int n = 0; n < 2000; n++) { \
    __m256i a = ri(), b = ri(), c = ri(); __m256 x = rf(), y = rf(), z = rf(); (void)a; (void)b; (void)c; (void)x; (void)y; (void)z; \
    __asm__ volatile("" : "+x"(a), "+x"(b), "+x"(c)); __asm__ volatile("" : "+x"(x), "+x"(y), "+x"(z)); add(e); } \
    printf("%-12s %016llx\n", name, (unsigned long long)hash); } while (0)
#define T2(n, f) T(#n, _mm256_##f(a, b))
#define P2(n, f) T(#n, F(_mm256_##f(x, y)))
int main(void)
{
    for (int i = 0; i < 4096; i++) table[i] = (int)rnd();
    T2(paddd, add_epi32); T2(paddw, add_epi16); T2(psubd, sub_epi32); T2(pmulld, mullo_epi32); T2(pmullw, mullo_epi16); T2(pmulhuw, mulhi_epu16);
    T2(pmulhw, mulhi_epi16); T2(pmulhrsw, mulhrs_epi16); T2(pmaddwd, madd_epi16); T2(pmaddubsw, maddubs_epi16); T2(pmuludq, mul_epu32); T2(pmuldq, mul_epi32);
    T2(pminsd, min_epi32); T2(pmaxsd, max_epi32); T2(pminud, min_epu32); T2(pmaxud, max_epu32); T2(pminuw, min_epu16); T2(pmaxuw, max_epu16); T2(pminsw, min_epi16); T2(pmaxsw, max_epi16); T2(pminub, min_epu8);
    T2(packusdw, packus_epi32); T2(packuswb, packus_epi16); T2(packssdw, packs_epi32); T2(packsswb, packs_epi16);
    T2(punpckldq, unpacklo_epi32); T2(punpckhdq, unpackhi_epi32); T2(punpcklwd, unpacklo_epi16); T2(punpckhwd, unpackhi_epi16); T2(punpcklbw, unpacklo_epi8); T2(punpckhbw, unpackhi_epi8); T2(punpcklqdq, unpacklo_epi64); T2(punpckhqdq, unpackhi_epi64);
    T2(pshufb, shuffle_epi8); T2(pcmpeqd, cmpeq_epi32); T2(pcmpgtd, cmpgt_epi32); T2(pcmpgtw, cmpgt_epi16); T2(pcmpgtq, cmpgt_epi64); T2(psadbw, sad_epu8); T2(pavgw, avg_epu16); T2(pavgb, avg_epu8); T2(paddusw, adds_epu16); T2(psubusw, subs_epu16); T2(phaddd, hadd_epi32); T2(phaddw, hadd_epi16); T2(psignd, sign_epi32); T2(pandn, andnot_si256);
    T("psrld16", _mm256_srli_epi32(a, 16)); T("psrad", _mm256_srai_epi32(a, 5)); T("pslld", _mm256_slli_epi32(a, 7)); T("psrlw8", _mm256_srli_epi16(a, 8)); T("psraw15", _mm256_srai_epi16(a, 15)); T("psllw", _mm256_slli_epi16(a, 3)); T("psrldq", _mm256_srli_si256(a, 5)); T("pslldq", _mm256_slli_si256(a, 3)); T("psrlq", _mm256_srli_epi64(a, 11));
    T("psrlvd", _mm256_srlv_epi32(a, _mm256_and_si256(b, _mm256_set1_epi32(63)))); T("psllvd", _mm256_sllv_epi32(a, _mm256_and_si256(b, _mm256_set1_epi32(63)))); T("psravd", _mm256_srav_epi32(a, _mm256_and_si256(b, _mm256_set1_epi32(63)))); T("psrld.x", _mm256_srl_epi32(a, _mm_set1_epi64x(9)));
    T("vperm2i128", _mm256_permute2x128_si256(a, b, 0x31)); T("vperm2i128b", _mm256_permute2x128_si256(a, b, 0x20)); T("vperm2i128z", _mm256_permute2x128_si256(a, b, 0x81)); T("vinserti128", _mm256_inserti128_si256(a, _mm256_castsi256_si128(b), 1)); T("vextracti128", _mm256_zextsi128_si256(_mm256_extracti128_si256(a, 1)));
    T("vpermq", _mm256_permute4x64_epi64(a, 0xd8)); T("vpermd", _mm256_permutevar8x32_epi32(a, b)); T("vpermps", F(_mm256_permutevar8x32_ps(x, b))); T("vpermilps", F(_mm256_permute_ps(x, 0x1b))); T("vpermilps.v", F(_mm256_permutevar_ps(x, b)));
    T("pblendw", _mm256_blend_epi16(a, b, 0xaa)); T("pblendd", _mm256_blend_epi32(a, b, 0x5a)); T("pblendvb", _mm256_blendv_epi8(a, b, c)); T("blendvps", F(_mm256_blendv_ps(x, y, _mm256_castsi256_ps(c)))); T("palignr", _mm256_alignr_epi8(a, b, 7)); T("palignr20", _mm256_alignr_epi8(a, b, 20)); T("pshufd", _mm256_shuffle_epi32(a, 0x39)); T("pshuflw", _mm256_shufflelo_epi16(a, 0x39)); T("pshufhw", _mm256_shufflehi_epi16(a, 0x4e)); T("shufps", F(_mm256_shuffle_ps(x, y, 0x9c)));
    T("pmovzxbd", _mm256_cvtepu8_epi32(_mm256_castsi256_si128(a))); T("pmovzxbw", _mm256_cvtepu8_epi16(_mm256_castsi256_si128(a))); T("pmovzxwd", _mm256_cvtepu16_epi32(_mm256_castsi256_si128(a))); T("pmovsxwd", _mm256_cvtepi16_epi32(_mm256_castsi256_si128(a))); T("pmovsxdq", _mm256_cvtepi32_epi64(_mm256_castsi256_si128(a))); T("pmovsxbw", _mm256_cvtepi8_epi16(_mm256_castsi256_si128(a)));
    T("pbroadcastw", _mm256_broadcastw_epi16(_mm256_castsi256_si128(a))); T("pbroadcastd", _mm256_broadcastd_epi32(_mm256_castsi256_si128(a))); T("pbroadcastb", _mm256_broadcastb_epi8(_mm256_castsi256_si128(a))); T("vbroadcastss", F(_mm256_broadcastss_ps(_mm256_castps256_ps128(x)))); T("pbroadcastq", _mm256_broadcastq_epi64(_mm256_castsi256_si128(a)));
    P2(addps, add_ps); P2(subps, sub_ps); P2(mulps, mul_ps); P2(divps, div_ps); P2(minps, min_ps); P2(maxps, max_ps); P2(andps, and_ps); P2(xorps, xor_ps); P2(haddps, hadd_ps); P2(unpcklps, unpacklo_ps); P2(unpckhps, unpackhi_ps);
    T("vfmadd", F(_mm256_fmadd_ps(x, y, z))); T("vfnmadd", F(_mm256_fnmadd_ps(x, y, z))); T("vfmsub", F(_mm256_fmsub_ps(x, y, z))); T("sqrtps", F(_mm256_sqrt_ps(_mm256_mul_ps(x, x))));
    T("roundps", F(_mm256_floor_ps(x))); T("ceilps", F(_mm256_ceil_ps(x))); T("cvttps2dq", _mm256_cvttps_epi32(x)); T("cvtps2dq", _mm256_cvtps_epi32(x)); T("cvtdq2ps", F(_mm256_cvtepi32_ps(a))); T("cmpltps", F(_mm256_cmp_ps(x, y, _CMP_LT_OQ))); T("cmpnltps", F(_mm256_cmp_ps(x, y, _CMP_NLT_UQ)));
    T("cvtps2ph", _mm256_zextsi128_si256(_mm256_cvtps_ph(x, 4))); T("cvtph2ps", F(_mm256_cvtph_ps(_mm256_castsi256_si128(_mm256_and_si256(a, _mm256_set1_epi16(0x3bff))))));
    T("gatherdd", _mm256_i32gather_epi32(table, _mm256_and_si256(a, _mm256_set1_epi32(4095)), 4)); T("gatherdps", F(_mm256_i32gather_ps((float *)table, _mm256_and_si256(a, _mm256_set1_epi32(4095)), 4))); T("gatherqd", _mm256_zextsi128_si256(_mm256_i64gather_epi32(table, _mm256_and_si256(a, _mm256_set1_epi64x(4095)), 4))); T("gatherdq", _mm256_i32gather_epi64((long long *)table, _mm_and_si128(_mm256_castsi256_si128(a), _mm_set1_epi32(2047)), 4));
    T("maskload", _mm256_maskload_epi32(table + (n & 1023), a)); T("movmsk", _mm256_set1_epi32(_mm256_movemask_epi8(a))); T("movmskps", _mm256_set1_epi32(_mm256_movemask_ps(_mm256_castsi256_ps(a)))); T("ptest", _mm256_set1_epi32(_mm256_testz_si256(_mm256_and_si256(a, _mm256_slli_epi32(c, 25)), b))); T("movddup", _mm256_castpd_si256(_mm256_movedup_pd(_mm256_castsi256_pd(a)))); T("movshdup", F(_mm256_movehdup_ps(x))); T("mpsadbw", _mm256_mpsadbw_epu8(a, b, 5));
    T("pdep", _mm256_set1_epi64x(_pdep_u64(_mm256_extract_epi64(a, 0), _mm256_extract_epi64(b, 1)))); T("pext", _mm256_set1_epi64x(_pext_u64(_mm256_extract_epi64(a, 2), _mm256_extract_epi64(b, 3))));
    T("rcpps~", _mm256_srli_epi32(F(_mm256_rcp_ps(x)), 14)); T("rsqrtps~", _mm256_srli_epi32(F(_mm256_rsqrt_ps(_mm256_mul_ps(x, x))), 14));
    return 0;
}
