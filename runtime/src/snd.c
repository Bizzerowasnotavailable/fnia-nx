// Sound playback for the Switch port.
//
// One audio renderer voice plays a mix that this file builds from the sound
// pack: every game sound is mono 22050 Hz PCM, and the mixer resamples it to
// the 48 kHz stereo output of audren. The sound pack is loaded once at start.
//
// Game objects call nx_snd_play / nx_snd_loop / nx_snd_stop by sound name.
// A sound can play more than once at the same time (the original GameMaker
// sound_play does the same), so there is a pool of voices.

#include <switch.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch/arm/cache.h>

extern void nx_log(const char* msg);
extern void nx_logf(const char* fmt, ...);

#define SND_MAGIC "FNIS"
#define SND_VERSION 1
#define SND_RATE 22050
#define OUT_RATE 48000
#define VOICES 24
#define WAVE_BUFFERS 4
#define FRAMES_PER_BUFFER 4096  // about 85 ms at 48 kHz
#define MEMPOOL_SIZE (WAVE_BUFFERS * FRAMES_PER_BUFFER * 2 * 2 + 0x1000)

typedef struct
{
  char name[32];
  unsigned rate;
  unsigned offset;
  unsigned frames;
  unsigned reserved;
  const short* samples;
} SndEntry;

static unsigned char* g_file = 0;
static SndEntry* g_entries = 0;
static unsigned g_count = 0;

typedef struct
{
  int sound;   // index into g_entries, -1 = free
  double pos;
  bool loop;
  bool active;
} Voice;

static Voice g_voices[VOICES];
static Mutex g_mutex;
static bool g_ready = false;
static volatile bool g_running = false;

static AudioDriver g_drv;
static AudioDriverWaveBuf g_wavebufs[WAVE_BUFFERS];
static short* g_pool = 0;
static Thread g_thread;

