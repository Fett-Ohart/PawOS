#!/usr/bin/env python3
"""Makes the dictionaries of PawOS's typing helper (dict/*.dic) from open word lists.

Usage: make_dicts.py MOZC_DICTIONARY_OSS LIBGOOGLEPINYIN_DATA LIBCHEWING_DATA LIBHANGUL_HANJA OUTDIR [jpct]
Needs numpy. Where the lists come from and their licences: README.md. The format: engine.h
"""
import collections
import glob
import math
import os
import struct
import sys
import zlib

import numpy as np

BLOCK = 16
KIND_JA, KIND_ZH, KIND_TW, KIND_KO = 1, 2, 3, 4
V_HIRAGANA, V_KATAKANA = 0xFF, 0xFE


def write_dic(path, kind, entries, matrix=None, pairs=None, extra=b'', keycolumns=True):
    """entries: {key bytes: [(pair, cost 0..255, value str or V_*)]}"""
    keys = sorted(entries)
    index, blob = [], bytearray()
    for i, k in enumerate(keys):
        if i % BLOCK == 0:
            index.append(len(blob))
            prev = b''
        lcp = 0
        while lcp < min(len(prev), len(k)) and prev[lcp] == k[lcp]:
            lcp += 1
        rest = k[lcp:]
        vals = sorted(entries[k], key=lambda e: e[1])[:255]
        assert len(rest) < 256
        blob += bytes((lcp, len(rest))) + rest + bytes((len(vals),))
        for pair, cost, value in vals:
            blob += struct.pack('<HB', pair, cost)
            if isinstance(value, int):
                blob.append(value)
            else:
                v = value.encode('utf-16-le')
                assert 0 < len(v) // 2 < 0xF0, value
                blob.append(len(v) // 2)
                blob += v
        prev = k
    n = 0 if matrix is None else matrix.shape[0]
    idx = struct.pack('<%dI' % len(index), *index)
    prs = b''.join(struct.pack('<HH', *p) for p in (pairs or []))
    mtx = b'' if matrix is None else matrix.tobytes()
    head = 64
    off, parts = [], []
    pos = head
    for part in (idx, prs, extra, mtx, bytes(blob)):
        part += b'\0' * (-len(part) % 8)
        off.append(pos)
        parts.append(part)
        pos += len(part)
    h = struct.pack('<4s15I', b'PAWD', 1, kind, len(keys), len(index), off[0], off[1],
                    len(pairs or []), off[2], len(extra), off[3], n, off[4], len(blob), pos, 0)
    with open(path, 'wb') as f:
        f.write(h + b''.join(parts))
    print('%s: %d keys, %d words, %.1f MB' % (path, len(keys), sum(map(len, entries.values())), pos / 1e6))


def japanese(src, out, keep):
    raw = open(os.path.join(src, 'connection.deflate'), 'rb').read()
    try:
        text = zlib.decompress(raw)
    except zlib.error:
        text = zlib.decompress(raw, -15)
    first, rest = text.split(b'\n', 1)
    n = int(first.split()[0])
    conn = np.array(rest.split(), dtype=np.int32)[:n * n].reshape(n, n)
    words = []
    for name in sorted(glob.glob(os.path.join(src, 'dictionary0*.txt'))):
        for line in open(name, encoding='utf-8'):
            parts = line.rstrip('\n').split('\t')
            if len(parts) != 5:
                continue  # a misspelling that Mozc corrects
            key, lid, rid, cost, value = parts
            code = bytearray()
            for c in key:
                o = ord(c)
                if 0x3041 <= o <= 0x3096:
                    code.append(o - 0x3040)
                elif c == 'ー':
                    code.append(0x60)
                else:
                    break
            else:
                if len(key) <= 20 and len(value) < 60:
                    words.append((bytes(code), int(lid), int(rid), int(cost), value, key))
    words.sort(key=lambda w: w[3])
    total = len(words)
    # The rare rest: mostly long names. A long word needs a better reason to stay than a short one
    limit = sorted(w[3] + 150 * max(0, len(w[5]) - 6) for w in words)[int(total * keep) - 1]
    words = [w for w in words if w[3] + 150 * max(0, len(w[5]) - 6) <= limit]
    ids = sorted({0, 1837} | {w[1] for w in words} | {w[2] for w in words})
    new = {o: i for i, o in enumerate(ids)}
    sub = conn[np.ix_(ids, ids)]
    sub = np.minimum((sub + 32) // 64, 255).astype(np.uint8)
    pairs, plist = {}, []
    entries = collections.defaultdict(list)
    seen = set()

    def pair(l, r):
        p = (new[l], new[r])
        if p not in pairs:
            pairs[p] = len(plist)
            plist.append(p)
        return pairs[p]
    pair(1837, 1837)  # number 0: a word that nobody knows
    for code, lid, rid, cost, value, key in words:
        kata = ''.join(chr(ord(c) + 0x60) if c != 'ー' else c for c in key)
        v = V_HIRAGANA if value == key else V_KATAKANA if value == kata else value
        if (code, lid, rid, v) in seen:
            continue
        seen.add((code, lid, rid, v))
        entries[code].append((pair(lid, rid), min(255, max(0, (cost + 32) // 64)), v))
    assert len(plist) < 65536
    # Which classes lean on the word before them (particles, endings)? Those stay in its clause
    names = {}
    for line in open(os.path.join(src, 'id.def'), encoding='utf-8'):
        i, name = line.rstrip('\n').split(' ', 1)
        names[int(i)] = name
    lean = ('助詞', '助動詞', '名詞,接尾', '動詞,接尾', '動詞,非自立', '形容詞,接尾', '形容詞,非自立',
            '名詞,非自立,助動詞語幹', '名詞,特殊')
    extra = bytes(1 if names.get(i, '').startswith(lean) else
                  2 if names.get(i, '').startswith('接頭詞') else 0 for i in ids)
    write_dic(out, KIND_JA, entries, sub, plist, extra)
    print('   kept %d of %d words, %d classes' % (len(words), total, len(ids)))


INITIALS = ['', 'b', 'p', 'm', 'f', 'd', 't', 'n', 'l', 'g', 'k', 'h', 'j', 'q', 'x', 'zh', 'ch',
            'sh', 'r', 'z', 'c', 's', 'y', 'w']


def split_pinyin(s):
    for i in sorted(INITIALS, key=len, reverse=True):
        if s.startswith(i):
            return INITIALS.index(i), s[len(i):]


def cost_of(freq, total):
    # 10 steps for each factor of e, so that sums of costs are products of chances
    return min(250, int(round(-math.log(max(freq, 1e-3) / total) * 10)))


def abbreviations(words):
    """'nh' for 你好: the first letters of the syllables, only the most common words"""
    short = collections.defaultdict(list)
    for first, cost, value in words:
        if 2 <= len(first) <= 6:
            short[b'\xF0' + bytes(first)].append((0, cost, value))
    return {k: sorted(v, key=lambda e: e[1])[:24] for k, v in short.items()}


def chinese(src, out):
    text = open(os.path.join(src, 'rawdict_utf16_65105_freq.txt'), 'rb').read().decode('utf-16')
    rows = []
    for line in text.splitlines():
        p = line.split()
        rows.append((p[0], float(p[1]), p[3:]))
    # "nv" and "lv" are how everybody types nü and lü; the list has "nve" the same way
    syll = sorted({s for r in rows for s in r[2]})
    finals = sorted({split_pinyin(s)[1] for s in syll})
    total = sum(r[1] for r in rows)
    entries, shorts = collections.defaultdict(list), []
    for word, freq, spelling in rows:
        parts = [split_pinyin(s) for s in spelling]
        code = bytes(b for i, f in parts for b in (i + 1, finals.index(f) + 1))
        entries[code].append((0, cost_of(freq, total), word))
        shorts.append(([i + 1 for i, f in parts], cost_of(freq, total), word))
    for k, v in abbreviations(shorts).items():
        entries[k] = v
    # the engine needs to know which syllables there are: "zhong\0" with its two bytes in front
    extra = b''.join(bytes((split_pinyin(s)[0] + 1, finals.index(split_pinyin(s)[1]) + 1)) +
                     s.encode() + b'\0' for s in syll) + b'\0\0'
    write_dic(out, KIND_ZH, entries, extra=extra)
    print('   %d syllables' % len(syll))


ZH_I = 'ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ'
ZH_M = 'ㄧㄨㄩ'
ZH_F = 'ㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦ'
ZH_T = '˙ˊˇˋ'


def zhuyin(s):
    """Two bytes for a syllable; engine.c has the same sum"""
    i = m = f = t = 0
    for c in s:
        if c in ZH_I:
            i = ZH_I.index(c) + 1
        elif c in ZH_M:
            m = ZH_M.index(c) + 1
        elif c in ZH_F:
            f = ZH_F.index(c) + 1
        elif c in ZH_T:
            t = ZH_T.index(c) + 1
        else:
            return None
    return bytes((i * 4 + m + 1, f * 5 + t + 1))


def taiwanese(src, out):
    rows, seen = [], set()
    for name in ('tsi.src', 'word.src'):
        for line in open(os.path.join(src, name), encoding='utf-8'):
            p = line.split()
            if len(p) < 3 or line.startswith('#'):
                continue
            codes = [zhuyin(s) for s in p[2:]]
            if None in codes or len(codes) != len(p[0]) or p[0][0] in ZH_I + ZH_M + ZH_F + ZH_T:
                continue
            code = b''.join(codes)
            if (code, p[0]) not in seen:
                seen.add((code, p[0]))
                rows.append((code, float(p[1]) + (0.5 if len(p[0]) > 1 else 0.05), p[0]))
    total = sum(r[1] for r in rows)
    entries = collections.defaultdict(list)
    for code, freq, word in rows:
        entries[code].append((0, cost_of(freq, total), word))
    write_dic(out, KIND_TW, entries)


def korean(src, out):
    freq = {}
    for line in open(os.path.join(src, 'freq-hanja.txt'), encoding='utf-8'):
        p = line.rstrip('\n').split(':')
        if len(p) >= 2 and p[-1].strip().isdigit():
            freq[p[-2]] = max(freq.get(p[-2], 0), int(p[-1]))
    wordfreq = {}
    for line in open(os.path.join(src, 'freq-hanjaeo.txt'), encoding='utf-8'):
        p = line.rstrip('\n').split(':')
        if len(p) >= 2 and p[-1].strip().isdigit():
            wordfreq[p[-2]] = max(wordfreq.get(p[-2], 0), int(p[-1]) % 1000000)
    entries = collections.defaultdict(list)
    for line in open(os.path.join(src, 'hanja.txt'), encoding='utf-8'):
        if line.startswith('#') or ':' not in line:
            continue
        key, value, gloss = line.rstrip('\n').split(':', 2)
        if not all(0xAC00 <= ord(c) <= 0xD7A3 for c in key) or len(key) > 6:
            continue
        code = b''.join(struct.pack('>H', ord(c)) for c in key)
        if len(key) == 1:
            f = freq.get(value, 0)
            text = value + ('\t' + gloss[:40] if gloss else '')
        else:
            f = wordfreq.get(value, 0)
            if not f and len(key) > 2:
                continue
            text = value
        entries[code].append((0, 250 - min(249, int(math.log(f + 1) * 16)), text))
    # the signs that Korean keyboards get with a consonant and the Hanja key
    for line in open(os.path.join(src, 'mssymbol.txt'), encoding='utf-8'):
        if line.startswith('#') or line.count(':') < 2:
            continue
        key, value, gloss = line.rstrip('\n').split(':', 2)
        if len(key) == 1 and value:
            entries[struct.pack('>H', ord(key))].append((0, min(249, len(entries[struct.pack('>H', ord(key))])), value))
    write_dic(out, KIND_KO, entries)


def main():
    ja, zh, tw, ko, out = sys.argv[1:6]
    keep = float(sys.argv[6]) if len(sys.argv) > 6 else 0.6
    chinese(zh, os.path.join(out, 'pawime_zh.dic'))
    taiwanese(tw, os.path.join(out, 'pawime_tw.dic'))
    korean(ko, os.path.join(out, 'pawime_ko.dic'))
    japanese(ja, os.path.join(out, 'pawime_ja.dic'), keep)


main()
