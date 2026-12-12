// Pack loading, logging and input for the test build.

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "pack.h"

static PadState g_pad;
static int g_pad_ready = 0;

#define LOG_PATH "sdmc:/switch/fnia_nx/log.txt"
#define CONFIG_PATH "sdmc:/switch/fnia_nx/config.txt"

// The log is off by default. A config file turns it on for a normal build.
static int g_log_enabled = 0;

static int config_log_enabled(void)
{
  FILE *f = fopen(CONFIG_PATH, "r");
  if (!f)
    return 0;
  char line[128];
  int on = 0;
  while (fgets(line, sizeof line, f))
  {
    const char *p = line;
    while (*p == ' ' || *p == '\t')
      ++p;
    if (strncmp(p, "log", 3) != 0)
      continue;
    p += 3;
    while (*p == ' ' || *p == '\t')
      ++p;
    if (*p == '=')
      ++p;
    while (*p == ' ' || *p == '\t')
      ++p;
    on = (*p == '1' || *p == 't' || *p == 'T' || *p == 'y' || *p == 'Y');
  }
  fclose(f);
  return on;
}

// Start a fresh log for this run.
void nx_log_reset(void)
{
#if defined(FNIA_AUTO_TEST) && FNIA_AUTO_TEST != 0
  g_log_enabled = 1;  // the automatic tests read the log
#else
  g_log_enabled = config_log_enabled();
#endif
  if (!g_log_enabled)
    return;
  mkdir("sdmc:/switch/fnia_nx", 0777);
  FILE *f = fopen(LOG_PATH, "w");
  if (!f)
    return;
  fprintf(f, "fnia test build\n");
  fclose(f);
}

// One line per step, written and closed at once so the last line before a
// hang is on the card.
void nx_log(const char *msg)
{
  if (!g_log_enabled)
    return;
  static int dir_checked = 0;
  if (!dir_checked)
  {
    mkdir("sdmc:/switch/fnia_nx", 0777);
    dir_checked = 1;
  }
  FILE *f = fopen(LOG_PATH, "a");
  if (!f)
    return;
  fprintf(f, "%s\n", msg);
  fclose(f);
}

// Same as nx_log, with numbers in the line.
void nx_logf(const char *fmt, ...)
{
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  nx_log(buf);
}

static unsigned read_u32(const unsigned char *p)
{
  return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static int read_i32(const unsigned char *p)
{
  return (int)read_u32(p);
}

NxPack *nx_pack_open(const char *path, int *error)
{
  *error = 0;
  FILE *f = fopen(path, "rb");
  if (!f)
  {
    *error = 20;  // file missing
    return NULL;
  }

  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 16)
  {
    fclose(f);
    *error = 21;
    return NULL;
  }

  unsigned char *data = (unsigned char *)malloc((size_t)size);
  if (!data || fread(data, 1, (size_t)size, f) != (size_t)size)
  {
    fclose(f);
    free(data);
    *error = 23;
    return NULL;
  }
  fclose(f);

  if (memcmp(data, "FNIA", 4) != 0)
  {
    free(data);
    *error = 21;
    return NULL;
  }
  if (read_u32(data + 4) != 6)
  {
    free(data);
    *error = 22;  // wrong pack version
    return NULL;
  }

  unsigned count = read_u32(data + 8);
  unsigned inst_count = read_u32(data + 12);
  unsigned room_w = read_u32(data + 16);
  unsigned room_h = read_u32(data + 20);
  if (count == 0 || count > 320 || inst_count > 1024 ||
      room_w == 0 || room_h == 0 || room_w > 4096 || room_h > 4096)
  {
    free(data);
    *error = 22;
    return NULL;
  }
  const size_t table = 24 + (size_t)count * 68 + (size_t)inst_count * 32;
  if ((size_t)size < table)
  {
    free(data);
    *error = 24;
    return NULL;
  }

  NxPack *pack = (NxPack *)calloc(1, sizeof(NxPack));
  NxPackImage *images = (NxPackImage *)calloc(count, sizeof(NxPackImage));
  NxPackInstance *instances = (NxPackInstance *)calloc(inst_count ? inst_count : 1, sizeof(NxPackInstance));
  if (!pack || !images || !instances)
  {
    free(pack);
    free(images);
    free(instances);
    free(data);
    *error = 23;
    return NULL;
  }

  for (unsigned i = 0; i < count; ++i)
  {
    const unsigned char *rec = data + 24 + i * 68;
    unsigned w = read_u32(rec + 44);
    unsigned h = read_u32(rec + 48);
    unsigned off = read_u32(rec + 52);
    unsigned csize = read_u32(rec + 56);
    const size_t stored = csize ? csize : (size_t)w * h * 4;
    if (w == 0 || h == 0 || w > 4096 || h > 4096 ||
        (size_t)off + stored > (size_t)size)
    {
      free(pack);
      free(images);
      free(instances);
      free(data);
      *error = 24;
      return NULL;
    }
    memcpy(images[i].name, rec, 44);
    images[i].name[43] = 0;
    images[i].width = w;
    images[i].height = h;
    images[i].origin_x = read_u32(rec + 60);
    images[i].origin_y = read_u32(rec + 64);
    images[i].compressed_size = csize;
    images[i].pixels = data + off;
  }

  const unsigned char *inst = data + 24 + count * 68;
  for (unsigned i = 0; i < inst_count; ++i)
  {
    const unsigned char *rec = inst + i * 32;
    unsigned first = read_u32(rec);
    unsigned frames = read_u32(rec + 4);
    if (first >= count || frames == 0 || first + frames > count)
    {
      free(pack);
      free(images);
      free(instances);
      free(data);
      *error = 24;
      return NULL;
    }
    instances[i].first_image = first;
    instances[i].frame_count = frames;
    instances[i].x = read_i32(rec + 8);
    instances[i].y = read_i32(rec + 12);
    instances[i].depth = read_i32(rec + 16);
    instances[i].flags = read_u32(rec + 20);
    instances[i].initial_frame = read_u32(rec + 24);
    instances[i].speed_milli = read_i32(rec + 28);
  }

  pack->width = room_w;
  pack->height = room_h;
  pack->image_count = count;
  pack->instance_count = inst_count;
  pack->file = data;
  pack->images = images;
  pack->instances = instances;
  return pack;
}

