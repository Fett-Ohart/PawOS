/*
 * PROJECT:     PawOS camera library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     From the formats of cameras to plain colors
 */

#include <camclient.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>

#define XMD_H
#define boolean jpeg_boolean
#include <jpeglib.h>
#undef boolean

#define FOURCC_YUY2 PAWCAM_FOURCC('Y', 'U', 'Y', '2')
#define FOURCC_UYVY PAWCAM_FOURCC('U', 'Y', 'V', 'Y')
#define FOURCC_NV12 PAWCAM_FOURCC('N', 'V', '1', '2')

BOOL CamCanConvert(const PAWCAM_FORMAT *Format)
{
    return Format->FourCC == PAWCAM_MJPG || Format->FourCC == FOURCC_YUY2 ||
           Format->FourCC == FOURCC_UYVY || Format->FourCC == FOURCC_NV12;
}

/* Pictures are made of lines. A sink takes them one after the other, already
 * split into brightness and color. */
typedef struct _SINK SINK;
struct _SINK
{
    /* Luma: one per pixel. U and V: one per two pixels, Step bytes apart. */
    void (*Line)(SINK *Sink, UINT Row, const BYTE *Y, UINT YStep, const BYTE *U, const BYTE *V, UINT UvStep);
    UINT Width;
    BYTE *Bits;
    LONG Stride;
    UINT BytesPerPixel;
    BYTE *Chroma;
    LONG ChromaStride;
};

static __inline BYTE Clip(int Value)
{
    return Value < 0 ? 0 : Value > 255 ? 255 : Value;
}

/* BT.601, 16 to 235: what cameras send without compression */
static void BgrLine(SINK *Sink, UINT Row, const BYTE *Y, UINT YStep, const BYTE *U, const BYTE *V, UINT UvStep)
{
    BYTE *Out = Sink->Bits + (LONG_PTR)Sink->Stride * (LONG)Row;
    UINT x;

    for (x = 0; x < Sink->Width; x++)
    {
        int c = 298 * (Y[x * YStep] - 16) + 128;
        int d = U[(x / 2) * UvStep] - 128;
        int e = V[(x / 2) * UvStep] - 128;

        Out[0] = Clip((c + 516 * d) >> 8);
        Out[1] = Clip((c - 100 * d - 208 * e) >> 8);
        Out[2] = Clip((c + 409 * e) >> 8);
        if (Sink->BytesPerPixel == 4)
            Out[3] = 0xFF;
        Out += Sink->BytesPerPixel;
    }
}

static void Nv12Line(SINK *Sink, UINT Row, const BYTE *Y, UINT YStep, const BYTE *U, const BYTE *V, UINT UvStep)
{
    BYTE *Out = Sink->Bits + (LONG_PTR)Sink->Stride * (LONG)Row;
    UINT x;

    for (x = 0; x < Sink->Width; x++)
        Out[x] = Y[x * YStep];

    if (Row & 1)
        return;

    Out = Sink->Chroma + (LONG_PTR)Sink->ChromaStride * (LONG)(Row / 2);

    for (x = 0; x < Sink->Width / 2; x++)
    {
        Out[2 * x] = U[x * UvStep];
        Out[2 * x + 1] = V[x * UvStep];
    }
}

static BOOL PlainPicture(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size, SINK *Sink)
{
    UINT Width = Format->Width, Height = Format->Height, Row;
    const BYTE *Line;

    switch (Format->FourCC)
    {
        case FOURCC_YUY2:
        case FOURCC_UYVY:
        {
            UINT Luma = Format->FourCC == FOURCC_YUY2 ? 0 : 1;

            if (Size < Width * Height * 2)
                return FALSE;

            for (Row = 0; Row < Height; Row++)
            {
                Line = Data + Row * Width * 2;
                Sink->Line(Sink, Row, Line + Luma, 2, Line + 1 - Luma, Line + 3 - Luma, 4);
            }
            return TRUE;
        }

        case FOURCC_NV12:
            if (Size < Width * Height * 3 / 2)
                return FALSE;

            for (Row = 0; Row < Height; Row++)
            {
                Line = Data + Width * Height + (Row / 2) * Width;
                Sink->Line(Sink, Row, Data + Row * Width, 1, Line, Line + 1, 2);
            }
            return TRUE;
    }

    return FALSE;
}

