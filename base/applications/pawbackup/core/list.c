/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of all files of a day, cut into pieces that the next day can share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdlib.h>
#include <string.h>
#include "pb.h"

/* One entry: size of all of it (4), type (1), streams (1), 0 (2), attributes (4), created, written, changed, size, id of
 * the file (8 each), chars of the path, size of the descriptor, of the extra, number of pieces (4 each); then those four.
 * Then each stream: chars of the name (4), pieces (4), size (8), name, pieces. */
#define ENTRY_FIXED     68
#define STREAM_FIXED    16
#define PIECE_LEAST     (64u << 10)
#define PIECE_MOST      (2u << 20)
#define ENTRY_MOST      (512u << 20)

struct PB_WRITER
{
    PB_REPO *Repo;
    uint8_t *Data;
    size_t Size, Room;
    PB_ID *Ids;
    uint32_t IdCount, IdRoom;
};

struct PB_READER
{
    PB_REPO *Repo;
    const PB_DAY *Day;
    uint32_t NextId;
    uint8_t *Data;
    size_t At, Size, Room;
};

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

static int make_room(uint8_t **data, size_t *room, size_t size)
{
    uint8_t *bigger;
    if (size <= *room)
        return 1;
    size += size / 2;
    bigger = realloc(*data, size);
    if (!bigger)
        return 0;
    *data = bigger;
    *room = size;
    return 1;
}

PB_WRITER *pb_writer_new(PB_REPO *repo)
{
    PB_WRITER *writer = calloc(1, sizeof(*writer));
    if (writer)
        writer->Repo = repo;
    return writer;
}

void pb_writer_free(PB_WRITER *writer)
{
    if (!writer)
        return;
    free(writer->Data);
    free(writer->Ids);
    free(writer);
}

static PB_STATUS put_piece(PB_WRITER *writer)
{
    size_t done = 0;

    /* A single entry can be bigger than a piece may be: a file of many terabytes */
    while (done < writer->Size)
    {
        uint32_t size = writer->Size - done > PB_MAX_CHUNK ? PB_MAX_CHUNK : (uint32_t)(writer->Size - done);
        PB_STATUS status;

        if (writer->IdCount == writer->IdRoom)
        {
            uint32_t room = writer->IdRoom ? writer->IdRoom * 2 : 64;
            PB_ID *bigger = realloc(writer->Ids, room * sizeof(PB_ID));
            if (!bigger)
                return PB_NOMEM;
            writer->Ids = bigger;
            writer->IdRoom = room;
        }
        status = pb_put(writer->Repo, writer->Data + done, size, &writer->Ids[writer->IdCount]);
        if (status)
            return status;
        writer->IdCount++;
        done += size;
    }
    writer->Size = 0;
    return PB_OK;
}

PB_STATUS pb_writer_add(PB_WRITER *writer, const PB_ENTRY *entry)
{
    size_t size = ENTRY_FIXED + (size_t)entry->PathChars * 2 + entry->SecuritySize + entry->ExtraSize +
                  (size_t)entry->IdCount * PB_ID_SIZE;
    uint8_t *p, hash[32];
    uint32_t i;

    if (entry->StreamCount > PB_MAX_STREAMS)
        return PB_DAMAGED;
    for (i = 0; i < entry->StreamCount; i++)
        size += STREAM_FIXED + (size_t)entry->Streams[i].NameChars * 2 + (size_t)entry->Streams[i].IdCount * PB_ID_SIZE;
    if (size > ENTRY_MOST)
        return PB_DAMAGED;
    if (!make_room(&writer->Data, &writer->Room, writer->Size + size))
        return PB_NOMEM;

    p = writer->Data + writer->Size;
    put32(p, (uint32_t)size);
    p[4] = (uint8_t)entry->Type;
    p[5] = (uint8_t)entry->StreamCount;
    p[6] = p[7] = 0;
    put32(p + 8, entry->Attributes);
    put64(p + 12, entry->Created);
    put64(p + 20, entry->Written);
    put64(p + 28, entry->Changed);
    put64(p + 36, entry->Size);
    put64(p + 44, entry->FileId);
    put32(p + 52, entry->PathChars);
    put32(p + 56, entry->SecuritySize);
    put32(p + 60, entry->ExtraSize);
    put32(p + 64, entry->IdCount);
    p += ENTRY_FIXED;
#define COPY(data, length) do { if ((length) != 0) memcpy(p, data, length); p += (length); } while (0)
    COPY(entry->Path, (size_t)entry->PathChars * 2);
    COPY(entry->Security, entry->SecuritySize);
    COPY(entry->Extra, entry->ExtraSize);
    COPY(entry->Ids, (size_t)entry->IdCount * PB_ID_SIZE);
    for (i = 0; i < entry->StreamCount; i++)
    {
        const PB_STREAM *stream = &entry->Streams[i];
        put32(p, stream->NameChars);
        put32(p + 4, stream->IdCount);
        put64(p + 8, stream->Size);
        p += STREAM_FIXED;
        COPY(stream->Name, (size_t)stream->NameChars * 2);
        COPY(stream->Ids, (size_t)stream->IdCount * PB_ID_SIZE);
    }
#undef COPY
    writer->Size += size;

    /* The path decides where a piece ends, so a change in one folder leaves the pieces of all others alone */
    if (writer->Size < PIECE_LEAST)
        return PB_OK;
    pb_sha256(entry->Path, (size_t)entry->PathChars * 2, hash);
    if (writer->Size >= PIECE_MOST || (hash[0] == 0))
        return put_piece(writer);
    return PB_OK;
}

