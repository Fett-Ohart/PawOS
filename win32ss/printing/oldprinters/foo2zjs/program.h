/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets foo2zjs' ten programs live in one: every one gets names of its own, and pages without a pipe
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * The files in src are as Rick Richardson left them, but for reading CUPS raster, which is cut out.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../jbig/jbig.h"
#include "pages.h"

/* The pages come from driver.cc, and the result goes there */
#undef stdin
#undef stdout
#undef getc
#undef ungetc
#define stdin           FooInput
#define stdout          FooOutput
#define getc            FooGetc
#define ungetc          FooUngetc
#define fread           FooRead
/* No surprises from the outside. The one Linux part tells the printer the name of the PC */
#undef linux
#define getenv(name)    ((char *)NULL)
#define getopt          FooGetopt
#define optarg          FooOptArg
#define optind          FooOptInd
#define fscanf          FooScan
#define exit            FooExit

#define JOIN2(a, b)     a##_##b
#define JOIN(a, b)      JOIN2(a, b)
#define OWN(name)       JOIN(PROGRAM, name)

#define AllIsBlack              OWN(AllIsBlack)
#define BihH                    OWN(BihH)
#define BihW                    OWN(BihW)
#define BlackClears             OWN(BlackClears)
#define BlackOnes               OWN(BlackOnes)
#define Bpp                     OWN(Bpp)
#define CMYK_Offset             OWN(CMYK_Offset)
#define Color2Mono              OWN(Color2Mono)
#define ColorAdjust             OWN(ColorAdjust)
#define Compressed              OWN(Compressed)
#define Copies                  OWN(Copies)
#define Debug                   OWN(Debug)
#define Dots                    OWN(Dots)
#define Duplex                  OWN(Duplex)
#define DuplexPause             OWN(DuplexPause)
#define EconoMode               OWN(EconoMode)
#define EvenPages               OWN(EvenPages)
#define ExtraPad                OWN(ExtraPad)
#define Filename                OWN(Filename)
#define IsCUPS                  OWN(IsCUPS)
#define JbgOptions              OWN(JbgOptions)
#define LogicalClip             OWN(LogicalClip)
#define LogicalOffsetX          OWN(LogicalOffsetX)
#define LogicalOffsetY          OWN(LogicalOffsetY)
#define LowerRightX             OWN(LowerRightX)
#define LowerRightY             OWN(LowerRightY)
#define MediaCode               OWN(MediaCode)
#define MediaStr                OWN(MediaStr)
#define Mirror                  OWN(Mirror)
#define Mirror1                 OWN(Mirror1)
#define Mirror2                 OWN(Mirror2)
#define Mirror24                OWN(Mirror24)
#define Mirror4                 OWN(Mirror4)
#define Mode                    OWN(Mode)
#define Model                   OWN(Model)
#define OutputStartPlane        OWN(OutputStartPlane)
#define PageHeight              OWN(PageHeight)
#define PageNum                 OWN(PageNum)
#define PageWidth               OWN(PageWidth)
#define PaperCode               OWN(PaperCode)
#define PaperStr                OWN(PaperStr)
#define PrintDensity            OWN(PrintDensity)
#define RealWidth               OWN(RealWidth)
#define ResX                    OWN(ResX)
#define ResY                    OWN(ResY)
#define SaveToner               OWN(SaveToner)
#define SeekIndex               OWN(SeekIndex)
#define SeekMedia               OWN(SeekMedia)
#define SeekRec                 OWN(SeekRec)
#define SourceCode              OWN(SourceCode)
#define TotalDots               OWN(TotalDots)
#define UpperLeftX              OWN(UpperLeftX)
#define UpperLeftY              OWN(UpperLeftY)
#define Username                OWN(Username)
#define ZeroTime                OWN(ZeroTime)
#define blank_page              OWN(blank_page)
#define cmyk_page               OWN(cmyk_page)
#define cmyk_pages              OWN(cmyk_pages)
#define cmyk_planes             OWN(cmyk_planes)
#define color_adjust            OWN(color_adjust)
#define compute_image_dots      OWN(compute_image_dots)
#define cups_page               OWN(cups_page)
#define cups_pages              OWN(cups_pages)
#define cups_planes             OWN(cups_planes)
#define debug                   OWN(debug)
#define do_one                  OWN(do_one)
#define end_doc                 OWN(end_doc)
#define end_page                OWN(end_page)
#define error                   OWN(error)
#define free_chain              OWN(free_chain)
#define iswap32                 OWN(iswap32)
#define item_str_write          OWN(item_str_write)
#define load_tray2              OWN(load_tray2)
#define main                    OWN(main)
#define mirror_bytes            OWN(mirror_bytes)
#define oak_record              OWN(oak_record)
#define output_jbig             OWN(output_jbig)
#define parse_xy                OWN(parse_xy)
#define pbm_header              OWN(pbm_header)
#define pbm_page                OWN(pbm_page)
#define pbm_pages               OWN(pbm_pages)
#define pgm_page                OWN(pgm_page)
#define pgm_pages               OWN(pgm_pages)
#define pgm_subplanes           OWN(pgm_subplanes)
#define pksm_page               OWN(pksm_page)
#define pksm_pages              OWN(pksm_pages)
#define read_and_clip_image     OWN(read_and_clip_image)
#define rotate_bytes_180        OWN(rotate_bytes_180)
#define size_chain              OWN(size_chain)
#define skip_to_nl              OWN(skip_to_nl)
#define start_bitmap_page       OWN(start_bitmap_page)
#define start_doc               OWN(start_doc)
#define start_page              OWN(start_page)
#define start_page_compressed   OWN(start_page_compressed)
#define start_page_init         OWN(start_page_init)
#define start_page_uncompressed OWN(start_page_uncompressed)
#define usage                   OWN(usage)
#define width2unk               OWN(width2unk)
#define write_bitmap_page       OWN(write_bitmap_page)
#define write_bitmap_plane      OWN(write_bitmap_plane)
#define write_page              OWN(write_page)
#define write_page_banded       OWN(write_page_banded)
#define write_plane             OWN(write_plane)
#define write_plane_compressed  OWN(write_plane_compressed)
#define write_plane_uncompressed OWN(write_plane_uncompressed)