/* JPEG **********************************************************************/

static struct
{
    struct jpeg_error_mgr *(*std_error)(struct jpeg_error_mgr *);
    void (*CreateDecompress)(j_decompress_ptr, int, size_t);
    void (*destroy_decompress)(j_decompress_ptr);
    int (*read_header)(j_decompress_ptr, jpeg_boolean);
    jpeg_boolean (*start_decompress)(j_decompress_ptr);
    JDIMENSION (*read_scanlines)(j_decompress_ptr, JSAMPARRAY, JDIMENSION);
    jpeg_boolean (*resync_to_restart)(j_decompress_ptr, int);
} Jpeg;

static BOOL LoadJpeg(void)
{
    static volatile LONG Loaded; /* 1 yes, -1 no */
    HMODULE Module;

    if (Loaded)
        return Loaded > 0;

    /* Two threads at once do the same work twice, no harm in that */
    Module = LoadLibraryW(L"libjpeg.dll");
    if (Module)
    {
        Jpeg.std_error = (void *)GetProcAddress(Module, "jpeg_std_error");
        Jpeg.CreateDecompress = (void *)GetProcAddress(Module, "jpeg_CreateDecompress");
        Jpeg.destroy_decompress = (void *)GetProcAddress(Module, "jpeg_destroy_decompress");
        Jpeg.read_header = (void *)GetProcAddress(Module, "jpeg_read_header");
        Jpeg.start_decompress = (void *)GetProcAddress(Module, "jpeg_start_decompress");
        Jpeg.read_scanlines = (void *)GetProcAddress(Module, "jpeg_read_scanlines");
        Jpeg.resync_to_restart = (void *)GetProcAddress(Module, "jpeg_resync_to_restart");
    }

    Loaded = (Module && Jpeg.std_error && Jpeg.CreateDecompress && Jpeg.destroy_decompress &&
              Jpeg.read_header && Jpeg.start_decompress && Jpeg.read_scanlines &&
              Jpeg.resync_to_restart) ? 1 : -1;
    return Loaded > 0;
}

typedef struct _JPEG_JOB
{
    struct jpeg_decompress_struct Info;
    struct jpeg_error_mgr Errors;
    struct jpeg_source_mgr Source;
    jmp_buf Escape;
} JPEG_JOB;

static void JpegError(j_common_ptr Info)
{
    longjmp(CONTAINING_RECORD(Info, JPEG_JOB, Info)->Escape, 1);
}

static void JpegMessage(j_common_ptr Info) { }
static void JpegEmitMessage(j_common_ptr Info, int Level) { }
static void JpegSourceNothing(j_decompress_ptr Info) { }

/* The picture is cut off: end it properly, the rest stays grey */
static jpeg_boolean JpegFill(j_decompress_ptr Info)
{
    static const JOCTET End[2] = { 0xFF, JPEG_EOI };

    Info->src->next_input_byte = End;
    Info->src->bytes_in_buffer = sizeof(End);
    return TRUE;
}

static void JpegSkip(j_decompress_ptr Info, long Count)
{
    if (Count <= 0)
        return;

    if ((size_t)Count >= Info->src->bytes_in_buffer)
    {
        JpegFill(Info);
        return;
    }

    Info->src->next_input_byte += Count;
    Info->src->bytes_in_buffer -= Count;
}

