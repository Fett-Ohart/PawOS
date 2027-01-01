/*
 * PROJECT:     PawOS, libavif
 * LICENSE:     BSD-2-Clause, like the rest of libavif
 * PURPOSE:     Uses the decoders from the folder "PawOS Extras", if the user chose to have them
 *
 * PawOS brings no decoder for AVIF (AV1) and iPhone pictures (HEVC), because others claim patents on them.
 * The box for proprietary extras in Setup and in the Control Panel fetches them into
 * %ProgramFiles%\PawOS Extras (for 64-bit programs) and its folder x86 (for 32-bit programs).
 */

#pragma once

/* FALSE: the decoder isn't there. Looks again every time, so nothing has to be restarted after fetching it. */
int PawExtras_HaveDav1d(void);
int PawExtras_HaveDe265(void);

/* libde265's functions, valid after PawExtras_HaveDe265 has said yes. Its errors are 0 for "fine". */
typedef struct
{
    void * (__cdecl * new_decoder)(void);
    int (__cdecl * free_decoder)(void *);
    void (__cdecl * reset)(void *);
    int (__cdecl * push_NAL)(void *, const void * data, int size, __int64 pts, void * user);
    int (__cdecl * flush_data)(void *);
    int (__cdecl * decode)(void *, int * more);
    int (__cdecl * get_warning)(void *);
    const void * (__cdecl * peek_next_picture)(void *);
    void (__cdecl * release_next_picture)(void *);
    int (__cdecl * get_image_width)(const void *, int channel);
    int (__cdecl * get_image_height)(const void *, int channel);
    int (__cdecl * get_chroma_format)(const void *);
    int (__cdecl * get_bits_per_pixel)(const void *, int channel);
    const unsigned char * (__cdecl * get_image_plane)(const void *, int channel, int * stride);
    int (__cdecl * get_image_full_range_flag)(const void *);
    int (__cdecl * get_image_colour_primaries)(const void *);
    int (__cdecl * get_image_transfer_characteristics)(const void *);
    int (__cdecl * get_image_matrix_coefficients)(const void *);
} DE265_FUNCTIONS;

extern DE265_FUNCTIONS g_De265;