PB_STATUS pb_writer_end(PB_WRITER *writer, PB_DAY *day)
{
    PB_STATUS status = put_piece(writer);
    if (!status)
    {
        day->Ids = writer->Ids;
        day->IdCount = writer->IdCount;
        writer->Ids = NULL;
    }
    pb_writer_free(writer);
    return status;
}

PB_READER *pb_reader_new(PB_REPO *repo, const PB_DAY *day)
{
    PB_READER *reader = calloc(1, sizeof(*reader));
    if (reader)
    {
        reader->Repo = repo;
        reader->Day = day;
    }
    return reader;
}

void pb_reader_free(PB_READER *reader)
{
    if (!reader)
        return;
    free(reader->Data);
    free(reader);
}

/* Has at least size bytes in one piece, or says why not */
static PB_STATUS fill(PB_READER *reader, size_t size)
{
    while (reader->Size - reader->At < size)
    {
        uint32_t got;
        PB_STATUS status;

        if (reader->NextId == reader->Day->IdCount)
            return reader->Size == reader->At ? PB_END : PB_DAMAGED;
        if (reader->At)
        {
            memmove(reader->Data, reader->Data + reader->At, reader->Size - reader->At);
            reader->Size -= reader->At;
            reader->At = 0;
        }
        if (!make_room(&reader->Data, &reader->Room, reader->Size + PB_MAX_CHUNK))
            return PB_NOMEM;
        status = pb_get(reader->Repo, &reader->Day->Ids[reader->NextId], reader->Data + reader->Size, PB_MAX_CHUNK, &got);
        if (status)
            return status == PB_NOT_FOUND ? PB_DAMAGED : status;
        reader->NextId++;
        reader->Size += got;
    }
    return PB_OK;
}

PB_STATUS pb_reader_next(PB_READER *reader, PB_ENTRY *entry)
{
    const uint8_t *p, *end;
    uint32_t size, i;
    PB_STATUS status = fill(reader, ENTRY_FIXED);

    if (status)
        return status;
    size = get32(reader->Data + reader->At);
    if (size < ENTRY_FIXED || size > ENTRY_MOST)
        return PB_DAMAGED;
    status = fill(reader, size);
    if (status)
        return status;
    p = reader->Data + reader->At;
    end = p + size;
    reader->At += size;

    entry->Type = (PB_TYPE)p[4];
    entry->StreamCount = p[5];
    entry->Attributes = get32(p + 8);
    entry->Created = get64(p + 12);
    entry->Written = get64(p + 20);
    entry->Changed = get64(p + 28);
    entry->Size = get64(p + 36);
    entry->FileId = get64(p + 44);
    entry->PathChars = get32(p + 52);
    entry->SecuritySize = get32(p + 56);
    entry->ExtraSize = get32(p + 60);
    entry->IdCount = get32(p + 64);
    if (entry->StreamCount > PB_MAX_STREAMS)
        return PB_DAMAGED;
    p += ENTRY_FIXED;
#define TAKE(field, length) do { if ((uint64_t)(length) > (uint64_t)(end - p)) return PB_DAMAGED; field = p; p += (length); } while (0)
    TAKE(entry->Path, (uint64_t)entry->PathChars * 2);
    TAKE(entry->Security, entry->SecuritySize);
    TAKE(entry->Extra, entry->ExtraSize);
    TAKE(entry->Ids, (uint64_t)entry->IdCount * PB_ID_SIZE);
    for (i = 0; i < entry->StreamCount; i++)
    {
        PB_STREAM *stream = &entry->Streams[i];
        const uint8_t *head;
        TAKE(head, STREAM_FIXED);
        stream->NameChars = get32(head);
        stream->IdCount = get32(head + 4);
        stream->Size = get64(head + 8);
        TAKE(stream->Name, (uint64_t)stream->NameChars * 2);
        TAKE(stream->Ids, (uint64_t)stream->IdCount * PB_ID_SIZE);
    }
#undef TAKE
    return p == end ? PB_OK : PB_DAMAGED;
}

int pb_path_compare(const uint8_t *a, uint32_t achars, const uint8_t *b, uint32_t bchars)
{
    uint32_t i, count = achars < bchars ? achars : bchars;

    for (i = 0; i < count; i++, a += 2, b += 2)
    {
        uint32_t x = a[0] | a[1] << 8, y = b[0] | b[1] << 8;
        if (x == y)
            continue;
        /* the end of a folder's name comes before every letter */
        if (x == '\\')
            return -1;
        if (y == '\\')
            return 1;
        return x < y ? -1 : 1;
    }
    return achars < bchars ? -1 : achars > bchars;
}
