#!/usr/bin/env python3
"""Copies the parts of PDFium the reader uses into ./pdfium.

1. Get PDFium (github.com/chromium/pdfium, a chromium/NNNN branch) and, at the versions its DEPS file names: abseil-cpp,
   dragonbox, fast_float, freetype, highway and icu (each in a folder of that name, all in one folder).
2.    python3 take_pdfium.py prepare PDFIUM PARTS
   links the parts into PDFium, makes our small changes and writes files.cmake with everything that might be needed.
3. Put a link to PDFIUM where ./pdfium is, build "programs" with -DPAWOS_MAP=1.
4. Remove that link, and
      python3 take_pdfium.py take PDFIUM BUILD
   copies only what ended up in pawread.exe, with the headers it needs and every licence.
"""
import os, re, shutil, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
what, src, other = sys.argv[1], os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])


def write_list(folder, files):
    with open(os.path.join(folder, 'files.cmake'), 'w') as f:
        f.write('# Written by take_pdfium.py\nset(PDFIUM_SOURCE\n    ' + '\n    '.join(files) + ')\n')


def prepare():
    os.chdir(src)
    for part, place in (('abseil-cpp', 'abseil-cpp'), ('icu', 'icu'), ('dragonbox', 'dragonbox/src'),
                        ('fast_float', 'fast_float/src'), ('freetype', 'freetype/src'), ('highway', 'highway/src')):
        if not os.path.exists('third_party/' + place):
            os.symlink(os.path.join(other, part), 'third_party/' + place)
    os.makedirs('build', exist_ok=True)
    shutil.copy(os.path.join(here, 'pdfium_build_config.h'), 'build/build_config.h')
    os.makedirs('third_party/zlib', exist_ok=True)
    open('third_party/zlib/zlib.h', 'w').write('#include <zlib.h>\n')
    # GCC on Windows has no posix_memalign
    for name in ('core/fxcrt/fx_memory.cpp', 'core/fxcrt/fx_memory.h'):
        text = open(name).read()
        open(name, 'w').write(text.replace('#if defined(COMPILER_MSVC)\n   ptr', '#if BUILDFLAG(IS_WIN)\n   ptr')
                              .replace('#if defined(COMPILER_MSVC)\n  ptr', '#if BUILDFLAG(IS_WIN)\n  ptr')
                              .replace('#if defined(COMPILER_MSVC)\n  _aligned', '#if BUILDFLAG(IS_WIN)\n  _aligned'))
    # libjpeg 9 starts with 8/8 where libjpeg-turbo has 1/1
    name = 'core/fxcodec/jpeg/libjpeg_scanline_decoder.cpp'
    text = open(name).read()
    if 'scale_num' not in text:
        line = '  common_.cinfo.scale_denom = scale_denom_;\n'
        assert line in text
        open(name, 'w').write(text.replace(line, '  common_.cinfo.scale_num = 1;  // PawOS: libjpeg 9\n' + line))
    leave_out = re.compile(
        r'unittest|embeddertest|test_support|/skia/|/android/|/apple/|/linux/|posix|_pa\.cpp|/brotli/|/tiff/|/gif/|/png/|'
        r'/bmp/|rust|progressive_decoder|codec_memory|fontations|libjpeg_jpeg_context|cfx_memorystream|/css/|libyuv|'
        r'mapped_data_bytes|scoped_locale|fake_time_test|/fpdfxfa/|_test\.c|testing|fuzz|test_with|cpdf_fontsubsetter|'
        r'cpdf_creator|fpdf_save')
    files = []
    for top in ('core', 'fpdfsdk'):
        for d, _, names in os.walk(top):
            files += [d + '/' + n for n in sorted(names) if n.endswith(('.cpp', '.cc', '.c')) and not leave_out.search(d + '/' + n)]
    files += ['fxjs/cjs_event_context_stub.cpp', 'fxjs/cjs_runtimestub.cpp', 'fxjs/ijs_runtime.cpp']
    for m in re.findall(r'"((?://third_party/)?[\w/.\-]+\.(?:c|cc|cpp))"', open('third_party/BUILD.gn').read()):
        p = m[2:] if m.startswith('//') else 'third_party/' + m
        if not re.search(r'tiff|fttype1|libyuv', p) and os.path.exists(p) and p not in files:
            files.append(p)
    files += ['third_party/icu/source/common/%s.cpp' % n for n in (
        'uchar', 'ubidi', 'ubidiln', 'ubidiwrt', 'ubidi_props', 'utrie2', 'ucptrie', 'cmemory', 'utf_impl', 'ucase', 'ustring')]
    files += ['third_party/abseil-cpp/absl/%s.cc' % n for n in (
        'container/internal/raw_hash_set', 'hash/internal/hash', 'hash/internal/city',
        'base/internal/raw_logging')]
    write_list(src, files)


def take():
    out = os.path.join(here, 'pdfium')
    if os.path.islink(out):
        sys.exit('Remove the link ' + out + ' first')
    shutil.rmtree(out, ignore_errors=True)
    linked = set(re.findall(r'libpdfium\.a\(([^)]+)\.obj\)', open(os.path.join(other, 'pawread.map')).read()))
    link = re.search(r'^set\(PDFIUM_SOURCE\n(.*)\)', open(os.path.join(src, 'files.cmake')).read(), re.S | re.M)
    code = [f for f in link.group(1).split() if os.path.basename(f) in linked]
    # ninja knows which headers each of them read. The links make some paths look as if they were elsewhere
    roots = [(os.path.realpath(src), '')]
    for place in ('abseil-cpp', 'icu', 'dragonbox/src', 'fast_float/src', 'freetype/src', 'highway/src'):
        roots.append((os.path.realpath(os.path.join(src, 'third_party', place)), 'third_party/' + place + '/'))
    used = set(code)
    mine = False
    for line in subprocess.check_output(['ninja', '-C', other, '-t', 'deps'], text=True).splitlines():
        if line and not line.startswith(' '):
            name = line.split(':')[0]
            mine = 'pdfium.dir/' in name and any(name.endswith('/' + c + '.obj') for c in code)
        elif mine and line.strip():
            real = os.path.join(other, line.strip())
            if '/3rdparty/pdfium/' in real:     # through the link that is gone by now
                real = os.path.join(src, real.split('/3rdparty/pdfium/', 1)[1])
            real = os.path.realpath(real)
            for root, place in roots:
                if real.startswith(root + '/'):
                    used.add(os.path.normpath(place + real[len(root) + 1:]))
    used |= {'public/' + n for n in os.listdir(os.path.join(src, 'public')) if n.endswith('.h') and n in (
        'fpdfview.h', 'fpdf_text.h', 'fpdf_doc.h', 'fpdf_formfill.h', 'fpdf_annot.h')}
    # licences: every folder on the way to a used file
    folders = set()
    for f in list(used):
        d = os.path.dirname(f)
        while True:
            folders.add(d)
            if not d:
                break
            d = os.path.dirname(d)
    for d in folders:
        for n in os.listdir(os.path.join(src, d)):
            if re.match(r'(LICEN[SC]E(?!.*APACHE$)|COPYING|AUTHORS|FTL|NOTICE|README\.pdfium)', n, re.I) and os.path.isfile(os.path.join(src, d, n)):
                used.add(os.path.join(d, n))
    for f in used:
        os.makedirs(os.path.dirname(os.path.join(out, f)), exist_ok=True)
        shutil.copyfile(os.path.join(src, f), os.path.join(out, f))
    write_list(out, code)
    print(len(code), 'code files,', len(used), 'files')


{'prepare': prepare, 'take': take}[what]()
