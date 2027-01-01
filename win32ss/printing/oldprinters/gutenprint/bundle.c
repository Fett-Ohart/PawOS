/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gutenprint's 300 small data files, from the one file that they are packed into
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Takes the place of Gutenprint's own path.c. gutenprint.dat is made by bundle.cmake: for each file a line
 * with its name and size, then what is in it.
 */

#include <gutenprint/gutenprint.h>
#include "gutenprint-internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bundle.h"
#include "../common/pawdrv.h"

#define ROOT "bundle"

typedef struct
{
  char name[96];
  char *text;                   /* Ends with a zero */
} file_t;

static file_t *files;
static int file_count;

static void
load_bundle(void)
{
  char path[1100], *data, *end, *p, *text;
  FILE *fp;
  long size, length;
  static int loaded;

  if (loaded)
    return;
  loaded = 1;

  snprintf(path, sizeof(path), "%sgutenprint.dat", ProgramFolder);
  fp = fopen(path, "rb");
  if (!fp)
    {
      fprintf(stderr, "Can't open %s\n", path);
      exit(5);
    }
  fseek(fp, 0, SEEK_END);
  size = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  data = stp_malloc(size + 1);
  if (fread(data, 1, size, fp) != (size_t)size)
    size = 0;
  fclose(fp);
  data[size] = 0;

  files = stp_zalloc(sizeof(file_t) * 1000);
  p = data;
  end = data + size;
  while (p < end && file_count < 1000)
    {
      if (sscanf(p, "%95s %ld", files[file_count].name, &length) != 2)
        break;
      text = strchr(p, '\n');
      if (!text || length < 1 || length > end - text - 1)
        break;
      text++;
      files[file_count].text = text;
      p = text + length;
      p[-1] = 0;                /* Only the end of the last line */
      file_count++;
    }
}

const char *
stp_bundle_text(const char *path)
{
  int i;

  load_bundle();
  if (!strncmp(path, ROOT "/", sizeof(ROOT)))
    path += sizeof(ROOT);
  for (i = 0; i < file_count; i++)
    {
      if (!strcmp(files[i].name, path))
        return files[i].text;
    }
  return NULL;
}

stp_list_t *
stp_generate_path(const char *path)
{
  stp_list_t *list = stp_list_create();
  stp_list_set_freefunc(list, stp_list_node_free_data);
  stp_list_item_create(list, NULL, stp_strdup(path));
  return list;
}

stp_list_t *
stp_data_path(void)
{
  return stp_generate_path(ROOT);
}

char *
stpi_path_merge(const char *path, const char *file)
{
  char *name;
  stp_asprintf(&name, "%s/%s", path, file);
  return name;
}

char *
stp_path_find_file(const char *path, const char *file)
{
  return stp_bundle_text(file) ? stpi_path_merge(ROOT, file) : NULL;
}
