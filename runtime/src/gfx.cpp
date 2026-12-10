// deko3d drawing for the test build.
//
// Scene: one room from the pack. Image 0 is the backdrop, drawn to fit the
// screen. The instance list is already sorted back to front by the packer, so
// the runtime records one small camera-less draw list per instance and submits
// them in order. Sprites use alpha blending.
//
// The deko3d C++ helpers (deko3d.hpp) are used here because they are header
// only and make the descriptor setup short. C++ stays inside this file; the
// program itself is Rust.

#include <switch.h>
#include <deko3d.hpp>
#include <switch/arm/cache.h>

#include <cstdlib>
#include <cstring>

#include "pack.h"
#include "shaders.h"

extern "C" void nx_log(const char* msg);
extern "C" void nx_logf(const char* fmt, ...);
extern "C" u64 nx_buttons(void);
extern "C" float nx_stick_x(void);

namespace
{
  constexpr unsigned FB_NUM = 2;
  constexpr unsigned FB_WIDTH = 1280;
  constexpr unsigned FB_HEIGHT = 720;
  constexpr unsigned CMD_SIZE = 0x400000;
  constexpr unsigned DATA_SIZE = 0x2000;
  constexpr unsigned CODE_SIZE = 0x2000;
  constexpr unsigned VERTEX_OFF = 0x1800;
  constexpr unsigned FLIP_OFF = 0x1840;
  constexpr unsigned MAX_IMAGES = 128;
  constexpr unsigned MAX_INSTANCES = 128;
  constexpr unsigned MAX_FRAMES = 32;
  constexpr unsigned PRESENTS_PER_STEP = 2;  // 60 Hz presents, 30 Hz room speed

  struct Vertex
  {
    float x, y;
    float u, v;
  };

  constexpr Vertex QUAD[4] = {
      {-1.0f, -1.0f, 0.0f, 1.0f},
      {1.0f, -1.0f, 1.0f, 1.0f},
      {1.0f, 1.0f, 1.0f, 0.0f},
      {-1.0f, 1.0f, 0.0f, 0.0f},
  };

  // Mirrored quad, for image_xscale = -1. GameMaker mirrors around the origin.
  constexpr Vertex QUAD_FLIP[4] = {
      {-1.0f, -1.0f, 1.0f, 1.0f},
      {1.0f, -1.0f, 0.0f, 1.0f},
      {1.0f, 1.0f, 0.0f, 0.0f},
      {-1.0f, 1.0f, 1.0f, 0.0f},
  };