/* Cameras leave out the Huffman tables. libjpeg knows the usual ones. */
static BOOL JpegPicture(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size, SINK *Sink)
{
    BOOL WantBgr = Sink->Line == BgrLine;
    BOOL Result = FALSE;
    JPEG_JOB *Job;
    BYTE *volatile Line = NULL;
    UINT Row, x;

    if (!LoadJpeg() || !(Job = calloc(1, sizeof(*Job))))
        return FALSE;

    Job->Info.err = Jpeg.std_error(&Job->Errors);
    Job->Errors.error_exit = JpegError;
    Job->Errors.output_message = JpegMessage;
    Job->Errors.emit_message = JpegEmitMessage;

    if (!setjmp(Job->Escape))
    {
        Jpeg.CreateDecompress(&Job->Info, JPEG_LIB_VERSION, sizeof(Job->Info));

        Job->Source.next_input_byte = Data;
        Job->Source.bytes_in_buffer = Size;
        Job->Source.init_source = JpegSourceNothing;
        Job->Source.fill_input_buffer = JpegFill;
        Job->Source.skip_input_data = JpegSkip;
        Job->Source.resync_to_restart = Jpeg.resync_to_restart;
        Job->Source.term_source = JpegSourceNothing;
        Job->Info.src = &Job->Source;

        if (Jpeg.read_header(&Job->Info, TRUE) == JPEG_HEADER_OK &&
            Job->Info.image_width == Format->Width && Job->Info.image_height == Format->Height)
        {
            /* For moving pictures, speed counts more than the last bit */
            Job->Info.dct_method = JDCT_IFAST;
            Job->Info.do_fancy_upsampling = FALSE;
            Job->Info.out_color_space = WantBgr ? JCS_RGB : JCS_YCbCr;

            Jpeg.start_decompress(&Job->Info);
            Line = malloc(Format->Width * 3);

            for (Row = 0; Line && Row < Format->Height; Row++)
            {
                JSAMPROW Rows[1] = { Line };

                if (Jpeg.read_scanlines(&Job->Info, Rows, 1) != 1)
                    break;

                if (WantBgr)
                {
                    BYTE *Out = Sink->Bits + (LONG_PTR)Sink->Stride * (LONG)Row;

                    for (x = 0; x < Format->Width; x++, Out += Sink->BytesPerPixel)
                    {
                        Out[0] = Line[3 * x + 2];
                        Out[1] = Line[3 * x + 1];
                        Out[2] = Line[3 * x];
                        if (Sink->BytesPerPixel == 4)
                            Out[3] = 0xFF;
                    }
                }
                else
                {
                    /* JPEG uses all 256 steps, video only 16 to 235 and 16 to 240 */
                    for (x = 0; x < Format->Width; x++)
                    {
                        Line[3 * x] = 16 + Line[3 * x] * 219 / 255;
                        Line[3 * x + 1] = 128 + (Line[3 * x + 1] - 128) * 224 / 255;
                        Line[3 * x + 2] = 128 + (Line[3 * x + 2] - 128) * 224 / 255;
                    }

                    Sink->Line(Sink, Row, Line, 3, Line + 1, Line + 2, 6);
                }
            }

            Result = Line && Row == Format->Height;
        }
    }

    Jpeg.destroy_decompress(&Job->Info);
    free(Line);
    free(Job);
    return Result;
}

/* ***************************************************************************/

static BOOL Convert(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size, SINK *Sink)
{
    Sink->Width = Format->Width;

    if (Format->FourCC == PAWCAM_MJPG)
        return JpegPicture(Format, Data, Size, Sink);

    return PlainPicture(Format, Data, Size, Sink);
}

BOOL CamToBgr(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size,
              BYTE *Bits, LONG Stride, UINT BytesPerPixel)
{
    SINK Sink = { BgrLine };

    Sink.Bits = Bits;
    Sink.Stride = Stride;
    Sink.BytesPerPixel = BytesPerPixel;
    return Convert(Format, Data, Size, &Sink);
}

BOOL CamToNv12(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size,
               BYTE *Luma, LONG LumaStride, BYTE *Chroma, LONG ChromaStride)
{
    SINK Sink = { Nv12Line };

    Sink.Bits = Luma;
    Sink.Stride = LumaStride;
    Sink.Chroma = Chroma;
    Sink.ChromaStride = ChromaStride;
    return Convert(Format, Data, Size, &Sink);
}