static unsigned read_u32(const unsigned char* p)
{
  return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

// Resample one voice to 48 kHz and add it to the mix. Caller holds the mutex.
static void mix_voice(Voice* v, int* acc)
{
  const SndEntry* s = &g_entries[v->sound];
  const unsigned frames = s->frames;
  const unsigned i = (unsigned)v->pos;
  const double frac = v->pos - (double)i;
  int sample = s->samples[i];
  if (i + 1 < frames)
    sample += (int)(((double)s->samples[i + 1] - sample) * frac);
  *acc += sample;
  v->pos += (double)SND_RATE / OUT_RATE;
  if (v->pos >= (double)(frames - 1))
  {
    if (v->loop)
      v->pos -= (double)(frames - 1);
    else
      v->active = false;
  }
}

static void mix_buffer(short* out, unsigned frames)
{
  mutexLock(&g_mutex);
  for (unsigned f = 0; f < frames; ++f)
  {
    int acc = 0;
    for (unsigned v = 0; v < VOICES; ++v)
      if (g_voices[v].active)
        mix_voice(&g_voices[v], &acc);
    if (acc > 32767)
      acc = 32767;
    if (acc < -32768)
      acc = -32768;
    out[f * 2] = (short)acc;
    out[f * 2 + 1] = (short)acc;
  }
  mutexUnlock(&g_mutex);
}

static void audio_thread(void* arg)
{
  (void)arg;
  for (unsigned i = 0; i < WAVE_BUFFERS; ++i)
  {
    AudioDriverWaveBuf* buf = &g_wavebufs[i];
    buf->data_pcm16 = g_pool + i * FRAMES_PER_BUFFER * 2;
    buf->size = FRAMES_PER_BUFFER * 2 * sizeof(short);
    buf->start_sample_offset = 0;
    buf->end_sample_offset = FRAMES_PER_BUFFER;
    buf->is_looping = false;
    mix_buffer(buf->data_pcm16, FRAMES_PER_BUFFER);
    armDCacheFlush(buf->data_pcm16, buf->size);
    audrvVoiceAddWaveBuf(&g_drv, 0, buf);
  }
  audrvVoiceStart(&g_drv, 0);

  while (g_running)
  {
    audrvUpdate(&g_drv);
    audrenWaitFrame();
    for (unsigned i = 0; i < WAVE_BUFFERS; ++i)
    {
      AudioDriverWaveBuf* buf = &g_wavebufs[i];
      if (buf->state == AudioDriverWaveBufState_Done)
      {
        mix_buffer(buf->data_pcm16, FRAMES_PER_BUFFER);
        armDCacheFlush(buf->data_pcm16, buf->size);
        audrvVoiceAddWaveBuf(&g_drv, 0, buf);
      }
    }
  }
}

// 0 on success. A failure leaves the game silent, but playable.
int nx_snd_open(const char* path)
{
  for (unsigned i = 0; i < VOICES; ++i)
  {
    g_voices[i].sound = -1;
    g_voices[i].active = false;
  }
  mutexInit(&g_mutex);

  FILE* f = fopen(path, "rb");
  if (!f)
  {
    nx_log("snd: snd.bin not found, running silent");
    return 1;
  }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 16)
  {
    fclose(f);
    nx_log("snd: snd.bin too short");
    return 1;
  }
  g_file = (unsigned char*)malloc((size_t)size);
  if (!g_file || fread(g_file, 1, (size_t)size, f) != (size_t)size)
  {
    fclose(f);
    nx_log("snd: snd.bin read failed");
    return 1;
  }
  fclose(f);

  if (memcmp(g_file, SND_MAGIC, 4) != 0 || read_u32(g_file + 4) != SND_VERSION)
  {
    nx_log("snd: snd.bin has a bad header");
    return 1;
  }
  g_count = read_u32(g_file + 8);
  const unsigned data_offset = read_u32(g_file + 12);
  if (g_count == 0 || g_count > 256 || 16 + g_count * 48 > (unsigned)size)
  {
    nx_log("snd: snd.bin has a bad count");
    return 1;
  }
  g_entries = (SndEntry*)calloc(g_count, sizeof(SndEntry));
  if (!g_entries)
    return 1;
  for (unsigned i = 0; i < g_count; ++i)
  {
    const unsigned char* rec = g_file + 16 + i * 48;
    memcpy(g_entries[i].name, rec, 32);
    g_entries[i].name[31] = 0;
    g_entries[i].rate = read_u32(rec + 32);
    g_entries[i].offset = read_u32(rec + 36);
    g_entries[i].frames = read_u32(rec + 40);
    if (data_offset + g_entries[i].offset + g_entries[i].frames * 2 > (unsigned)size)
    {
      nx_log("snd: sound data runs past the file");
      return 1;
    }
    g_entries[i].samples = (const short*)(g_file + data_offset + g_entries[i].offset);
  }
  nx_logf("snd: %u sounds loaded", g_count);

  AudioRendererConfig config;
  memset(&config, 0, sizeof(config));
  config.output_rate = AudioRendererOutputRate_48kHz;
  // The channel pool has one channel per voice, and the one playing voice is
  // stereo, so there must be at least two.
  config.num_voices = 8;
  config.num_effects = 0;
  config.num_sinks = 1;
  config.num_mix_objs = 1;
  config.num_mix_buffers = 2;
  if (R_FAILED(audrenInitialize(&config)))
  {
    nx_log("snd: audrenInitialize failed");
    return 1;
  }
  if (R_FAILED(audrvCreate(&g_drv, &config, 2)))
  {
    nx_log("snd: audrvCreate failed");
    return 1;
  }
  g_pool = (short*)memalign(0x1000, MEMPOOL_SIZE);
  if (!g_pool)
  {
    nx_log("snd: no memory for the audio pool");
    return 1;
  }
  const int mpid = audrvMemPoolAdd(&g_drv, g_pool, MEMPOOL_SIZE);
  audrvMemPoolAttach(&g_drv, mpid);
  static const unsigned char sink_channels[2] = {0, 1};
  audrvDeviceSinkAdd(&g_drv, AUDREN_DEFAULT_DEVICE_NAME, 2, sink_channels);
  audrvMixSetVolume(&g_drv, 0, 1.0f);
  // The first update and the renderer start set up the channel table, which
  // the voice needs before audrvVoiceInit can give it two channels.
  audrvUpdate(&g_drv);
  if (R_FAILED(audrenStartAudioRenderer()))
  {
    nx_log("snd: audrenStartAudioRenderer failed");
    return 1;
  }
  if (!audrvVoiceInit(&g_drv, 0, 2, PcmFormat_Int16, OUT_RATE))
  {
    nx_log("snd: audrvVoiceInit failed");
    return 1;
  }
  audrvVoiceSetDestinationMix(&g_drv, 0, AUDREN_FINAL_MIX_ID);
  audrvVoiceSetMixFactor(&g_drv, 0, 1.0f, 0, 0);
  audrvVoiceSetMixFactor(&g_drv, 0, 1.0f, 1, 1);

  g_ready = true;
  g_running = true;
  if (R_FAILED(threadCreate(&g_thread, audio_thread, 0, 0, 0x8000, 0x2C, -2)))
  {
    nx_log("snd: audio thread failed");
    g_ready = false;
    return 1;
  }
  threadStart(&g_thread);
  nx_log("snd: audio started");
  return 0;
}