  constexpr DkVtxAttribState ATTRIBS[] = {
      {0, 0, offsetof(Vertex, x), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, offsetof(Vertex, u), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
  };
  constexpr DkVtxBufferState BUFFERS[] = {
      {sizeof(Vertex), 0},
  };

  dk::UniqueDevice g_device;
  dk::UniqueQueue g_queue;
  dk::UniqueCmdBuf g_cmdbuf;
  dk::UniqueSwapchain g_swapchain;

  dk::Image g_fbs[FB_NUM];
  DkMemBlock g_fb_mem = nullptr;
  DkMemBlock g_cmd_mem = nullptr;
  DkMemBlock g_data_mem = nullptr;
  DkMemBlock g_code_mem = nullptr;

  dk::Image g_images[MAX_IMAGES];
  DkMemBlock g_image_mems[MAX_IMAGES] = {};
  unsigned g_image_count = 0;

  dk::Shader g_vert, g_frag;

  DkCmdList g_target_lists[FB_NUM] = {};
  DkCmdList g_bg_list = 0;

  // The game view is 512x360 (rm_game view 0), which is narrower than the
  // 800-wide room. The view pans, so room sprites need one set of lists per
  // camera step.
  constexpr float VIEW_W = 512.0f, VIEW_H = 360.0f;
  constexpr unsigned CAM_STEPS = 16;  // 0,20,...,280 and the clamp at 288
  float g_scale = 1.0f, g_off_x = 0.0f, g_off_y = 0.0f;
  unsigned g_room_w = 800;
  float g_cam = 0.0f;      // view_xview[0]
  float g_slide = 256.0f;  // obj_slidingmovement.x
  unsigned g_cam_index = 0;
  DkCmdList g_world_bg[CAM_STEPS] = {};
  DkCmdList g_world_lists[CAM_STEPS][MAX_INSTANCES][MAX_FRAMES] = {};
  DkCmdList g_instance_lists[MAX_INSTANCES][MAX_FRAMES] = {};
  unsigned g_instance_frames[MAX_INSTANCES] = {};
  unsigned g_instance_frame_idx[MAX_INSTANCES] = {};
  int g_instance_acc[MAX_INSTANCES] = {};
  int g_anim_speeds[MAX_INSTANCES] = {};
  unsigned g_role[MAX_INSTANCES] = {};      // 1/2 doors, 3/4 door buttons
  float g_door_pos[MAX_INSTANCES] = {};     // image_index, fractional
  float g_door_target[MAX_INSTANCES] = {};  // 0 open .. frame_count-1 closed
  unsigned g_instance_count = 0;
  constexpr float DOOR_SPEED = 0.8f;        // obj_doors image_speed
  bool g_light[2] = {false, false};         // 0 left hallway, 1 right

  // obj_power and obj_hours state, from their real code.
  int g_poweruse = 0;                       // global.poweruse, 0..4
  float g_mypower = 1.0f;
  int g_powercounter = 100;                 // mypowercounter
  int g_hours = 0;                          // obj_controller.hours
  unsigned g_alarm = 0;                     // alarm[0] = 1900 steps
  unsigned g_white_image = 0;
  unsigned g_black_image = 0;
  DkCmdList g_mask_list = 0;
  DkCmdList g_digit_lists[3][10] = {};

  // obj_powerout and obj_6am states.
  enum State { ST_PLAY, ST_POWEROUT, ST_SIXAM, ST_JUMPSCARE, ST_INTERRUPTED };
  State g_state = ST_PLAY;
  unsigned g_state_timer = 0;
  unsigned g_powerout_frame = 0;
  unsigned g_6am_frame = 0;
  unsigned g_jump_frame = 0;
  unsigned g_intr_frame = 0;
  unsigned g_flicker = 0;
  float g_door_speed = 0.8f;

  // obj_bonnie, from its Create and Step events.
  struct Bonnie
  {
    int room = 0;  // 0 stage, 1 dining, 2 backstage, 3 west hall 1, 4 west hall 2, 5 door, 6 scare
    int movetime = 0;
    int mymovetime = 0;
    int backtimer = 0;
    int mybacktimer = 0;
    bool goingback = false;
    bool active = true;
  };
  Bonnie g_bonnie;
  bool g_left_door_closed = false;
  bool g_left_can_close = true;
  bool g_left_can_open = false;
  bool g_left_light_broken = false;

  // obj_chica: right door. Same shape as Bonnie, other timings and path.
  Bonnie g_chica;
  bool g_right_door_closed = false;
  bool g_right_can_close = true;
  bool g_right_can_open = false;
  bool g_right_light_broken = false;

  // obj_foxy: Pirate Cove phase 0..2, west hall 3, office door 4.
  Bonnie g_foxy;
  bool g_left_door_opening = false;  // set when the player opens the left door

  unsigned g_scare_role = 17;  // 17 freddy (power out), 19 bonnie, 20 chica, 21 foxy
  unsigned g_scare_frames = 9;

  // obj_bonnie Create timers.
  void bonnie_create()
  {
    g_bonnie.mybacktimer = 60 + (rand() % 100);
    g_bonnie.backtimer = g_bonnie.mybacktimer;
    g_bonnie.mymovetime = 200 + (rand() % 200);
    g_bonnie.movetime = 200 + (rand() % 200);
  }

  // obj_chica Create timers: it waits longer than Bonnie.
  void chica_create()
  {
    g_chica.mybacktimer = 200 + (rand() % 425);
    g_chica.backtimer = g_chica.mybacktimer;
    g_chica.mymovetime = 300 + (rand() % 450);
    g_chica.movetime = 300 + (rand() % 300);
  }

  // 5x7 digits for draw_text of mypowercounter (the game uses its default font).
  constexpr unsigned DIGIT_W = 5, DIGIT_H = 7, DIGIT_SCALE = 2, DIGIT_STEP = 12;
  const unsigned char DIGITS[10][DIGIT_H] = {
      {0x1E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
      {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
      {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
      {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
      {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
  };

  void start_jumpscare(unsigned role)
  {
    g_scare_role = role;
    g_scare_frames = 9;
    for (unsigned i = 0; i < g_instance_count; ++i)
      if (g_role[i] == role)
        g_scare_frames = g_instance_frames[i];
    g_state = ST_JUMPSCARE;
    g_state_timer = 0;
    g_jump_frame = 0;
    nx_logf("gfx: jumpscare %u", role);
  }

  // obj_foxy Create timers.
  void foxy_create()
  {
    g_foxy.mybacktimer = 5 + (rand() % 20);
    g_foxy.backtimer = g_foxy.mybacktimer;
    g_foxy.mymovetime = 435 + (rand() % 680);
    g_foxy.movetime = 545 + (rand() % 1050);
  }

  // obj_foxy Step: Pirate Cove 0 -> 1 -> 2 -> west hall 3 -> door 4. At 3 it
  // jumpscares at once if the left door is open. At 4 a closed door makes it go
  // back after a very short wait; opening the door there starts the scare.
  void step_foxy(void)
  {
    if (!g_foxy.active)
      return;
    if (g_left_door_closed && g_foxy.room == 4)
      g_foxy.goingback = true;
    if (g_foxy.goingback)
      --g_foxy.backtimer;
    else
      --g_foxy.movetime;

    if (g_foxy.movetime < 0)
    {
      if (g_foxy.room == 2)
        g_foxy.movetime = 200 + (rand() % 400);
      else
        g_foxy.movetime = g_foxy.mymovetime;
      switch (g_foxy.room)
      {
        case 0: g_foxy.room = 1; break;
        case 1: g_foxy.room = 2; break;
        case 2: g_foxy.room = 3; break;
        case 3:
          g_foxy.room = 4;
          if (!g_left_door_closed)
          {
            g_foxy.active = false;
            start_jumpscare(21);  // spr_jumpscare_foxy
            return;
          }
          break;
      }
      nx_logf("gfx: foxy room %d", g_foxy.room);
    }

    if (g_foxy.backtimer < 0)
    {
      g_foxy.backtimer = g_foxy.mybacktimer;
      if (g_foxy.room == 4)
      {
        g_foxy.movetime = g_foxy.mymovetime;
        g_foxy.room = 0;
        g_foxy.goingback = false;
        nx_log("gfx: foxy leaves");
      }
    }
  }

  // obj_chica Step: fixed path to the right door.
  void step_chica(void)
  {
    if (!g_chica.active)
      return;
    if (g_right_door_closed && g_chica.room == 5)
      g_chica.goingback = true;
    if (g_chica.goingback)
      --g_chica.backtimer;
    else
      --g_chica.movetime;

    if (g_chica.movetime < 0)
    {
      g_chica.movetime = g_chica.mymovetime;
      switch (g_chica.room)
      {
        case 0: g_chica.room = 1; break;
        case 1: g_chica.room = 2; break;
        case 2: g_chica.room = 3; break;
        case 3: g_chica.room = 4; break;
        case 4:
          g_chica.room = 5;
          if (g_light[1])
            g_right_light_broken = true;
          break;
        case 5:
          g_chica.room = 6;
          break;
        case 6:
          g_chica.active = false;
          start_jumpscare(20);  // spr_jumpscare_chica
          return;
      }
      nx_logf("gfx: chica room %d", g_chica.room);
    }

    if (g_chica.backtimer < 0)
    {
      g_chica.backtimer = g_chica.mybacktimer;
      if (g_chica.room == 4 || g_chica.room == 5)
      {
        g_chica.movetime = g_chica.mymovetime;
        g_chica.room = 1;
        g_chica.goingback = false;
        nx_log("gfx: chica leaves");
      }
    }
  }

  // obj_bonnie Step: a fixed path to the left door. A closed left door makes
  // it go back after backtimer steps; an open one lets it reach myroom 6 and
  // then jumpscare.
  void step_bonnie(float left_door_pos)
  {
    if (!g_bonnie.active)
      return;
    // obj_doors sets goingback while the left door is closing or closed, and
    // it stays set until the animatronic leaves. Latch it here.
    if (g_left_door_closed && g_bonnie.room == 5)
      g_bonnie.goingback = true;
    if (g_bonnie.goingback)
      --g_bonnie.backtimer;
    else
      --g_bonnie.movetime;

    if (g_bonnie.movetime < 0)
    {
      g_bonnie.movetime = g_bonnie.mymovetime;
      switch (g_bonnie.room)
      {
        case 0: g_bonnie.room = 1; break;
        case 1: g_bonnie.room = (rand() & 1) ? 3 : 2; break;
        case 2: g_bonnie.room = (rand() & 1) ? 3 : 1; break;
        case 3: g_bonnie.room = 4; break;
        case 4:
          g_bonnie.room = 5;
          if (g_light[0])
            g_left_light_broken = true;
          break;
        case 5:
          g_bonnie.room = 6;
          break;
        case 6:
          g_bonnie.active = false;
          start_jumpscare(19);  // spr_jumpscare_bonnie
          return;
      }
      nx_logf("gfx: bonnie room %d", g_bonnie.room);
    }

    if (g_bonnie.backtimer < 0)
    {
      g_bonnie.backtimer = g_bonnie.mybacktimer;
      if (g_bonnie.room == 4 || g_bonnie.room == 5)
      {
        g_bonnie.movetime = g_bonnie.mymovetime;
        g_bonnie.room = 1;
        g_bonnie.goingback = false;
        nx_log("gfx: bonnie leaves");
      }
    }
    (void)left_door_pos;
  }

  // Rounded up to 4096: Eden hangs in dkMemBlockCreate for other sizes.
  DkMemBlock make_block(dk::Device device, unsigned size, unsigned flags)
  {
    const unsigned rounded = (size + 0xFFFu) & ~0xFFFu;
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, device, rounded);
    maker.flags = flags;
    return dkMemBlockCreate(&maker);
  }

  void load_shader(dk::Shader& shader, const unsigned char* code, unsigned size, unsigned& offset)
  {
    offset = (offset + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
    std::memcpy(static_cast<unsigned char*>(dkMemBlockGetCpuAddr(g_code_mem)) + offset, code, size);
    dk::ShaderMaker{g_code_mem, offset}.initialize(shader);
    offset += size;
  }

  // Record a textured quad that fills the viewport. Mirrored sprites use the
  // flipped vertex buffer.
  void record_quad(float x, float y, float w, float h, unsigned texture, bool mirrored)
  {
    g_cmdbuf.setViewports(0, {{x, y, w, h, 0.0f, 1.0f}});
    g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(texture, 0));
    g_cmdbuf.bindVtxBuffer(0, dkMemBlockGetGpuAddr(g_data_mem) + (mirrored ? FLIP_OFF : VERTEX_OFF),
                           sizeof(QUAD));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
  }
}

extern "C" int nx_gfx_init(NxPack* pack)
{
  if (!pack || pack->image_count == 0)
    return 13;
  if (pack->image_count > MAX_IMAGES)
    return 12;
  if (pack->instance_count > MAX_INSTANCES)
    return 14;

  g_image_count = pack->image_count;
  g_instance_count = pack->instance_count;
  g_room_w = pack->width;
  srand(static_cast<unsigned>(svcGetSystemTick()));
  nx_logf("gfx: pack %u images, %u instances, room %ux%u",
          g_image_count, g_instance_count, pack->width, pack->height);

  nx_log("gfx: device");
  g_device = dk::DeviceMaker{}.create();
  if (!g_device)
    return 1;

  nx_log("gfx: queue");
  g_queue = dk::QueueMaker{g_device}.setFlags(DkQueueFlags_Graphics).create();
  if (!g_queue)
    return 6;

  nx_log("gfx: cmd buf");
  g_cmdbuf = dk::CmdBufMaker{g_device}.create();
  if (!g_cmdbuf)
    return 5;

  nx_log("gfx: command memory");
  g_cmd_mem = make_block(g_device, CMD_SIZE, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  if (!g_cmd_mem)
    return 4;
  g_cmdbuf.addMemory(g_cmd_mem, 0, CMD_SIZE);

  nx_log("gfx: data memory");
  g_data_mem = make_block(g_device, DATA_SIZE, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  if (!g_data_mem)
    return 7;

  nx_log("gfx: shader memory");
  g_code_mem = make_block(g_device, CODE_SIZE,
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
  if (!g_code_mem)
    return 8;

  nx_log("gfx: shaders");
  unsigned code_offset = 0;
  load_shader(g_vert, sprite_vert_dksh, sprite_vert_dksh_size, code_offset);
  load_shader(g_frag, sprite_frag_dksh, sprite_frag_dksh_size, code_offset);

  nx_log("gfx: framebuffer layout");
  dk::ImageLayout fb_layout;
  dk::ImageLayoutMaker{g_device}
      .setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent)
      .setFormat(DkImageFormat_RGBA8_Unorm)
      .setDimensions(FB_WIDTH, FB_HEIGHT)
      .initialize(fb_layout);

  unsigned fb_size = fb_layout.getSize();
  unsigned fb_align = fb_layout.getAlignment();
  fb_size = (fb_size + fb_align - 1) & ~(fb_align - 1);

  nx_log("gfx: framebuffer memory");
  g_fb_mem = make_block(g_device, FB_NUM * fb_size, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
  if (!g_fb_mem)
    return 2;
  for (unsigned i = 0; i < FB_NUM; ++i)
    g_fbs[i].initialize(fb_layout, g_fb_mem, i * fb_size);

  // Every pack image becomes one texture and one image descriptor.
  nx_log("gfx: textures");
  unsigned char* data_cpu = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(g_data_mem));
  const DkGpuAddr data_gpu = dkMemBlockGetGpuAddr(g_data_mem);

  for (unsigned i = 0; i < g_image_count; ++i)
  {
    const NxPackImage& img = pack->images[i];
    // Block-linear image plus a copy from a linear buffer. Sampling a
    // pitch-linear texture gave garbage for any width whose pitch was not a
    // nice power of two, so every texture uses the standard 2D engine path.
    dk::ImageLayout layout;
    dk::ImageLayoutMaker{g_device}
        .setFlags(DkImageFlags_Usage2DEngine)
        .setFormat(DkImageFormat_RGBA8_Unorm)
        .setDimensions(img.width, img.height)
        .initialize(layout);

    g_image_mems[i] = make_block(g_device, layout.getSize(),
                                 DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!g_image_mems[i])
      return 9;
    g_images[i].initialize(layout, g_image_mems[i], 0);

    const unsigned bytes = img.width * img.height * 4;
    DkMemBlock staging = make_block(g_device, bytes, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!staging)
      return 11;
    unsigned char* cpu = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(staging));
    if (!cpu)
      return 11;
    std::memcpy(cpu, img.pixels, bytes);
    armDCacheFlush(cpu, bytes);

    dk::ImageView dst{g_images[i]};
    DkCopyBuf src{dkMemBlockGetGpuAddr(staging), 0, 0};
    DkImageRect rect{0, 0, 0, img.width, img.height, 1};
    dkCmdBufCopyBufferToImage(g_cmdbuf, &src, &dst, &rect, 0);
    g_queue.submitCommands(g_cmdbuf.finishList());
    g_queue.waitIdle();
    dkMemBlockDestroy(staging);

    dk::ImageView view{g_images[i]};
    dk::ImageDescriptor desc;
    desc.initialize(view, false, false);
    std::memcpy(data_cpu + i * 32, &desc, sizeof(desc));
    nx_logf("gfx: image %u %ux%u %s", i, img.width, img.height, img.name);
  }

  dk::Sampler sampler;
  sampler.setFilter(DkFilter_Linear, DkFilter_Linear);
  sampler.setWrapMode(DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge);
  dk::SamplerDescriptor sampler_desc;
  sampler_desc.initialize(sampler);
  std::memcpy(data_cpu + g_image_count * 32, &sampler_desc, sizeof(sampler_desc));
  std::memcpy(data_cpu + VERTEX_OFF, QUAD, sizeof(QUAD));
  std::memcpy(data_cpu + FLIP_OFF, QUAD_FLIP, sizeof(QUAD_FLIP));
  nx_log("gfx: descriptors written");

  nx_log("gfx: swapchain");
  DkImage const* images[FB_NUM] = {&g_fbs[0], &g_fbs[1]};
  g_swapchain = dk::SwapchainMaker{g_device, nwindowGetDefault(), images, FB_NUM}.create();
  if (!g_swapchain)
    return 3;
  nx_logf("gfx: swapchain %u images", FB_NUM);

  // Fit the 512x360 game view on screen, centred.
  const float scale_x = static_cast<float>(FB_WIDTH) / VIEW_W;
  const float scale_y = static_cast<float>(FB_HEIGHT) / VIEW_H;
  const float scale = scale_x < scale_y ? scale_x : scale_y;
  const float off_x = (FB_WIDTH - VIEW_W * scale) / 2.0f;
  const float off_y = (FB_HEIGHT - VIEW_H * scale) / 2.0f;
  g_scale = scale;
  g_off_x = off_x;
  g_off_y = off_y;
  nx_logf("gfx: view scale %.3f offset %.1f %.1f", scale, off_x, off_y);

  nx_log("gfx: draw lists");
  // Common state for every list.
  auto common_state = [&]() {
    dk::RasterizerState rasterizer;
    dk::ColorState color_state;
    dk::ColorWriteState write_state;
    g_cmdbuf.barrier(DkBarrier_None, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image);
    g_cmdbuf.bindShaders(DkStageFlag_GraphicsMask, {&g_vert, &g_frag});
    g_cmdbuf.bindImageDescriptorSet(data_gpu, g_image_count);
    g_cmdbuf.bindSamplerDescriptorSet(data_gpu + g_image_count * 32, 1);
    g_cmdbuf.bindRasterizerState(rasterizer);
    g_cmdbuf.bindColorState(color_state);
    g_cmdbuf.bindColorWriteState(write_state);
    g_cmdbuf.bindVtxBuffer(0, data_gpu + VERTEX_OFF, sizeof(QUAD));
    g_cmdbuf.bindVtxAttribState({ATTRIBS[0], ATTRIBS[1]});
    g_cmdbuf.bindVtxBufferState({BUFFERS[0]});
    // Everything stays inside the game view, so the bars never show art.
    g_cmdbuf.setScissors(0, {{static_cast<unsigned>(off_x), static_cast<unsigned>(off_y),
                              static_cast<unsigned>(VIEW_W * scale),
                              static_cast<unsigned>(VIEW_H * scale)}});
  };

  // One target list per framebuffer: bind it and clear it.
  for (unsigned i = 0; i < FB_NUM; ++i)
  {
    dk::ImageView target{g_fbs[i]};
    dkCmdBufBindRenderTarget(g_cmdbuf, &target, nullptr);
    g_cmdbuf.setScissors(0, {{0, 0, FB_WIDTH, FB_HEIGHT}});
    g_cmdbuf.clearColor(0, DkColorMask_RGBA, 0.05f, 0.05f, 0.08f, 1.0f);
    g_target_lists[i] = g_cmdbuf.finishList();
  }

  unsigned total_lists = 0;
  unsigned animated = 0;
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const NxPackInstance& inst = pack->instances[i];
    unsigned frames = inst.frame_count;
    if (frames > MAX_FRAMES)
      frames = MAX_FRAMES;
    g_instance_frames[i] = frames;
    g_instance_frame_idx[i] = inst.initial_frame < frames ? inst.initial_frame : 0;
    g_instance_acc[i] = 0;
    g_anim_speeds[i] = inst.speed_milli;
    g_role[i] = (inst.flags >> 1) & 0x1Fu;  // roles go up to 17
    g_door_pos[i] = static_cast<float>(g_instance_frame_idx[i]);
    g_door_target[i] = g_door_pos[i];
    if (inst.speed_milli != 0)
      ++animated;
    if (g_role[i])
      nx_logf("gfx: role %u at %u frames, first image %u", g_role[i], frames, inst.first_image);
    total_lists += frames;
  }
  nx_logf("gfx: %u instance lists, %u animated", total_lists, animated);

  // HUD sprites are drawn at view coordinates, so they never scroll. The
  // jumpscare and ending fill the view: 512x360 in the game.
  auto is_hud = [](unsigned role) {
    return role == 11 || role == 12 || role == 13 || role == 15 || role == 16 || role == 17 ||
           role == 18 || role == 19 || role == 20 || role == 21;
  };

  // Room sprites scroll with the view: one set of lists per camera step.
  for (unsigned k = 0; k < CAM_STEPS; ++k)
  {
    const float cam = k < CAM_STEPS - 1 ? k * 20.0f : static_cast<float>(pack->width) - VIEW_W;
    common_state();
    record_quad(off_x - cam * scale, off_y, pack->width * scale, pack->height * scale, 0, false);
    g_world_bg[k] = g_cmdbuf.finishList();

    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      if (is_hud(g_role[i]))
        continue;
      const NxPackInstance& inst = pack->instances[i];
      for (unsigned f = 0; f < g_instance_frames[i]; ++f)
      {
        const NxPackImage& img = pack->images[inst.first_image + f];
        const bool mirrored = (inst.flags & 1u) != 0;
        // Mirrored sprites pivot around the origin.
        const int left = mirrored ? inst.x - (static_cast<int>(img.width) - static_cast<int>(img.origin_x))
                                  : inst.x - static_cast<int>(img.origin_x);
        const float dx = off_x + (static_cast<float>(left) - cam) * scale;
        const float dy = off_y + (inst.y - static_cast<int>(img.origin_y)) * scale;
        common_state();
        record_quad(dx, dy, img.width * scale, img.height * scale, inst.first_image + f, mirrored);
        g_world_lists[k][i][f] = g_cmdbuf.finishList();
      }
    }
  }

  // HUD lists, fixed to the view.
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    if (!is_hud(g_role[i]))
      continue;
    const NxPackInstance& inst = pack->instances[i];
    for (unsigned f = 0; f < g_instance_frames[i]; ++f)
    {
      const NxPackImage& img = pack->images[inst.first_image + f];
      const bool mirrored = (inst.flags & 1u) != 0;
      float dx = off_x + (inst.x - static_cast<int>(img.origin_x)) * scale;
      float dy = off_y + (inst.y - static_cast<int>(img.origin_y)) * scale;
      float dw = img.width * scale;
      float dh = img.height * scale;
      if (g_role[i] == 17 || g_role[i] == 18 || g_role[i] == 19 || g_role[i] == 20 || g_role[i] == 21)
      {
        // obj_jumpscare and obj_6am draw at the view origin; the art fills
        // the 512x360 view.
        dx = off_x;
        dy = off_y;
        dw = VIEW_W * scale;
        dh = VIEW_H * scale;
      }
      common_state();
      record_quad(dx, dy, dw, dh, inst.first_image + f, mirrored);
      g_instance_lists[i][f] = g_cmdbuf.finishList();
    }
  }

  // White pixel for the digit quads, then one list per digit and slot.
  for (unsigned i = 0; i < pack->image_count; ++i)
  {
    if (strcmp(pack->images[i].name, "white") == 0)
      g_white_image = i;
    if (strcmp(pack->images[i].name, "black") == 0)
      g_black_image = i;
  }
  if (g_black_image == 0)
    nx_log("gfx: black image not found");
  else
    nx_logf("gfx: black image %u", g_black_image);
  // Black cover for the stage under the jumpscare and ending art.
  {
    common_state();
    record_quad(off_x, off_y, VIEW_W * scale, VIEW_H * scale, g_black_image, false);
    g_mask_list = g_cmdbuf.finishList();
  }
  for (unsigned slot = 0; slot < 3; ++slot)
    for (unsigned d = 0; d < 10; ++d)
    {
      for (unsigned row = 0; row < DIGIT_H; ++row)
        for (unsigned col = 0; col < DIGIT_W; ++col)
        {
          if ((DIGITS[d][row] & (0x10u >> col)) == 0)
            continue;
          const float dx = off_x + (44.0f + slot * DIGIT_STEP + col * DIGIT_SCALE) * scale;
          const float dy = off_y + (300.0f + row * DIGIT_SCALE) * scale;
          common_state();
          record_quad(dx, dy, DIGIT_SCALE * scale, DIGIT_SCALE * scale, g_white_image, false);
        }
      g_digit_lists[slot][d] = g_cmdbuf.finishList();
    }

  // Create events first, so the test builds can override the timers.
  bonnie_create();
  chica_create();
  foxy_create();

#ifdef FNIA_AUTO_TEST
  nx_logf("gfx: auto test %d", FNIA_AUTO_TEST);
#endif
#if FNIA_AUTO_TEST == 1
  g_powercounter = 2;  // test: power out in about 33 s
#elif FNIA_AUTO_TEST == 2
  g_hours = 4;         // test: 6 AM in 10 steps
  g_alarm = 1890;
#elif FNIA_AUTO_TEST == 3
  g_state = ST_POWEROUT;  // test: power-out screen from the first frame
  g_door_speed = 0.4f;
#elif FNIA_AUTO_TEST == 4
  g_state = ST_POWEROUT;  // test: hold the first power-out frame
  g_door_speed = 0.4f;
#elif FNIA_AUTO_TEST == 5
  g_state = ST_INTERRUPTED;  // test: show the ending animation
  g_intr_frame = 1;
#elif FNIA_AUTO_TEST == 6
  g_state = ST_JUMPSCARE;  // test: show the jumpscare animation
  g_jump_frame = 8;
#elif FNIA_AUTO_TEST == 7
  // test: view panned to the right end (view_xview = 288)
  g_cam = static_cast<float>(pack->width) - VIEW_W;
  g_slide = g_cam + VIEW_W * 0.5f;
  g_cam_index = CAM_STEPS - 1;
#elif FNIA_AUTO_TEST == 8
  // test: Bonnie at the left door with the door open -> jumpscare in ~2 s
  g_bonnie.room = 5;
  g_bonnie.movetime = 60;
  g_bonnie.mymovetime = 60;
#elif FNIA_AUTO_TEST == 9
  // test: hold a Bonnie jumpscare frame
  g_scare_role = 19;
  g_state = ST_JUMPSCARE;
  g_jump_frame = 4;
#elif FNIA_AUTO_TEST == 10
  // test: Bonnie waits at the open left door; the door closes after 30 steps
  g_bonnie.room = 5;
  g_bonnie.movetime = 300;
  g_bonnie.mymovetime = 300;
  g_bonnie.mybacktimer = 60;
  g_bonnie.backtimer = 60;
#elif FNIA_AUTO_TEST == 11
  // test: Chica at the right door with the door open -> jumpscare in ~1 s
  g_chica.room = 5;
  g_chica.movetime = 60;
  g_chica.mymovetime = 60;
#elif FNIA_AUTO_TEST == 12
  // test: Chica waits at the open right door; the door closes after 30 steps
  g_chica.room = 5;
  g_chica.movetime = 300;
  g_chica.mymovetime = 300;
  g_chica.mybacktimer = 60;
  g_chica.backtimer = 60;
#elif FNIA_AUTO_TEST == 13
  // test: hold a Chica jumpscare frame
  g_scare_role = 20;
  g_state = ST_JUMPSCARE;
  g_jump_frame = 4;
#elif FNIA_AUTO_TEST == 14
  // test: Foxy waits behind the closed left door, then leaves
  g_foxy.room = 4;
  g_foxy.movetime = 300;
  g_foxy.mymovetime = 300;
  g_foxy.mybacktimer = 90;
  g_foxy.backtimer = 90;
  g_left_door_closed = true;
  g_left_can_close = false;
  g_left_can_open = true;
  for (unsigned i = 0; i < g_instance_count; ++i)
    if (g_role[i] == 1)
    {
      g_door_target[i] = 8.0f;
      g_door_pos[i] = 8.0f;
    }
#elif FNIA_AUTO_TEST == 15
  // test: Foxy behind the closed door; the door opens after 30 steps -> scare
  g_foxy.room = 4;
  g_foxy.movetime = 300;
  g_foxy.mymovetime = 300;
  g_foxy.mybacktimer = 300;
  g_foxy.backtimer = 300;
  g_left_door_closed = true;
  g_left_can_close = false;
  g_left_can_open = true;
  for (unsigned i = 0; i < g_instance_count; ++i)
    if (g_role[i] == 1)
    {
      g_door_target[i] = 8.0f;
      g_door_pos[i] = 8.0f;
    }
#elif FNIA_AUTO_TEST == 16
  // test: hold a Foxy jumpscare frame
  g_scare_role = 21;
  g_state = ST_JUMPSCARE;
  g_jump_frame = 4;
#elif FNIA_AUTO_TEST == 17
  // test: Foxy in the west hall with the left door open -> scare next tick
  g_foxy.room = 3;
  g_foxy.movetime = 60;
  g_foxy.mymovetime = 60;
#endif

  nx_log("gfx: init ok");
  return 0;
}

extern "C" void nx_gfx_frame(void)
{
  static unsigned frames = 0;
  if (frames == 0)
  {
#ifdef FNIA_AUTO_TEST
    nx_log("gfx: frame 1 (auto test build)");
#else
    nx_log("gfx: frame 1 (normal build)");
#endif
    nx_logf("gfx: state %d", static_cast<int>(g_state));
  }

  // One GameMaker step every PRESENTS_PER_STEP presents.
  if (frames % PRESENTS_PER_STEP == 0)
  {
    // obj_slidingmovement: the view pans with the mouse. The left stick does
    // the same here. It stops while a jumpscare exists.
    if (g_state != ST_JUMPSCARE && g_state != ST_INTERRUPTED)
    {
      const float sx = nx_stick_x();
      if (sx > 0.5f)
        g_slide += 20.0f;
      else if (sx < -0.5f)
        g_slide -= 20.0f;
      else
        g_slide = g_cam + VIEW_W * 0.5f;
      const float max_cam = static_cast<float>(g_room_w) - VIEW_W;
      if (g_slide < VIEW_W * 0.5f)
        g_slide = VIEW_W * 0.5f;
      if (g_slide > max_cam + VIEW_W * 0.5f)
        g_slide = max_cam + VIEW_W * 0.5f;
      g_cam = g_slide - VIEW_W * 0.5f;
      unsigned idx = static_cast<unsigned>(g_cam / 20.0f + 0.5f);
      if (idx >= CAM_STEPS)
        idx = CAM_STEPS - 1;
      g_cam_index = idx;
    }

    u64 keys = g_state == ST_PLAY ? nx_buttons() : 0;
#ifdef FNIA_AUTO_TEST
    // Test build only: press the light buttons on a timer.
    static unsigned test_step = 0;
    ++test_step;
    if (test_step % 40 == 10)
      keys |= HidNpadButton_A;
    if (test_step % 40 == 30)
      keys |= HidNpadButton_B;
    if (test_step == 50)
      keys |= HidNpadButton_X;  // close the vent once and keep it closed
#endif
    // A and B are the light buttons; a light turns the other one off.
    if (keys & HidNpadButton_A)
    {
      // obj_buttons_light: an animatronic at the door (myroom 6) blocks it.
      if (g_bonnie.room == 6 || g_left_light_broken)
      {
        nx_log("gfx: left light blocked");
        keys &= ~HidNpadButton_A;
      }
    }
    if (keys & HidNpadButton_A)
    {
      g_light[0] = !g_light[0];
      if (g_light[0])
        g_light[1] = false;
      g_poweruse += g_light[0] ? 1 : -1;
      nx_logf("gfx: left light %d", g_light[0] ? 1 : 0);
    }
    if (keys & HidNpadButton_B)
    {
      // obj_buttons_light: Chica at the door (myroom 6) blocks the right light.
      if (g_chica.room == 6 || g_right_light_broken)
      {
        nx_log("gfx: right light blocked");
        keys &= ~HidNpadButton_B;
      }
    }
    if (keys & HidNpadButton_B)
    {
      g_light[1] = !g_light[1];
      if (g_light[1])
        g_light[0] = false;
      g_poweruse += g_light[1] ? 1 : -1;
      nx_logf("gfx: right light %d", g_light[1] ? 1 : 0);
    }
    if (keys & (HidNpadButton_L | HidNpadButton_R | HidNpadButton_X))
    {
      g_light[0] = false;
      g_light[1] = false;
    }
    // L closes/opens the left door, R the right door (obj_doors buttons).
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      if ((role == 1 && (keys & HidNpadButton_L)) || (role == 2 && (keys & HidNpadButton_R)) ||
          (role == 9 && (keys & HidNpadButton_X)))
      {
        // obj_buttons_doors only closes a door that is fully open, and only
        // opens one that is fully closed.
        if (role == 1)
        {
          if (!g_left_door_closed && !g_left_can_close)
            continue;
          if (g_left_door_closed && !g_left_can_open)
            continue;
          g_left_door_closed = !g_left_door_closed;
          if (g_left_door_closed)
            g_left_can_close = false;
          else
          {
            g_left_can_open = false;
            g_left_door_opening = true;  // obj_doors checks Foxy here
          }
        }
        else if (role == 2)
        {
          if (!g_right_door_closed && !g_right_can_close)
            continue;
          if (g_right_door_closed && !g_right_can_open)
            continue;
          g_right_door_closed = !g_right_door_closed;
          if (g_right_door_closed)
            g_right_can_close = false;
          else
            g_right_can_open = false;
        }
        // obj_door_vent clamps at image_index 8, the side doors at their last frame.
        const float closed = role == 9 ? 8.0f
                                       : static_cast<float>(g_instance_frames[i] ? g_instance_frames[i] - 1 : 0);
        if (role == 1)
          g_door_target[i] = g_left_door_closed ? closed : 0.0f;
        else if (role == 2)
          g_door_target[i] = g_right_door_closed ? closed : 0.0f;
        else
          g_door_target[i] = g_door_target[i] > 0.0f ? 0.0f : closed;
        g_poweruse += g_door_target[i] > 0.0f ? 1 : -1;
        nx_logf("gfx: door %u target %d", role, static_cast<int>(g_door_target[i]));
      }
    }
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      if (role == 1 || role == 2 || role == 9)
      {
        // Door step: move image_index toward the target at 0.8 per step.
        if (g_door_pos[i] < g_door_target[i])
          g_door_pos[i] = g_door_pos[i] + g_door_speed > g_door_target[i] ? g_door_target[i]
                                                                      : g_door_pos[i] + g_door_speed;
        else if (g_door_pos[i] > g_door_target[i])
          g_door_pos[i] = g_door_pos[i] - g_door_speed < g_door_target[i] ? g_door_target[i]
                                                                      : g_door_pos[i] - g_door_speed;
        unsigned idx = static_cast<unsigned>(g_door_pos[i] + 0.5f);
        if (idx >= g_instance_frames[i])
          idx = g_instance_frames[i] ? g_instance_frames[i] - 1 : 0;
        g_instance_frame_idx[i] = idx;
        // obj_doors: a door that stops at an end unlocks the other button.
        if (role == 1)
        {
          if (g_door_pos[i] <= 0.0f)
          {
            g_left_can_close = true;
            // obj_doors: a fully opened left door scares you if Foxy waited
            // behind it.
            if (g_left_door_opening)
            {
              g_left_door_opening = false;
              if (g_foxy.goingback && g_foxy.room == 4)
              {
                g_foxy.active = false;
                start_jumpscare(21);
              }
            }
          }
          if (g_door_pos[i] >= 8.0f)
            g_left_can_open = true;
        }
        else if (role == 2)
        {
          if (g_door_pos[i] <= 0.0f)
            g_right_can_close = true;
          if (g_door_pos[i] >= 8.0f)
            g_right_can_open = true;
        }
        continue;
      }
      if (role == 14)
      {
        g_instance_frame_idx[i] = g_powerout_frame < g_instance_frames[i] ? g_powerout_frame : 0;
        continue;
      }
      if (role == 15)
      {
        g_instance_frame_idx[i] = g_6am_frame < g_instance_frames[i] ? g_6am_frame : 0;
        continue;
      }
      if (role == 16)
        continue;
      if (role == 17 || role == 19 || role == 20 || role == 21)
      {
        g_instance_frame_idx[i] = g_jump_frame < g_instance_frames[i] ? g_jump_frame : 0;
        continue;
      }
      if (role == 18)
      {
        g_instance_frame_idx[i] = g_intr_frame < g_instance_frames[i] ? g_intr_frame : 0;
        continue;
      }
      if (role == 11)
      {
        g_instance_frame_idx[i] = g_poweruse < static_cast<int>(g_instance_frames[i])
                                      ? static_cast<unsigned>(g_poweruse) : 0;
        continue;
      }
      if (role == 12)
      {
        g_instance_frame_idx[i] = g_hours < static_cast<int>(g_instance_frames[i])
                                      ? static_cast<unsigned>(g_hours) : 0;
        continue;
      }
      if (role == 13)
        continue;
      if (role >= 7 && role <= 8)
      {
        // Light buttons: left 0/1, right 2/3 (on = odd frame).
        const unsigned on_frame = role == 7 ? 1 : 3;
        const unsigned off_frame = role == 7 ? 0 : 2;
        unsigned want = g_light[role - 7] ? on_frame : off_frame;
        if (want >= g_instance_frames[i])
          want = 0;
        g_instance_frame_idx[i] = want;
        continue;
      }
      if (role == 3 || role == 4 || role == 10)
      {
        // Button frames from obj_buttons_doors and obj_button_vent:
        // left 0 open / 1 closed, right 2 open / 3 closed, vent 2 open / 3 closed.
        const unsigned open_frame = role == 3 ? 0 : 2;
        const unsigned closed_frame = role == 3 ? 1 : 3;
        const unsigned door_role = role == 10 ? 9 : role - 2;
        for (unsigned d = 0; d < g_instance_count; ++d)
          if (g_role[d] == door_role)
          {
            unsigned want = g_door_target[d] > 0.0f ? closed_frame : open_frame;
            if (want >= g_instance_frames[i])
              want = 0;
            g_instance_frame_idx[i] = want;
            break;
          }
        continue;
      }
      const int speed = g_anim_speeds[i];
      if (speed == 0)
        continue;
      int acc = g_instance_acc[i] + speed;
      while (acc >= 1000)
      {
        acc -= 1000;
        unsigned idx = g_instance_frame_idx[i] + 1;
        g_instance_frame_idx[i] = idx >= g_instance_frames[i] ? 0 : idx;
      }
      while (acc <= -1000)
      {
        acc += 1000;
        unsigned idx = g_instance_frame_idx[i];
        g_instance_frame_idx[i] = idx == 0 ? g_instance_frames[i] - 1 : idx - 1;
      }
      g_instance_acc[i] = acc;
    }

    // obj_power step: clamp poweruse, drain by the real table, count down.
    if (g_poweruse > 4)
      g_poweruse = 4;
    if (g_poweruse < 0)
      g_poweruse = 0;
    static const float DRAIN[5] = {0.002f, 0.009f, 0.016f, 0.022f, 0.028f};
    g_mypower -= DRAIN[g_poweruse];
    if (g_mypower < 0.0f)
    {
      if (g_powercounter > 0)
      {
        --g_powercounter;
        nx_logf("gfx: power %d", g_powercounter);
      }
      g_mypower = 1.0f;
    }

    // obj_controller alarm[0] = 1900 steps, then hours += 1.
    if (++g_alarm >= 1900)
    {
      g_alarm = 0;
      if (g_hours < 5)
      {
        ++g_hours;
        nx_logf("gfx: hour %d", g_hours);
      }
    }

    // obj_controller: if hours = 5, create obj_6am.
    if (g_hours == 5 && g_state == ST_PLAY)
    {
      g_state = ST_SIXAM;
      g_state_timer = 0;
      g_6am_frame = 0;
      nx_log("gfx: 6am");
    }

    // obj_power: mypowercounter < 1 creates obj_powerout.
    if (g_state == ST_PLAY && g_powercounter < 1)
    {
      g_state = ST_POWEROUT;
      g_state_timer = 0;
      g_powerout_frame = 0;
      g_door_speed = 0.4f;  // obj_powerout: with obj_doors image_speed = -0.4
      g_light[0] = false;
      g_light[1] = false;
      for (unsigned i = 0; i < g_instance_count; ++i)
        if (g_role[i] == 1 || g_role[i] == 2 || g_role[i] == 9)
          g_door_target[i] = 0.0f;
      nx_log("gfx: power out");
    }

    if (g_state == ST_POWEROUT)
    {
      // alarm[0] = 700 -> frame 1, flicker, alarm[2] = 900 -> frame 2,
      // alarm[3] = 200 + random(200) -> jumpscare.
      ++g_state_timer;
#if FNIA_AUTO_TEST == 4
      g_state_timer = 1;  // test: hold frame 0
#endif
      if (g_state_timer == 700)
      {
        g_powerout_frame = 1;
        g_flicker = 0;
      }
      else if (g_state_timer > 700 && g_state_timer < 900)
      {
        if (++g_flicker >= 8)
        {
          g_flicker = 0;
          g_powerout_frame = g_powerout_frame ? 0 : 1;
        }
      }
      else if (g_state_timer == 900)
        g_powerout_frame = 2;
      else if (g_state_timer > 1150)
      {
        g_state = ST_JUMPSCARE;
        g_state_timer = 0;
        g_jump_frame = 0;
        nx_log("gfx: jumpscare");
      }
    }
    else if (g_state == ST_JUMPSCARE)
    {
      ++g_state_timer;
      g_jump_frame = g_state_timer / 2;
#if FNIA_AUTO_TEST == 6 || FNIA_AUTO_TEST == 9 || FNIA_AUTO_TEST == 13 || FNIA_AUTO_TEST == 16
      g_jump_frame = FNIA_AUTO_TEST == 6 ? 8 : 4;  // test: hold a jumpscare frame
#else
      if (g_jump_frame >= g_scare_frames)
      {
        // obj_jumpscare: image_index > 10.2 -> sprite_index = spr_interrupted.
        g_state = ST_INTERRUPTED;
        g_state_timer = 0;
        g_intr_frame = 0;
        nx_log("gfx: interrupted");
      }
#endif
    }
    else if (g_state == ST_INTERRUPTED)
    {
      ++g_state_timer;
      if (g_state_timer % 2 == 0 && g_intr_frame < 5)
        ++g_intr_frame;
    }
    else if (g_state == ST_SIXAM)
    {
      // obj_6am alarm[0] = 6: myimg += 1 up to 10.
      ++g_state_timer;
      if (g_state_timer % 6 == 0 && g_6am_frame < 10)
        ++g_6am_frame;
    }

#if FNIA_AUTO_TEST == 10
    // test: the player closes the left door 30 steps in
    {
      static unsigned t10 = 0;
      if (++t10 == 30)
      {
        g_left_door_closed = true;
        g_left_can_close = false;
        for (unsigned i = 0; i < g_instance_count; ++i)
          if (g_role[i] == 1)
            g_door_target[i] = 8.0f;
        nx_log("gfx: test door closed");
      }
    }
#endif
#if FNIA_AUTO_TEST == 15
    // test: the player opens the left door 30 steps in
    {
      static unsigned t15 = 0;
      if (++t15 == 30)
      {
        g_left_door_closed = false;
        g_left_can_open = false;
        g_left_door_opening = true;
        for (unsigned i = 0; i < g_instance_count; ++i)
          if (g_role[i] == 1)
            g_door_target[i] = 0.0f;
        nx_log("gfx: test door opened");
      }
    }
#endif
#if FNIA_AUTO_TEST == 12
    // test: the player closes the right door 30 steps in
    {
      static unsigned t12 = 0;
      if (++t12 == 30)
      {
        g_right_door_closed = true;
        g_right_can_close = false;
        for (unsigned i = 0; i < g_instance_count; ++i)
          if (g_role[i] == 2)
            g_door_target[i] = 8.0f;
        nx_log("gfx: test right door closed");
      }
    }
#endif

    if (g_state == ST_PLAY)
    {
      float left_pos = 0.0f;
      for (unsigned i = 0; i < g_instance_count; ++i)
        if (g_role[i] == 1)
          left_pos = g_door_pos[i];
      step_bonnie(left_pos);
      step_chica();
      step_foxy();
    }
  }

  int slot = g_queue.acquireImage(g_swapchain);
  g_queue.submitCommands(g_target_lists[slot]);
  g_queue.submitCommands(g_world_bg[g_cam_index]);
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const unsigned role = g_role[i];
    if (role == 11 || role == 12 || role == 13 || role == 15 || role == 16 || role == 17 || role == 18 ||
        role == 19 || role == 20 || role == 21)
      continue;  // HUD pass below
    if ((role == 5 && !g_light[0]) || (role == 6 && !g_light[1]))
      continue;
    if (role == 14 && g_state != ST_POWEROUT)
      continue;
    // obj_power destroys the doors, buttons and vent when the power runs out.
    if (g_state != ST_PLAY && role >= 1 && role <= 10)
      continue;
    g_queue.submitCommands(g_world_lists[g_cam_index][i][g_instance_frame_idx[i]]);
  }
  if (g_mask_list && (g_state == ST_JUMPSCARE || g_state == ST_INTERRUPTED))
    g_queue.submitCommands(g_mask_list);
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const unsigned role = g_role[i];
    if (role == 14)
      continue;  // room overlay, drawn in the world pass
    if ((role == 15 || role == 16) && g_state != ST_SIXAM)
      continue;
    if (role == 17 && (g_state != ST_JUMPSCARE || g_scare_role != 17))
      continue;
    if (role == 19 && (g_state != ST_JUMPSCARE || g_scare_role != 19))
      continue;
    if (role == 20 && (g_state != ST_JUMPSCARE || g_scare_role != 20))
      continue;
    if (role == 21 && (g_state != ST_JUMPSCARE || g_scare_role != 21))
      continue;
    if (role == 18 && g_state != ST_INTERRUPTED)
      continue;
    if ((role == 11 || role == 12 || role == 13) && g_state != ST_PLAY)
      continue;
    if (!(role == 11 || role == 12 || role == 13 || role == 15 || role == 16 || role == 17 || role == 18 ||
          role == 19 || role == 20 || role == 21))
      continue;
    g_queue.submitCommands(g_instance_lists[i][g_instance_frame_idx[i]]);
  }

  // draw_text(mypowercounter): no leading zeros, right aligned in three slots.
  if (g_state == ST_PLAY && g_powercounter >= 100)
    g_queue.submitCommands(g_digit_lists[0][(g_powercounter / 100) % 10]);
  if (g_state == ST_PLAY && g_powercounter >= 10)
    g_queue.submitCommands(g_digit_lists[1][(g_powercounter / 10) % 10]);
  if (g_state == ST_PLAY)
    g_queue.submitCommands(g_digit_lists[2][g_powercounter % 10]);

  g_queue.presentImage(g_swapchain, slot);

  if (frames == 0)
    nx_log("gfx: frame 1 presented");
  ++frames;
}

extern "C" void nx_gfx_exit(void)
{
  if (!g_device)
    return;
  g_queue.waitIdle();
  g_cmdbuf.clear();
  g_swapchain.destroy();
  for (unsigned i = 0; i < g_image_count; ++i)
    if (g_image_mems[i])
      dkMemBlockDestroy(g_image_mems[i]);
  if (g_code_mem) dkMemBlockDestroy(g_code_mem);
  if (g_data_mem) dkMemBlockDestroy(g_data_mem);
  if (g_cmd_mem) dkMemBlockDestroy(g_cmd_mem);
  if (g_fb_mem) dkMemBlockDestroy(g_fb_mem);
}