void nx_pack_close(NxPack *pack)
{
  if (!pack)
    return;
  free(pack->instances);
  free(pack->images);
  free(pack->file);
  free(pack);
}

// Presses are latched until the logic consumes them, so a press that lands
// between two steps is not lost.
static u64 g_pressed = 0;

// Touch screen: a tap is a mouse click. The state is latched until the logic
// consumes it, and only the first frame of a touch counts.
static int g_touch_ready = 0;
static int g_touch_down = 0;
static int g_touch_latch = 0;
static int g_touch_x = 0, g_touch_y = 0;

static void poll_touch(void)
{
  if (!g_touch_ready)
  {
    hidInitializeTouchScreen();
    g_touch_ready = 1;
  }
  HidTouchScreenState st;
  size_t n = hidGetTouchScreenStates(&st, 1);
  const int down = n > 0 && st.count > 0;
  if (down && !g_touch_down)
  {
    g_touch_x = (int)st.touches[0].x;
    g_touch_y = (int)st.touches[0].y;
    g_touch_latch = 1;
  }
  g_touch_down = down;
}

static void poll_pad(void)
{
  if (!g_pad_ready)
  {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    g_pad_ready = 1;
  }
  padUpdate(&g_pad);
  g_pressed |= padGetButtonsDown(&g_pad);
  poll_touch();
}

// 1 when a new touch is waiting; gives its 1280x720 position.
int nx_touch(int* x, int* y)
{
  if (!g_touch_latch)
    return 0;
  g_touch_latch = 0;
  *x = g_touch_x;
  *y = g_touch_y;
  return 1;
}

// Left stick X, -1 (left) .. 1 (right). Used to pan the view like the mouse
// in obj_slidingmovement.
float nx_stick_x(void)
{
  if (!g_pad_ready)
    return 0.0f;
  return padGetStickPos(&g_pad, 0).x;
}

// Left stick Y, -1 (down) .. 1 (up). Moves the monitor cursor like the mouse
// in the obj_mapcamera* click events.
float nx_stick_y(void)
{
  if (!g_pad_ready)
    return 0.0f;
  return padGetStickPos(&g_pad, 0).y;
}

// Right stick X, -1 (left) .. 1 (right). Pans the office view.
float nx_stick_rx(void)
{
  if (!g_pad_ready)
    return 0.0f;
  return padGetStickPos(&g_pad, 1).x;
}

// Buttons pressed since the last call; clears the latch.
u64 nx_buttons(void)
{
  u64 b = g_pressed;
  g_pressed = 0;
  return b;
}

int nx_should_quit(void)
{
  if (!appletMainLoop())
    return 1;
  poll_pad();
  if ((g_pressed & HidNpadButton_Plus) == 0)
    return 0;
  g_pressed &= ~HidNpadButton_Plus;
  return 1;
}