static int find_sound(const char* name)
{
  for (unsigned i = 0; i < g_count; ++i)
    if (strcmp(g_entries[i].name, name) == 0)
      return (int)i;
  return -1;
}

static int start_voice(const char* name, bool loop)
{
  if (!g_ready)
    return -1;
  const int sound = find_sound(name);
  if (sound < 0)
  {
    nx_logf("snd: unknown sound %s", name);
    return -1;
  }
  mutexLock(&g_mutex);
  int already = 0;
  for (unsigned i = 0; i < VOICES; ++i)
    if (g_voices[i].active && g_voices[i].sound == sound)
      already = 1;
  if (!already)
    nx_logf("snd: %s%s", name, loop ? " (loop)" : "");
  for (unsigned i = 0; i < VOICES; ++i)
  {
    if (!g_voices[i].active)
    {
      g_voices[i].sound = sound;
      g_voices[i].pos = 0.0;
      g_voices[i].loop = loop;
      g_voices[i].active = true;
      mutexUnlock(&g_mutex);
      return 0;
    }
  }
  mutexUnlock(&g_mutex);
  nx_logf("snd: no free voice for %s", name);
  return -1;
}

void nx_snd_play(const char* name)
{
  start_voice(name, false);
}

void nx_snd_loop(const char* name)
{
  start_voice(name, true);
}

void nx_snd_stop(const char* name)
{
  if (!g_ready)
    return;
  const int sound = find_sound(name);
  if (sound < 0)
    return;
  mutexLock(&g_mutex);
  for (unsigned i = 0; i < VOICES; ++i)
    if (g_voices[i].active && g_voices[i].sound == sound)
      g_voices[i].active = false;
  mutexUnlock(&g_mutex);
}

void nx_snd_stop_all(void)
{
  if (!g_ready)
    return;
  mutexLock(&g_mutex);
  for (unsigned i = 0; i < VOICES; ++i)
    g_voices[i].active = false;
  mutexUnlock(&g_mutex);
}

int nx_snd_playing(const char* name)
{
  if (!g_ready)
    return 0;
  const int sound = find_sound(name);
  if (sound < 0)
    return 0;
  int playing = 0;
  mutexLock(&g_mutex);
  for (unsigned i = 0; i < VOICES; ++i)
    if (g_voices[i].active && g_voices[i].sound == sound)
      playing = 1;
  mutexUnlock(&g_mutex);
  return playing;
}

void nx_snd_exit(void)
{
  if (!g_ready)
    return;
  g_running = false;
  threadWaitForExit(&g_thread);
  threadClose(&g_thread);
  audrvVoiceStop(&g_drv, 0);
  audrvUpdate(&g_drv);
  audrenWaitFrame();
  audrvClose(&g_drv);
  audrenExit();
  g_ready = false;
  nx_log("snd: stopped");
}
