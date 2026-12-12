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

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

#include "pack.h"
#include "shaders.h"

extern "C" void nx_log(const char* msg);
extern "C" void nx_logf(const char* fmt, ...);
extern "C" u64 nx_buttons(void);
extern "C" float nx_stick_x(void);
extern "C" float nx_stick_y(void);
extern "C" float nx_stick_rx(void);
extern "C" int nx_touch(int* x, int* y);
extern "C" void nx_snd_play(const char* name);
extern "C" void nx_snd_loop(const char* name);
extern "C" void nx_snd_stop(const char* name);
extern "C" void nx_snd_stop_all(void);
extern "C" int nx_snd_playing(const char* name);

namespace
{
  constexpr unsigned FB_NUM = 2;
  constexpr unsigned FB_WIDTH = 1280;
  constexpr unsigned FB_HEIGHT = 720;
  constexpr unsigned CMD_SIZE = 0x400000;
  // The data block holds the image descriptors (32 bytes each), the sampler,
  // then the vertex buffers. 192 images need 6144 bytes of descriptors, so the
  // vertices start at 0x2000 and the block is 16 KB.
  constexpr unsigned DATA_SIZE = 0x7000;
  constexpr unsigned CODE_SIZE = 0x2000;
  // One quad is 4 vertices of 20 bytes = 80 bytes. The slots below are 0x60
  // apart: a 0x40 spacing (from the old 16-byte vertex) made each quad
  // overwrite the next one.
  constexpr unsigned VERTEX_OFF = 0x4000;
  constexpr unsigned FLIP_OFF = 0x4060;
  // Camera area images use their own vertex buffer: the UV window moves with
  // obj_camera.offset, so the vertices are rewritten every frame.
  constexpr unsigned AREA_VERT_OFF = 0x40C0;
  constexpr unsigned CURSOR_VERT_OFF = 0x4120;
  constexpr unsigned CURSOR_BORDER_OFF = 0x4180;
  // Menu buttons at x = -48 and -16 hang off the view; these quads start at
  // the view edge with matching texture coordinates, so the crop is exact.
  constexpr unsigned MENU_VERT48_OFF = 0x41E0;
  constexpr unsigned MENU_VERT16_OFF = 0x4240;
  // Every sprite needs an alpha, for the 6 AM fade and for the soft edges of
  // the game art. The quads below hold the same corner positions and UVs with
  // alpha 0, 1/64 .. 64/64, so a draw picks the quad it needs.
  constexpr unsigned ALPHA_QUAD_OFF = 0x42A0;  // 65 quads, 5200 bytes
  constexpr unsigned ALPHA_FLIP_OFF = 0x5700;
  constexpr unsigned MAX_IMAGES = 320;  // the jumpscares add 95 frames
  constexpr unsigned MAX_INSTANCES = 128;
  constexpr unsigned MAX_FRAMES = 64;  // spr_jumpscare_springbonnie has 59 frames
  constexpr unsigned PRESENTS_PER_STEP = 2;  // 60 Hz presents, 30 Hz room speed

  struct Vertex
  {
    float x, y;
    float u, v;
    float a;
  };

  constexpr Vertex QUAD[4] = {
      {-1.0f, -1.0f, 0.0f, 1.0f, 1.0f},
      {1.0f, -1.0f, 1.0f, 1.0f, 1.0f},
      {1.0f, 1.0f, 1.0f, 0.0f, 1.0f},
      {-1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
  };

  // Mirrored quad, for image_xscale = -1. GameMaker mirrors around the origin.
  constexpr Vertex QUAD_FLIP[4] = {
      {-1.0f, -1.0f, 1.0f, 1.0f, 1.0f},
      {1.0f, -1.0f, 0.0f, 1.0f, 1.0f},
      {1.0f, 1.0f, 0.0f, 0.0f, 1.0f},
      {-1.0f, 1.0f, 1.0f, 0.0f, 1.0f},
  };

  constexpr DkVtxAttribState ATTRIBS[] = {
      {0, 0, offsetof(Vertex, x), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, offsetof(Vertex, u), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
      {0, 0, offsetof(Vertex, a), DkVtxAttribSize_1x32, DkVtxAttribType_Float, 0},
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
  float g_inst_left[MAX_INSTANCES] = {};    // room x of the sprite's left edge
  float g_inst_w[MAX_INSTANCES] = {};       // sprite width
  float g_door_pos[MAX_INSTANCES] = {};     // image_index, fractional
  float g_door_target[MAX_INSTANCES] = {};  // 0 open .. frame_count-1 closed
  unsigned g_instance_count = 0;
  constexpr float DOOR_SPEED = 0.8f;        // obj_doors image_speed
  bool g_light[2] = {false, false};         // 0 left hallway, 1 right
  bool g_light_btn[2] = {false, false};     // light button image on/off
  bool g_left_doorscare_sound = true;       // global.playleftdoorscaresound
  bool g_right_doorscare_sound = true;

  // obj_power and obj_hours state, from their real code.
  int g_poweruse = 0;                       // global.poweruse, 0..4
  float g_mypower = 0.0f;                   // obj_power.mypower starts unset (0)
  int g_powercounter = 100;                 // mypowercounter
  int g_hours = 0;                          // obj_controller.hours
  unsigned g_alarm = 0;                     // alarm[0] = 1900 steps
  unsigned g_white_image = 0;
  unsigned g_black_image = 0;
  DkCmdList g_mask_list = 0;
  DkCmdList g_fade_lists[65] = {};  // black view quad, alpha 0 .. 1
  DkCmdList g_digit_lists[3][10] = {};

  // obj_powerout and obj_6am states.
  enum State { ST_PLAY, ST_POWEROUT, ST_SIXAM, ST_JUMPSCARE, ST_INTERRUPTED };
  State g_state = ST_PLAY;
  unsigned g_state_timer = 0;
  unsigned g_powerout_frame = 0;
  unsigned g_6am_frame = 0;
  float g_6am_alpha = 0.0f;   // obj_6am alpha, +0.02 per step
  unsigned g_jump_frame = 0;
  unsigned g_intr_frame = 0;
  unsigned g_flicker = 0;
  unsigned g_powerout_scare_at = 1150;
  float g_door_speed = 0.8f;

  // obj_bonnie, from its Create and Step events.
  struct Bonnie
  {
    int room = 0;  // 0 stage, 1 dining, 2 backstage, 3 west hall 1, 4 west hall 2, 5 door, 6 scare
    int movetime = 0;
    int mymovetime = 0;
    int backtimer = 0;
    int mybacktimer = 0;
    int nextroom = 0;  // mynextroom of obj_mangle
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
  bool g_vent_can_close = true;
  bool g_vent_can_open = false;

  // obj_foxy: Pirate Cove phase 0..2, west hall 3, office door 4.
  Bonnie g_foxy;
  bool g_left_door_opening = false;  // set when the player opens the left door

  unsigned g_scare_role = 17;  // 17 freddy (power out), 19 bonnie, 20 chica, 21 foxy
  unsigned g_scare_frames = 9;
  bool g_jump_static = false;  // obj_jumpscare switched to spr_interrupted
  unsigned g_jump_a = 3;

  // obj_camera and the 13 obj_mapcamera objects, from their real code.
  constexpr unsigned R_CAM = 22;      // spr_cameraforeground, 512x360 at the view
  constexpr unsigned R_AREA0 = 23;    // 23..35, one per camera area
  constexpr unsigned R_FOXYRUN = 36;  // spr_area_2a_foxyrunning
  constexpr unsigned R_MAP = 37;      // spr_map at view + (256,192)
  constexpr unsigned R_GLITCH = 38;   // spr_cameraglitch, 512x384 at the view
  constexpr unsigned R_BTN0 = 40;     // 40..52, spr_square frame on
  constexpr unsigned R_LBL0 = 55;     // 55..67, spr_cameras frame of the button
  constexpr unsigned AREA_COUNT = 13;
  constexpr float AREA_W = 800.0f;

  // Menu screens, from the room ids the game jumps to: rm_disclaimer (10),
  // rm_information (7), rm_menu (2), rm_newspaperintro (8), rm_game (0),
  // rm_gameover (6).
  constexpr unsigned R_MENUBG = 70;      // back_menu, 510x360
  constexpr unsigned R_FULLSCREEN = 71;  // spr_fullscreen at -16,192
  constexpr unsigned R_NEWGAME = 72;     // spr_newgame at -48,224
  constexpr unsigned R_NIGHT2 = 73;      // 73..76 spr_night2..5 at -48,240..288
  constexpr unsigned R_NIGHT5 = 76;
  constexpr unsigned R_DISCBG = 80;      // bg_disclaimer
  constexpr unsigned R_WARNBTN = 81;     // spri_gotomenubutton at 320,304
  constexpr unsigned R_WARNBG = 82;      // bg_information
  constexpr unsigned R_MENUBTN = 83;     // spri_gotomenubutton at 176,288
  constexpr unsigned R_NEWSBG = 84;      // bg_newspaperintro
  constexpr unsigned R_CONTINUE = 85;    // spr_continue at 336,320
  constexpr unsigned R_DEADBG = 86;      // bg_gameover
  constexpr unsigned R_ENDING = 87;      // bg_democomeplete
  constexpr unsigned R_MENUSTATIC = 95;  // obj_menustatic, 6 frames of noise
  constexpr unsigned R_OFFICE_GOLDEN = 96;  // spr_office_goldenfreddy at 0,0
  constexpr unsigned R_MUTE = 97;  // obj_mutecallbutton at view + 16,16
  // obj_controller Draw: spr_officelights frames 2..4, the animatronic at the
  // door (Bonnie, Chica, Mangle).
  constexpr unsigned R_LIGHT_BONNIE = 88;
  constexpr unsigned R_LIGHT_CHICA = 89;
  constexpr unsigned R_LIGHT_MANGLE = 90;
  // Jumpscares of nights 3..5.
  constexpr unsigned R_SCARE_MANGLE = 92;
  constexpr unsigned R_SCARE_GOLDEN = 93;
  constexpr unsigned R_SCARE_SPRING = 94;

  struct CamArea
  {
    float x, y;   // obj_mapcamera Create position, view coordinates
    int frames;   // frames of the area sprite
  };
  // 1a, 1b, 2a, 2b, 2c, 2d, 4a, 4b, 5, 7, 8, 9, 10
  const CamArea g_areas[AREA_COUNT] = {
      {304, 180, 4}, {296, 208, 4}, {304, 308, 3}, {304, 328, 2}, {276, 248, 4},
      {428, 272, 6}, {360, 308, 2}, {360, 328, 2}, {240, 224, 2}, {412, 224, 2},
      {260, 310, 7}, {390, 288, 5}, {330, 285, 2},
  };

  struct Cam
  {
    bool up = false;          // obj_camera exists
    bool foreground = false;  // sprite_index = spr_cameraforeground
    bool pull = false;        // pulling the monitor down
    float image_index = 0.0f;
    int area = 0;             // obj_mapcamera*.on
    float offset = 0.0f;
    int move = 0;
    unsigned alarm[2] = {0, 0};
    unsigned interrupted = 0;  // interruptedimg
    float glitch = 99.0f;      // obj_cameraglitch image_index, 99 = none
    bool broken[AREA_COUNT] = {};
    unsigned broken_timer[AREA_COUNT] = {};
    bool showlights = false;   // obj_mapcamera2a alarm[1] flicker
    unsigned showlights_timer = 5;
    bool showlights8 = false;  // obj_mapcamera8 has its own flicker
    unsigned showlights8_timer = 5;
    float foxyrun = 0.0f;      // obj_camera.foxyrunninganimation
    bool foxyrunning = false;
    float cursor_x = 256.0f, cursor_y = 180.0f;
  };
  Cam g_mon;
  // The game opens on the disclaimer, then the warning, then the menu.
  enum Scene { SC_DISCLAIMER, SC_WARNING, SC_MENU, SC_NEWSPAPER, SC_NIGHT, SC_GAMEOVER, SC_ENDING };
  Scene g_scene = SC_DISCLAIMER;
  unsigned g_scene_timer = 0;
  unsigned g_menu_sel = 0;                        // 0..4, NIGHT 1..5
  float g_cursor_x = 256.0f, g_cursor_y = 180.0f;  // tap position on the screens
  unsigned g_intr_left = 0;                        // steps left of the static

  unsigned g_foxy_already_ran = 0;  // global.foxyalreadyran
  int g_mangle_room = 0;            // obj_mangle.myroom
  int g_golden_room = 0;            // obj_goldenfreddy.myroom
  int g_spring_room = 0;            // obj_springbonnie.myroom
  int g_night = 1;                  // 1..5, picked on the menu
  Bonnie g_mangle, g_golden, g_spring;

  DkCmdList g_area_lists[AREA_COUNT][MAX_FRAMES] = {};
  DkCmdList g_foxyrun_lists[MAX_FRAMES] = {};
  DkCmdList g_glitch_lists[MAX_FRAMES] = {};
  DkCmdList g_camera_static_lists[6] = {};  // spr_interrupted at alpha 0.2
  DkCmdList g_cursor_list = 0;
  DkCmdList g_menu_sel_lists[5] = {};

  // obj_freddynosenoise: seven 5x5 noses on the office poster.
  struct ScreenPoint
  {
    float x, y;
  };
  ScreenPoint g_noses[8];
  unsigned g_nose_count = 0;
  unsigned g_mute_timer = 0;  // obj_mutecallbutton alarm[0] = 1500 steps

  // obj_mutecallbutton: a right click (R3 here) or a touch on the icon stops
  // the five phone calls.
  void mute_phone_calls()
  {
    static const char* CALLS[5] = {"snd_phonecall1", "snd_phonecall2",
                                   "snd_phonecall3", "snd_phonecall4",
                                   "snd_phonecall5"};
    for (const char* call : CALLS)
      nx_snd_stop(call);
    g_mute_timer = 1500;
    nx_log("gfx: call muted");
  }

  // obj_bonnie2 Create (night 1 Bonnie; obj_bonnie is never in a room).
  void bonnie_create()
  {
    g_bonnie.mybacktimer = 125 + (rand() % 250);
    g_bonnie.backtimer = g_bonnie.mybacktimer;
    g_bonnie.mymovetime = 260 + (rand() % 785);
    g_bonnie.movetime = 450 + (rand() % 1000);
  }

  // obj_chica2 Create: Chica waits longer than Bonnie.
  void chica_create()
  {
    g_chica.mybacktimer = 250 + (rand() % 500);
    g_chica.backtimer = g_chica.mybacktimer;
    g_chica.mymovetime = 280 + (rand() % 720);
    g_chica.movetime = 800 + (rand() % 1500);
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

  // The animatronic Step events stop the scream and play their own scare
  // sound. The monitor close and the Foxy door opening only have the scream,
  // because the original creates obj_jumpscare and plays no second sound
  // there.
  void start_jumpscare(unsigned role, bool character_sound = true)
  {
    // obj_jumpscare Create: sound_stop_all, stop the breathing, play the scream.
    nx_snd_stop_all();
    nx_snd_stop("snd_breathing");
    nx_snd_play("snd_scream");
    if (character_sound)
    {
      if (role == 20)
      {
        nx_snd_stop("snd_scream");
        nx_snd_play("snd_chicajumpscare");
      }
      else if (role == 21)
      {
        nx_snd_stop("snd_scream");
        nx_snd_play("snd_foxyscare");
      }
      else if (role == R_SCARE_MANGLE)
      {
        nx_snd_stop("snd_scream");
        nx_snd_play("snd_manglescare");
      }
      else if (role == R_SCARE_GOLDEN)
      {
        nx_snd_stop("snd_scream");
        nx_snd_play("snd_goldenfreddy_death");
      }
      else if (role == R_SCARE_SPRING)
      {
        nx_snd_stop("snd_scream");
        nx_snd_play("snd_springbonniescare");
      }
    }
    // obj_camera event_user(0) destroys the monitor.
    g_mon.up = false;
    g_mon.foreground = false;
    g_mon.pull = false;
    g_mon.glitch = 99.0f;
    g_scare_role = role;
    g_scare_frames = 9;
    for (unsigned i = 0; i < g_instance_count; ++i)
      if (g_role[i] == role)
        g_scare_frames = g_instance_frames[i];
    g_state = ST_JUMPSCARE;
    g_state_timer = 0;
    g_jump_frame = 0;
    g_jump_static = false;
    g_jump_a = 3;
    g_intr_frame = 0;
    nx_logf("gfx: jumpscare %u", role);
  }

  // The scare blocks in obj_bonnie2, obj_chica2, obj_mangle, obj_foxy,
  // obj_goldenfreddy and obj_springbonnie destroy obj_camera before they test
  // instance_exists(obj_camera). Their event_user(0) call therefore never
  // runs. Each scare is only its own jumpscare and its own character sound.

  // obj_foxy Create timers.
  void foxy_create()
  {
    g_foxy.mybacktimer = 5 + (rand() % 20);
    g_foxy.backtimer = g_foxy.mybacktimer;
    g_foxy.mymovetime = 435 + (rand() % 680);
    g_foxy.movetime = 545 + (rand() % 1050);
  }

  // obj_mangle Create.
  void mangle_create()
  {
    g_mangle.mybacktimer = 275 + (rand() % 650);
    g_mangle.backtimer = g_mangle.mybacktimer;
    g_mangle.mymovetime = 160 + (rand() % 600);
    g_mangle.movetime = 630 + (rand() % 900);
  }

  // obj_goldenfreddy Create.
  void golden_create()
  {
    g_golden.mybacktimer = 25 + (rand() % 40);
    g_golden.backtimer = g_golden.mybacktimer;
    g_golden.mymovetime = 50 + (rand() % 2850);
    g_golden.movetime = 50 + (rand() % 2000);
  }

  // obj_springbonnie Create.
  void spring_create()
  {
    g_spring.mybacktimer = 5 + (rand() % 5);
    g_spring.backtimer = g_spring.mybacktimer;
    g_spring.mymovetime = 95 + (rand() % 425);
    g_spring.movetime = 50 + (rand() % 180);
  }

  void cam_break_set(const unsigned* watch, const unsigned* areas, unsigned count);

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
        case 0:
        {
          static const unsigned W[1] = {4};  // 2c
          cam_break_set(W, W, 1);
          g_foxy.room = 1;
          break;
        }
        case 1:
        {
          static const unsigned W[1] = {4};  // 2c
          cam_break_set(W, W, 1);
          g_foxy.room = 2;
          break;
        }
        case 2:
        {
          static const unsigned W[2] = {4, 2};  // 2c, 2a (2a needs the monitor)
          cam_break_set(W, W, 2);
          g_foxy.room = 3;
          break;
        }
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
        static const unsigned W[1] = {4};  // 2c
        cam_break_set(W, W, 1);
        g_foxy.movetime = g_foxy.mymovetime;
        g_foxy.room = 0;
        g_foxy.goingback = false;
        g_foxy_already_ran = 0;  // global.foxyalreadyran = 0
        nx_log("gfx: foxy leaves");
      }
    }
  }

  void cam_break(unsigned area);

  // obj_mangle Step: Mangle Cove 0..4, office door 5, scare 6. Camera 2d
  // breaks on every move. A closed right door sends it back to the cove.
  void step_mangle(void)
  {
    if (!g_mangle.active)
      return;
    if (g_mangle.goingback)
      --g_mangle.backtimer;
    else
      --g_mangle.movetime;

    if (g_mangle.movetime < 0)
    {
      if (g_mangle.room != 4)
        g_mangle.movetime = g_mangle.mymovetime;
      else
        g_mangle.movetime = 35 + (rand() % 75);
      switch (g_mangle.room)
      {
        case 0:
          if (g_mon.area == 5)
            cam_break(5);
          g_mangle.room = 1;
          break;
        case 1:
          g_mangle.nextroom = (rand() % 2) ? 2 : 0;  // choose(2,0)
          if (g_mon.area == 5)
            cam_break(5);
          g_mangle.room = g_mangle.nextroom;
          break;
        case 2:
          g_mangle.nextroom = (rand() % 2) ? 3 : 1;  // choose(1,3)
          if (g_mon.area == 5)
            cam_break(5);
          g_mangle.room = g_mangle.nextroom;
          break;
        case 3:
          if (g_mon.area == 5)
            cam_break(5);
          g_mangle.room = 4;
          break;
        case 4:
          if (g_mon.area == 5)
            cam_break(5);
          g_mangle.room = 5;
          g_right_doorscare_sound = true;  // obj_mangle sets this at the door
          break;
        case 5:
          g_mangle.room = 6;
          break;
        case 6:
          g_mangle.active = false;
          start_jumpscare(R_SCARE_MANGLE);
          return;
      }
      g_mangle_room = g_mangle.room;
      nx_logf("gfx: mangle room %d", g_mangle.room);
    }

    if (g_mangle.backtimer < 0)
    {
      g_mangle.backtimer = g_mangle.mybacktimer;
      g_mangle.room = 5;
      if (g_mon.up && g_mon.area == 5)
        cam_break(5);
      g_mangle.movetime = g_mangle.mymovetime;
      g_mangle.room = 0;
      g_mangle_room = 0;
      nx_log("gfx: mangle leaves");
    }
  }

  // obj_goldenfreddy Step: closet 0, eyes open 1, out 2, office 3, scare 4.
  // Camera 8 breaks on every move.
  void step_golden(void)
  {
    if (!g_golden.active)
      return;
    if (g_golden.goingback)
      --g_golden.backtimer;
    else
      --g_golden.movetime;

    if (g_golden.movetime < 0)
    {
      if (g_golden.room != 2)
        g_golden.movetime = g_golden.mymovetime;
      else
        g_golden.movetime = 20 + (rand() % 20);
      switch (g_golden.room)
      {
        case 0:
          if (g_mon.area == 10)
            cam_break(10);
          g_golden.room = 1;
          break;
        case 1:
          if (g_mon.area == 10)
            cam_break(10);
          g_golden.room = 2;
          break;
        case 2:
          if (g_mon.area == 10)
            cam_break(10);
          g_golden.room = 3;
          g_right_doorscare_sound = true;  // obj_goldenfreddy sets this here
          nx_snd_play("snd_office_goldenfreddy");  // it laughs in the office
          break;
        case 3:
          g_golden.room = 4;
          break;
        case 4:
          g_golden.active = false;
          // obj_goldenfreddy destroys obj_camera before its event_user(0)
          // call, so the Golden scare never uses the camera chain. It always
          // stops the scream and plays snd_goldenfreddy_death.
          start_jumpscare(R_SCARE_GOLDEN);
          return;
      }
      g_golden_room = g_golden.room;
      nx_logf("gfx: golden room %d", g_golden.room);
    }

    if (g_golden.backtimer < 0)
    {
      g_golden.backtimer = g_golden.mybacktimer;
      g_golden.room = 3;
      if (g_mon.up && g_mon.area == 10)
        cam_break(10);
      g_golden.movetime = g_golden.mymovetime;
      g_golden.room = 0;
      g_golden_room = 0;
    }
  }

  // obj_springbonnie Step: spares and repairs 0..4, vent 5, hugscare 6/7.
  // Cameras 8, 9 and 10 break on the moves.
  void step_spring(void)
  {
    if (!g_spring.active)
      return;
    if (g_spring.goingback)
      --g_spring.backtimer;
    else
      --g_spring.movetime;

    if (g_spring.movetime < 0)
    {
      if (g_spring.room != 5)
        g_spring.movetime = g_spring.mymovetime;
      else
        g_spring.movetime = 40 + (rand() % 80);
      switch (g_spring.room)
      {
        case 0:
        {
          static const unsigned W[2] = {10, 11};  // 8, 9 (9 needs the monitor)
          cam_break_set(W, W, 2);
          g_spring.room = 1;
          break;
        }
        case 1:
          if (g_mon.area == 11)
            cam_break(11);
          g_spring.room = 2;
          break;
        case 2:
          if (g_mon.area == 11)
            cam_break(11);
          g_spring.room = 3;
          break;
        case 3:
          if (g_mon.area == 11)
            cam_break(11);
          g_spring.room = 4;
          break;
        case 4:
        {
          static const unsigned W[2] = {11, 12};  // 9, 10 (10 needs the monitor)
          cam_break_set(W, W, 2);
          g_spring.room = 5;
          break;
        }
        case 5:
          // obj_springbonnie checks camera 10 but breaks camera 9.
          if (g_mon.up && g_mon.area == 12)
            cam_break(11);
          g_spring.room = 6;
          break;
        case 6:
          g_spring.room = 7;
          break;
        case 7:
          g_spring.active = false;
          start_jumpscare(R_SCARE_SPRING);
          return;
      }
      g_spring_room = g_spring.room;
      nx_logf("gfx: spring room %d", g_spring.room);
    }

    if (g_spring.backtimer < 0)
    {
      g_spring.backtimer = g_spring.mybacktimer;
      g_spring.room = 6;
      if (g_mon.up && g_mon.area == 11)
        cam_break(11);
      g_spring.movetime = g_spring.mymovetime;
      g_spring.room = 1;
      g_spring_room = 1;
      nx_log("gfx: spring leaves");
    }
  }

  // obj_mapcamera*: broken = 1 and alarm[0] = 150 when an animatronic moves
  // away from that camera. The area shows static while it is broken.
  void cam_break(unsigned area)
  {
    if (area >= AREA_COUNT)
      return;
    if (!g_mon.broken[area])
      nx_logf("gfx: camera %u broken", area);
    nx_snd_play("snd_static");
    g_mon.broken[area] = true;
    g_mon.broken_timer[area] = 150;
  }

  // obj_bonnie2 / obj_chica2: if the player last picked one of the listed
  // cameras, break the whole set and play one static. GameMaker binds the
  // "and instance_exists(obj_camera)" to the last operand only, so all the
  // earlier cameras count even while the monitor is down.
  void cam_break_set(const unsigned* watch, const unsigned* areas, unsigned count)
  {
    bool watched = false;
    for (unsigned k = 0; k < count; ++k)
      if (static_cast<int>(watch[k]) == g_mon.area && (k + 1 < count || g_mon.up))
        watched = true;
    if (!watched)
      return;
    for (unsigned k = 0; k < count; ++k)
    {
      const unsigned a = areas[k];
      if (a >= AREA_COUNT)
        continue;
      if (!g_mon.broken[a])
        nx_logf("gfx: camera %u broken", a);
      g_mon.broken[a] = true;
      g_mon.broken_timer[a] = 150;
    }
    nx_snd_play("snd_static");
  }

  // obj_controller keypress 40: make obj_camera.
  void camera_open(void)
  {
    g_mon.up = true;
    g_mon.foreground = false;
    g_mon.pull = false;
    g_mon.image_index = 0.0f;
    g_mon.offset = 0.0f;
    g_mon.move = 0;
    g_mon.alarm[0] = 0;
    g_mon.alarm[1] = 0;
    g_mon.interrupted = 0;
    g_mon.glitch = 99.0f;
    g_mon.foxyrun = 0.0f;
    g_mon.foxyrunning = false;
    g_mon.cursor_x = 256.0f;
    g_mon.cursor_y = 180.0f;
    g_poweruse += 1;  // obj_camera Create
    nx_snd_play("snd_monitorup");
    nx_log("gfx: monitor up");
  }

  // obj_camera keypress 40: pull the monitor down.
  void camera_close(void)
  {
    if (!g_mon.up || g_mon.pull || !g_mon.foreground)
      return;
    g_mon.pull = true;
    g_mon.image_index = 10.2f;
    g_mon.glitch = 99.0f;
    g_poweruse -= 1;
    // obj_camera keypress 40 / other 7 10.
    nx_snd_loop("snd_energy");
    nx_snd_stop("snd_monitorup");
    nx_snd_play("snd_monitordown");
    nx_log("gfx: monitor down");
    // obj_camera keypress 40: Golden Freddy goes back when he waits at the
    // office door (room 3). The keypress does not create a jumpscare; the
    // animatronic at the door does that.
    g_golden.goingback = g_golden.room == 3;
  }

  // obj_mapcamera* mouse click: pick the area under the cursor and flicker.
  void camera_click(void)
  {
    if (!g_mon.foreground)
      return;
    for (unsigned a = 0; a < AREA_COUNT; ++a)
    {
      if (g_mon.cursor_x < g_areas[a].x || g_mon.cursor_x >= g_areas[a].x + 30.0f)
        continue;
      if (g_mon.cursor_y < g_areas[a].y || g_mon.cursor_y >= g_areas[a].y + 20.0f)
        continue;
      g_mon.area = static_cast<int>(a);
      g_mon.glitch = 0.0f;  // instance_create(x,y,obj_cameraglitch)
      nx_snd_play("snd_cameraswap");
      nx_logf("gfx: camera %u", a);
      break;
    }
  }

  // The camera map has no pointer in the port: a push of the left stick
  // clicks the nearest camera in that direction, like a mouse click there.
  void camera_cycle(float sx, float sy)
  {
    static bool latched = false;
    if (fabsf(sx) < 0.5f && fabsf(sy) < 0.5f)
    {
      latched = false;
      return;
    }
    if (latched)
      return;
    latched = true;
    const CamArea& cur = g_areas[g_mon.area];
    const float cx = cur.x + 15.0f, cy = cur.y + 10.0f;
    int best = -1;
    float best_score = 1e9f;
    for (unsigned a = 0; a < AREA_COUNT; ++a)
    {
      if (static_cast<int>(a) == g_mon.area)
        continue;
      const float ax = g_areas[a].x + 15.0f, ay = g_areas[a].y + 10.0f;
      const float dx = ax - cx, dy = ay - cy;
      float score;
      if (fabsf(sx) >= fabsf(sy))
      {
        if (sx > 0.0f ? dx <= 0.0f : dx >= 0.0f)
          continue;
        score = fabsf(dx) + 2.0f * fabsf(dy);
      }
      else
      {
        // The stick Y is +up, while the map Y grows down.
        if (sy > 0.0f ? dy >= 0.0f : dy <= 0.0f)
          continue;
        score = fabsf(dy) + 2.0f * fabsf(dx);
      }
      if (score < best_score)
      {
        best_score = score;
        best = static_cast<int>(a);
      }
    }
    if (best >= 0)
    {
      g_mon.cursor_x = g_areas[best].x + 15.0f;
      g_mon.cursor_y = g_areas[best].y + 10.0f;
      camera_click();
    }
  }

  // draw_sprite_ext(global.area, global.myimg, ...) frame for the current area.
  unsigned camera_image(void)
  {
    const int b = g_bonnie.room, c = g_chica.room, f = g_foxy.room;
    switch (g_mon.area)
    {
      case 0:  // 1a Show Stage
        if (b == 0 && c == 0) return 0;
        if (b != 0 && c == 0) return 1;
        if (b == 0 && c != 0) return 2;
        return 3;
      case 1:  // 1b Dining Area
        if (b != 1 && c != 1) return 0;
        if (b == 1 && c != 1) return 1;
        if (b != 1 && c == 1) return 2;
        return 3;
      case 2:  // 2a West Hall 1
        if (g_mon.showlights) return b == 3 ? 2 : 1;
        return 0;
      case 3:  // 2b West Hall 2
        return b == 4 ? 1 : 0;
      case 4:  // 2c Pirate Cove
        return f <= 3 ? static_cast<unsigned>(f) : 3;
      case 5:  // 2d Mangle Cove
        return g_mangle_room <= 5 ? static_cast<unsigned>(g_mangle_room) : 0;
      case 6:  // 4a East Hall 1
        return c == 3 ? 1 : 0;
      case 7:  // 4b East Hall 2
        return c == 4 ? 1 : 0;
      case 8:  // 5 Backstage
        return b == 2 ? 1 : 0;
      case 9:  // 7 Restrooms
        return c == 2 ? 1 : 0;
      case 10:  // 8 Kitchen: the light flicker shows Golden Freddy and Spring
        if (g_mon.showlights8)
        {
          if (g_golden_room == 0 && g_spring_room == 0) return 1;
          if (g_golden_room != 0 && g_spring_room == 0) return 2;
          if (g_golden_room != 1 && g_spring_room == 0) return 3;
          if (g_golden_room == 0 && g_spring_room != 0) return 4;
          if (g_golden_room == 1 && g_spring_room != 0) return 5;
          if (g_golden_room != 1 && g_spring_room != 0) return 6;
        }
        return 0;
      case 11:  // 9 Spares and Repairs
        if (g_spring_room == 1) return 1;
        if (g_spring_room == 2) return 2;
        if (g_spring_room == 3) return 4;
        if (g_spring_room == 4) return 3;
        return 0;
      case 12:  // 10 Vent
        return g_spring_room == 5 ? 1 : 0;
    }
    return 0;
  }

  // obj_camera Step, obj_cameraglitch and obj_foxyrunning.
  void step_camera(void)
  {
    // obj_mapcamera alarms run even while the monitor is down.
    for (unsigned a = 0; a < AREA_COUNT; ++a)
      if (g_mon.broken_timer[a] && --g_mon.broken_timer[a] == 0)
        g_mon.broken[a] = false;
    // obj_mapcamera2a alarm[1]: 5, then 15 + random(15) on and 10 off.
    if (g_mon.showlights_timer && --g_mon.showlights_timer == 0)
    {
      g_mon.showlights = !g_mon.showlights;
      g_mon.showlights_timer = g_mon.showlights ? 15 + (rand() % 15) : 10;
    }
    if (g_mon.showlights8_timer && --g_mon.showlights8_timer == 0)
    {
      g_mon.showlights8 = !g_mon.showlights8;
      g_mon.showlights8_timer = g_mon.showlights8 ? 15 + (rand() % 15) : 10;
    }
    if (!g_mon.up)
      return;
    // Pull up animation: image_speed 5 until image_index > 10.2.
    if (!g_mon.foreground && !g_mon.pull)
    {
      g_mon.image_index += 5.0f;
      if (g_mon.image_index > 10.2f)
      {
        g_mon.foreground = true;
        g_mon.glitch = 0.0f;  // instance_create(x,y,obj_cameraglitch)
        nx_snd_stop("snd_energy");
        nx_log("gfx: camera up");
      }
    }
    else if (g_mon.foreground && g_mon.pull)
    {
      g_mon.image_index -= g_state == ST_POWEROUT ? 1.0f : 2.0f;
      if (g_mon.image_index < 0.0f)
      {
        g_mon.up = false;
        g_mon.foreground = false;
        g_mon.pull = false;
        g_mon.image_index = 0.0f;
        nx_log("gfx: monitor closed");
      }
    }
    // The camera image pans by itself.
    if (g_mon.move == 0)
    {
      g_mon.offset -= 1.0f;
      if (g_mon.offset < -180.0f)
      {
        g_mon.alarm[0] = 30;
        g_mon.move = 2;
      }
    }
    if (g_mon.move == 1)
    {
      g_mon.offset += 1.0f;
      if (g_mon.offset > 68.0f)
      {
        g_mon.alarm[1] = 30;
        g_mon.move = 2;
      }
    }
    for (unsigned i = 0; i < 2; ++i)
      if (g_mon.alarm[i] && --g_mon.alarm[i] == 0)
        g_mon.move = i == 0 ? 1 : 0;
    ++g_mon.interrupted;
    if (g_mon.glitch < 99.0f)
      g_mon.glitch += 0.8f;
    // obj_mapcamera2a makes obj_foxyrunning when the player watches Foxy leave.
    if (g_mon.area == 2 && !g_mon.broken[2] && g_mon.foreground && g_foxy_already_ran == 0 &&
        g_foxy.active && g_foxy.room == 3)
    {
      g_mon.foxyrunning = true;
      g_mon.foxyrun = 0.0f;
      g_foxy_already_ran = 1;
      g_foxy.movetime = 150;
      nx_snd_play("snd_foxyrunning");  // obj_foxyrunning Create
      nx_log("gfx: foxy running");
    }
    if (g_mon.foxyrunning)
    {
      g_mon.foxyrun += 0.4f;
      if (g_mon.foxyrun > 12.0f)
      {
        g_mon.foxyrun = 0.0f;
        g_foxy_already_ran = 2;
        g_mon.foxyrunning = false;
        nx_log("gfx: foxy ran");
      }
    }
  }

  // obj_chica2 Step: Show Stage, Dining Area, Restrooms, East Hall 1, East
  // Hall 2, office door, scare. Cameras break when it moves away from them.
  void step_chica(void)
  {
    if (!g_chica.active)
      return;
    if (g_chica.goingback)
      --g_chica.backtimer;
    else
      --g_chica.movetime;

    if (g_chica.movetime < 0)
    {
      if (g_chica.room != 4)
        g_chica.movetime = g_chica.mymovetime;
      else
        g_chica.movetime = 50 + (rand() % 130);
      switch (g_chica.room)
      {
        case 0:
        {
          static const unsigned B[2] = {0, 1};  // 1a, 1b
          cam_break_set(B, B, 2);
          g_chica.room = 1;
          break;
        }
        case 1:
        {
          static const unsigned B[2] = {1, 9};  // 1b, 7
          cam_break_set(B, B, 2);
          g_chica.room = 2;
          break;
        }
        case 2:
        {
          static const unsigned B[2] = {9, 6};  // 7, 4a
          cam_break_set(B, B, 2);
          g_chica.room = 3;
          break;
        }
        case 3:
        {
          static const unsigned B[2] = {6, 7};  // 4a, 4b
          cam_break_set(B, B, 2);
          g_chica.room = 4;
          break;
        }
        case 4:
        {
          static const unsigned B[1] = {7};  // 4b
          cam_break_set(B, B, 1);
          g_chica.room = 5;
          g_right_doorscare_sound = true;  // obj_chica2 sets this at the door
          break;
        }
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
      // obj_chica2: the block always ends with myroom = 1.
      g_chica.backtimer = g_chica.mybacktimer;
      if (g_mon.up && g_mon.area == 1)
        cam_break(1);
      g_chica.movetime = g_chica.mymovetime;
      g_chica.room = 1;
      nx_log("gfx: chica leaves");
    }
  }

  // obj_bonnie2 Step: Show Stage, Dining Area, then backstage or a west hall,
  // then West Hall 2, the office door and the scare.
  void step_bonnie(void)
  {
    if (!g_bonnie.active)
      return;
    if (g_bonnie.goingback)
      --g_bonnie.backtimer;
    else
      --g_bonnie.movetime;

    if (g_bonnie.movetime < 0)
    {
      if (g_bonnie.room != 4)
        g_bonnie.movetime = g_bonnie.mymovetime;
      else
        g_bonnie.movetime = 90 + (rand() % 200);
      switch (g_bonnie.room)
      {
        case 0:
        {
          static const unsigned B[2] = {0, 1};  // 1a, 1b
          cam_break_set(B, B, 2);
          g_bonnie.room = 1;
          break;
        }
        case 1:
        {
          // choose(2,3,4) from the dining area.
          static const int FROM_DINING[3] = {2, 3, 4};
          static const unsigned B2[3] = {1, 8, 3};  // 1b, 5, 2b
          static const unsigned B34[3] = {1, 2, 3};  // 1b, 2a, 2b
          const int next = FROM_DINING[rand() % 3];
          if (next == 2)
            cam_break_set(B2, B2, 3);
          else
            cam_break_set(B34, B34, 3);
          g_bonnie.room = next;
          break;
        }
        case 2:
        {
          // choose(1,3,4) from backstage. The watch set for a trip back to the
          // dining area is 2a/5/2b, but the original breaks 1b/5/2b.
          static const int FROM_BACK[3] = {1, 3, 4};
          static const unsigned WATCH[3] = {2, 8, 3};  // 2a, 5, 2b
          static const unsigned B1[3] = {1, 8, 3};     // 1b, 5, 2b
          static const unsigned B34[3] = {2, 8, 3};    // 2a, 5, 2b
          const int next = FROM_BACK[rand() % 3];
          if (next == 1)
            cam_break_set(WATCH, B1, 3);
          else
            cam_break_set(WATCH, B34, 3);
          g_bonnie.room = next;
          break;
        }
        case 3:
        {
          static const unsigned B[2] = {2, 3};  // 2a, 2b
          cam_break_set(B, B, 2);
          g_bonnie.room = 4;
          break;
        }
        case 4:
        {
          static const unsigned B[1] = {3};  // 2b
          cam_break_set(B, B, 1);
          g_bonnie.room = 5;
          g_left_doorscare_sound = true;  // obj_bonnie2 sets this at the door
          break;
        }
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
      if (g_mon.up && g_mon.area == 1)
        cam_break(1);
      g_bonnie.movetime = g_bonnie.mymovetime;
      g_bonnie.room = 1;
      nx_log("gfx: bonnie leaves");
    }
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
  // flipped vertex buffer. `alpha` picks one of the 65 pre-built quads.
  void record_quad(float x, float y, float w, float h, unsigned texture, bool mirrored,
                   float alpha = 1.0f)
  {
    unsigned k = static_cast<unsigned>(alpha * 64.0f + 0.5f);
    if (k > 64)
      k = 64;
    g_cmdbuf.setViewports(0, {{x, y, w, h, 0.0f, 1.0f}});
    g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(texture, 0));
    g_cmdbuf.bindVtxBuffer(0, dkMemBlockGetGpuAddr(g_data_mem) +
                                  (mirrored ? ALPHA_FLIP_OFF : ALPHA_QUAD_OFF) + k * sizeof(QUAD),
                           sizeof(QUAD));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
  }

  bool inside(float x, float y, float w, float h)
  {
    return g_cursor_x >= x && g_cursor_x < x + w && g_cursor_y >= y && g_cursor_y < y + h;
  }

  // The original clicks the room buttons with the mouse, so a button only
  // works while it is inside the 512-wide view. The left buttons are at x=4
  // and the right ones at x=748, so the player must pan to that side first.
  bool button_in_view(unsigned role)
  {
    for (unsigned i = 0; i < g_instance_count; ++i)
      if (g_role[i] == role)
        return g_inst_left[i] + g_inst_w[i] > g_cam && g_inst_left[i] < g_cam + VIEW_W;
    return false;
  }

  // Fresh night 1, for obj_newspaperskip and obj_skipnewspaper: both jump to
  // room 0 (rm_game) after the newspaper.
  void reset_night()
  {
    g_state = ST_PLAY;
    g_state_timer = 0;
    g_poweruse = 0;
    g_mypower = 0.0f;
    g_powercounter = 100;
    g_hours = 0;
    g_alarm = 0;
    g_powerout_frame = 0;
    g_powerout_scare_at = 1150;
    g_6am_frame = 0;
    g_jump_frame = 0;
    g_jump_static = false;
    g_jump_a = 3;
    g_intr_frame = 0;
    g_intr_left = 0;
    g_6am_alpha = 0.0f;
    g_left_doorscare_sound = true;
    g_right_doorscare_sound = true;
    g_door_speed = 0.8f;
    g_left_door_closed = false;
    g_right_door_closed = false;
    g_left_can_close = true;
    g_right_can_close = true;
    g_left_can_open = false;
    g_right_can_open = false;
    g_left_door_opening = false;
    g_vent_can_close = true;
    g_vent_can_open = false;
    g_light[0] = false;
    g_light[1] = false;
    g_light_btn[0] = false;
    g_light_btn[1] = false;
    g_bonnie = Bonnie();
    g_chica = Bonnie();
    g_foxy = Bonnie();
    g_mangle = Bonnie();
    g_golden = Bonnie();
    g_spring = Bonnie();
    bonnie_create();
    chica_create();
    foxy_create();
    mangle_create();
    golden_create();
    spring_create();
    g_mangle_room = 0;
    g_golden_room = 0;
    g_spring_room = 0;
    g_mon = Cam();
    for (unsigned i = 0; i < g_instance_count; ++i)
      if (g_role[i] == 1 || g_role[i] == 2 || g_role[i] == 9)
      {
        g_door_target[i] = 0.0f;
        g_door_pos[i] = 0.0f;
        g_instance_frame_idx[i] = 0;
      }
  }

  void start_night(int night)
  {
    g_night = night;
    reset_night();
    g_mute_timer = 0;  // obj_mutecallbutton Create: alarm[0] = 1500
    // obj_controller Create loops the ambience and the fan energy.
    nx_snd_stop_all();
    nx_snd_loop("snd_ambience");
    nx_snd_loop("snd_energy");
    // obj_phonecall1..5 Create: the night's phone call starts at once.
    static const char* CALLS[5] = {"snd_phonecall1", "snd_phonecall2", "snd_phonecall3",
                                   "snd_phonecall4", "snd_phonecall5"};
    if (night >= 1 && night <= 5)
      nx_snd_play(CALLS[night - 1]);
    // rm_game has no obj_foxy; rm_game2 adds it, rm_game3 obj_mangle,
    // rm_game4 obj_goldenfreddy and obj_office_goldenfreddy, rm_game5
    // obj_springbonnie.
    g_foxy.active = night >= 2;
    g_mangle.active = night >= 3;
    g_golden.active = night >= 4;
    g_spring.active = night >= 5;
    g_scene = SC_NIGHT;
    g_scene_timer = 0;
    nx_logf("gfx: night %d", night);
  }

  // obj_menumusic: stop the leftover interface sounds, then loop the menu
  // music.
  void menu_music_start()
  {
    nx_snd_stop("snd_cameraswap");
    nx_snd_stop("snd_error");
    nx_snd_stop("snd_static");
    nx_snd_stop("snd_monitorup");
    nx_snd_stop("snd_energy");
    nx_snd_loop("snd_menumusic");
  }

  // obj_stopaphonecall and obj_endmusic: the menu, newspaper and game over
  // rooms stop the phone calls and the music.
  void stop_calls_and_music()
  {
    nx_snd_stop("snd_menumusic");
    nx_snd_stop("snd_endingmusic");
    nx_snd_stop("snd_phonecall1");
    nx_snd_stop("snd_phonecall2");
    nx_snd_stop("snd_phonecall3");
    nx_snd_stop("snd_phonecall4");
    nx_snd_stop("snd_phonecall5");
    nx_snd_stop("snd_breathing");
    nx_snd_stop("snd_goldenfreddy_death");
  }

  // The menu has no pointer: the D-pad moves the night selection and A
  // starts it. A touch picks the night under the finger.
  void step_scene()
  {
    ++g_scene_timer;
    const u64 b = nx_buttons();
    bool click = (b & HidNpadButton_A) != 0;
    if (b & HidNpadButton_Up)
    {
      if (g_menu_sel > 0)
        --g_menu_sel;
    }
    if (b & HidNpadButton_Down)
    {
      if (g_menu_sel < 4)
        ++g_menu_sel;
    }
    int tx = 0, ty = 0;
    if (nx_touch(&tx, &ty))
    {
      const float vx = (tx - g_off_x) / g_scale;
      const float vy = (ty - g_off_y) / g_scale;
      if (g_scene == SC_MENU)
      {
        if (vx >= 0.0f && vx < 175.0f && vy >= 224.0f && vy < 224.0f + 16.0f * 5.0f)
        {
          g_menu_sel = static_cast<unsigned>((vy - 224.0f) / 16.0f);
          click = true;
        }
        else if (vx >= -16.0f && vx < 159.0f && vy >= 192.0f && vy < 242.0f)
          nx_log("gfx: fullscreen button, no window on Switch");
      }
      else
        click = true;  // any tap moves these screens on
    }
#if FNIA_AUTO_TEST == 23
    if (g_scene_timer == 30)
      g_menu_sel = 2;  // test: move the indicator to NIGHT 3
#endif
#if FNIA_AUTO_TEST == 26
    if (g_scene_timer == 300)
      click = true;  // test: pick the selected night, 10 s in
#endif
    switch (g_scene)
    {
      case SC_DISCLAIMER:
        // obj_towarning: room 7, rm_information (the warning). A press of A
        // anywhere moves on, so the screen never traps the player.
        if (click)
        {
          g_scene = SC_WARNING;
          g_scene_timer = 0;
          nx_log("gfx: warning");
        }
        break;
      case SC_WARNING:
        // obj_gotomenubutton: room 2, rm_menu.
        if (click)
        {
          g_scene = SC_MENU;
          g_scene_timer = 0;
          menu_music_start();
          nx_log("gfx: menu");
        }
        break;
      case SC_MENU:
        if (!click)
          break;
        if (g_menu_sel == 0)
        {
          // obj_newgame: room 8, rm_newspaperintro (obj_endmusic stops the
          // menu music there).
          g_scene = SC_NEWSPAPER;
          g_scene_timer = 0;
          nx_snd_stop("snd_menumusic");
          nx_snd_stop("snd_endingmusic");
          nx_log("gfx: newspaper");
        }
        else
          start_night(g_menu_sel + 1);  // obj_night2..5: rooms 15..18
        break;
      case SC_NEWSPAPER:
        // obj_newspaperskip alarm[0] = 560, or obj_skipnewspaper click:
        // room 0, rm_game.
        if (g_scene_timer >= 560 || click)
          start_night(1);
        break;
      case SC_GAMEOVER:
        // obj_skipgameover: action_restart_game, back to the start room.
        if (click)
        {
          g_scene = SC_DISCLAIMER;
          g_scene_timer = 0;
          stop_calls_and_music();
          nx_log("gfx: restart");
        }
        else if (g_scene_timer >= 600)
        {
          // obj_gameoverfadetomenu alarm[0] = 600, then room 2.
          g_scene = SC_MENU;
          g_scene_timer = 0;
          menu_music_start();
          nx_log("gfx: game over fades to the menu");
        }
        break;
      default:
        break;
    }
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

  // Every pack image becomes one texture and one image descriptor. The pack
  // holds zlib compressed pixels, so each image is inflated and copied through
  // one shared 8 MB staging block. All copies of a batch go into one command
  // list: waiting after every single texture made Eden load the pack for
  // minutes.
  nx_log("gfx: textures");
  unsigned char* data_cpu = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(g_data_mem));
  const DkGpuAddr data_gpu = dkMemBlockGetGpuAddr(g_data_mem);

  unsigned max_bytes = 0;
  for (unsigned i = 0; i < g_image_count; ++i)
  {
    const unsigned bytes = pack->images[i].width * pack->images[i].height * 4;
    if (bytes > max_bytes)
      max_bytes = bytes;
  }
  unsigned char* decode = static_cast<unsigned char*>(std::malloc(max_bytes));
  constexpr unsigned STAGE_SIZE = 8u << 20;
  DkMemBlock staging = make_block(g_device, STAGE_SIZE,
                                  DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
  if (!decode || !staging)
    return 11;
  unsigned char* stage_cpu = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(staging));
  unsigned stage_used = 0;
  unsigned batches = 0;

  auto submit_batch = [&]() {
    if (stage_used == 0)
      return;
    g_queue.submitCommands(g_cmdbuf.finishList());
    g_queue.waitIdle();
    stage_used = 0;
    ++batches;
  };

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
    const unsigned slot = (bytes + 0x3Fu) & ~0x3Fu;
    if (bytes > STAGE_SIZE)
      return 11;
    if (stage_used + slot > STAGE_SIZE)
      submit_batch();

    const unsigned char* src_pixels = img.pixels;
    if (img.compressed_size)
    {
      uLongf out = bytes;
      if (uncompress(decode, &out, img.pixels, img.compressed_size) != Z_OK || out != bytes)
      {
        nx_logf("gfx: image %u will not inflate", i);
        return 25;
      }
      src_pixels = decode;
    }
    std::memcpy(stage_cpu + stage_used, src_pixels, bytes);
    armDCacheFlush(stage_cpu + stage_used, bytes);

    dk::ImageView dst{g_images[i]};
    DkCopyBuf src{dkMemBlockGetGpuAddr(staging) + stage_used, 0, 0};
    DkImageRect rect{0, 0, 0, img.width, img.height, 1};
    dkCmdBufCopyBufferToImage(g_cmdbuf, &src, &dst, &rect, 0);
    stage_used += slot;

    dk::ImageView view{g_images[i]};
    dk::ImageDescriptor desc;
    desc.initialize(view, false, false);
    std::memcpy(data_cpu + i * 32, &desc, sizeof(desc));
  }
  submit_batch();
  std::free(decode);
  dkMemBlockDestroy(staging);
  nx_logf("gfx: %u textures in %u batches", g_image_count, batches);

  dk::Sampler sampler;
  sampler.setFilter(DkFilter_Linear, DkFilter_Linear);
  sampler.setWrapMode(DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge);
  dk::SamplerDescriptor sampler_desc;
  sampler_desc.initialize(sampler);
  std::memcpy(data_cpu + g_image_count * 32, &sampler_desc, sizeof(sampler_desc));
      std::memcpy(data_cpu + VERTEX_OFF, QUAD, sizeof(QUAD));
  std::memcpy(data_cpu + FLIP_OFF, QUAD_FLIP, sizeof(QUAD_FLIP));
  for (unsigned k = 0; k <= 64; ++k)
  {
    const float a = static_cast<float>(k) / 64.0f;
    const Vertex plain[4] = {{-1.0f, -1.0f, 0.0f, 1.0f, a}, {1.0f, -1.0f, 1.0f, 1.0f, a},
                             {1.0f, 1.0f, 1.0f, 0.0f, a}, {-1.0f, 1.0f, 0.0f, 0.0f, a}};
    const Vertex flip[4] = {{-1.0f, -1.0f, 1.0f, 1.0f, a}, {1.0f, -1.0f, 0.0f, 1.0f, a},
                            {1.0f, 1.0f, 0.0f, 0.0f, a}, {-1.0f, 1.0f, 1.0f, 0.0f, a}};
    std::memcpy(data_cpu + ALPHA_QUAD_OFF + k * sizeof(QUAD), plain, sizeof(plain));
    std::memcpy(data_cpu + ALPHA_FLIP_OFF + k * sizeof(QUAD), flip, sizeof(flip));
  }
  {
    // Cropped menu buttons: the sprite is 175 wide, the first 48 (or 16) pixels
    // hang off the left edge of the view.
    const Vertex crop48[4] = {{-1.0f, -1.0f, 48.0f / 175.0f, 1.0f, 1.0f}, {1.0f, -1.0f, 1.0f, 1.0f, 1.0f},
                              {1.0f, 1.0f, 1.0f, 0.0f, 1.0f}, {-1.0f, 1.0f, 48.0f / 175.0f, 0.0f, 1.0f}};
    const Vertex crop16[4] = {{-1.0f, -1.0f, 16.0f / 175.0f, 1.0f, 1.0f}, {1.0f, -1.0f, 1.0f, 1.0f, 1.0f},
                              {1.0f, 1.0f, 1.0f, 0.0f, 1.0f}, {-1.0f, 1.0f, 16.0f / 175.0f, 0.0f, 1.0f}};
    std::memcpy(data_cpu + MENU_VERT48_OFF, crop48, sizeof(crop48));
    std::memcpy(data_cpu + MENU_VERT16_OFF, crop16, sizeof(crop16));
  }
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
    dk::BlendState blend_state;
    dk::ColorState color_state;
    dk::ColorWriteState write_state;
    // Sprite alpha: src * a + dst * (1 - a), the same as draw_set_alpha.
    color_state.setBlendEnable(0, true);
    g_cmdbuf.barrier(DkBarrier_None, DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image);
    g_cmdbuf.bindShaders(DkStageFlag_GraphicsMask, {&g_vert, &g_frag});
    g_cmdbuf.bindImageDescriptorSet(data_gpu, g_image_count);
    g_cmdbuf.bindSamplerDescriptorSet(data_gpu + g_image_count * 32, 1);
    g_cmdbuf.bindRasterizerState(rasterizer);
    g_cmdbuf.bindBlendStates(0, blend_state);
    g_cmdbuf.bindColorState(color_state);
    g_cmdbuf.bindColorWriteState(write_state);
    g_cmdbuf.bindVtxBuffer(0, data_gpu + VERTEX_OFF, sizeof(QUAD));
    g_cmdbuf.bindVtxAttribState({ATTRIBS[0], ATTRIBS[1], ATTRIBS[2]});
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
    g_role[i] = (inst.flags >> 1) & 0x7Fu;  // roles go up to 96
    {
      const NxPackImage& first_img = pack->images[inst.first_image];
      g_inst_left[i] = static_cast<float>(inst.x - static_cast<int>(first_img.origin_x));
      g_inst_w[i] = static_cast<float>(first_img.width);
    }
    g_door_pos[i] = static_cast<float>(g_instance_frame_idx[i]);
    g_door_target[i] = g_door_pos[i];
    if (inst.speed_milli != 0)
      ++animated;
    if (g_role[i])
      nx_logf("gfx: role %u at %u frames, first image %u", g_role[i], frames, inst.first_image);
    total_lists += frames;
  }
  // obj_freddynosenoise: remember the seven poster noses for a touch.
  for (unsigned i = 0; i < g_instance_count && g_nose_count < 8; ++i)
  {
    const NxPackInstance& inst = pack->instances[i];
    if (strcmp(pack->images[inst.first_image].name, "spr_freddynoise") == 0)
    {
      g_noses[g_nose_count].x = static_cast<float>(inst.x) + 2.5f;
      g_noses[g_nose_count].y = static_cast<float>(inst.y) + 2.5f;
      ++g_nose_count;
    }
  }
  nx_logf("gfx: %u instance lists, %u animated, %u noses", total_lists, animated, g_nose_count);

  // HUD sprites are drawn at view coordinates, so they never scroll. The
  // jumpscare and ending fill the view: 512x360 in the game.
  auto is_hud = [](unsigned role) {
    if (role == 14)
      return false;  // obj_powerout overlay, drawn in the world pass
    return (role >= 11 && role <= 21) || role == R_CAM || (role >= R_AREA0 && role <= 39) ||
           role == R_MUTE ||
           (role >= R_BTN0 && role <= R_BTN0 + AREA_COUNT - 1) ||
           (role >= R_LBL0 && role <= R_LBL0 + AREA_COUNT - 1) ||
           (role >= R_MENUBG && role <= R_DEADBG) || role == R_MENUSTATIC ||
           (role >= R_SCARE_MANGLE && role <= R_SCARE_SPRING);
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
    // Camera areas, Foxy's run and the glitch need their own lists below.
    // The map (role 37) is a plain HUD sprite and must get a list here.
    if ((g_role[i] >= R_AREA0 && g_role[i] <= R_AREA0 + AREA_COUNT - 1) ||
        g_role[i] == R_FOXYRUN || g_role[i] == 38)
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
      if (g_role[i] >= R_FULLSCREEN && g_role[i] <= R_NIGHT5 && inst.x < 0)
      {
        // Menu button that hangs off the left edge: start at the view edge.
        const float crop = static_cast<float>(-inst.x);
        common_state();
        g_cmdbuf.setViewports(0, {{off_x, dy, (img.width - crop) * scale, img.height * scale, 0.0f, 1.0f}});
        g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(inst.first_image + f, 0));
        g_cmdbuf.bindVtxBuffer(0, data_gpu + (crop > 32.0f ? MENU_VERT48_OFF : MENU_VERT16_OFF),
                               sizeof(QUAD));
        g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
        g_instance_lists[i][f] = g_cmdbuf.finishList();
        continue;
      }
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

  // obj_camera Draw: the nearly transparent static over the camera image.
  for (unsigned i = 0; i < g_instance_count; ++i)
    if (g_role[i] == 18)
    {
      const NxPackInstance& inst = pack->instances[i];
      for (unsigned f = 0; f < g_instance_frames[i] && f < 6; ++f)
      {
        common_state();
        record_quad(off_x, off_y, VIEW_W * scale, VIEW_H * scale, inst.first_image + f, false, 0.2f);
        g_camera_static_lists[f] = g_cmdbuf.finishList();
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
  // obj_6am: draw_rectangle with draw_set_alpha(alpha), +0.02 per step.
  for (unsigned k = 0; k <= 64; ++k)
  {
    common_state();
    record_quad(off_x, off_y, VIEW_W * scale, VIEW_H * scale, g_black_image, false,
                static_cast<float>(k) / 64.0f);
    g_fade_lists[k] = g_cmdbuf.finishList();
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

  // Camera art with a moving UV window. The area sprites are 800x360 but the
  // view is 512 wide, and obj_camera draws them at x-184-offset: the visible
  // part is always the view, at u = (184+offset)/800 .. +512/800. The vertices
  // live at AREA_VERT_OFF and are rewritten every frame.
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const unsigned role = g_role[i];
    if (role < R_AREA0 || role > R_GLITCH)
      continue;
    const NxPackInstance& inst = pack->instances[i];
    for (unsigned f = 0; f < g_instance_frames[i]; ++f)
    {
      common_state();
      if (role == R_GLITCH)
      {
        // spr_cameraglitch is 512x384, drawn at the view origin.
        record_quad(off_x, off_y, VIEW_W * scale, 384.0f * scale, inst.first_image + f, false);
        g_glitch_lists[f] = g_cmdbuf.finishList();
        continue;
      }
      g_cmdbuf.setViewports(0, {{off_x, off_y, VIEW_W * scale, VIEW_H * scale, 0.0f, 1.0f}});
      g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(inst.first_image + f, 0));
      g_cmdbuf.bindVtxBuffer(0, data_gpu + AREA_VERT_OFF, sizeof(QUAD));
      g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
      if (role == R_FOXYRUN)
        g_foxyrun_lists[f] = g_cmdbuf.finishList();
      else
        g_area_lists[role - R_AREA0][f] = g_cmdbuf.finishList();
    }
  }

  // Map cursor. The game uses the mouse pointer; the port draws a white square
  // at the cursor position, in framebuffer coordinates.
  {
    common_state();
    g_cmdbuf.setViewports(0, {{0, 0, FB_WIDTH, FB_HEIGHT, 0.0f, 1.0f}});
    g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(g_black_image, 0));
    g_cmdbuf.bindVtxBuffer(0, data_gpu + CURSOR_BORDER_OFF, sizeof(QUAD));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
    g_cmdbuf.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(g_white_image, 0));
    g_cmdbuf.bindVtxBuffer(0, data_gpu + CURSOR_VERT_OFF, sizeof(QUAD));
    g_cmdbuf.draw(DkPrimitive_Quads, 4, 1, 0, 0);
    g_cursor_list = g_cmdbuf.finishList();
  }

  // Menu night indicator: a small white bar left of the selected label.
  for (unsigned s = 0; s < 5; ++s)
  {
    common_state();
    record_quad(off_x, off_y + (224.0f + 16.0f * s + 20.0f) * scale,
                6.0f * scale, 10.0f * scale, g_white_image, false);
    g_menu_sel_lists[s] = g_cmdbuf.finishList();
  }

  // Nights 3..5 only: off until start_night turns them on.
  g_mangle.active = false;
  g_golden.active = false;
  g_spring.active = false;

  // Create events first, so the test builds can override the timers.
  bonnie_create();
  chica_create();
  foxy_create();

#ifdef FNIA_AUTO_TEST
#if FNIA_AUTO_TEST < 21
  g_scene = SC_NIGHT;  // office tests
#endif
#endif

#ifdef FNIA_AUTO_TEST
  nx_logf("gfx: auto test %d", FNIA_AUTO_TEST);
#endif
#if FNIA_AUTO_TEST == 1
  g_powercounter = 2;  // test: power out in about 33 s
#elif FNIA_AUTO_TEST == 2
  g_hours = 5;         // test: 6 AM on the next alarm, in 10 steps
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
#elif FNIA_AUTO_TEST == 18
  // test: monitor up on camera 1a (Show Stage), animatronics standing still
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
  g_mon.area = 0;
  g_bonnie.movetime = 999999;
  g_chica.movetime = 999999;
  g_foxy.movetime = 999999;
  g_foxy.room = 0;
#elif FNIA_AUTO_TEST == 19
  // test: monitor up on camera 2a with the lights on and Bonnie in West Hall 1
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
  g_mon.area = 2;
  g_mon.showlights = true;
  g_mon.showlights_timer = 999;
  g_bonnie.room = 3;
  g_bonnie.movetime = 999;
#elif FNIA_AUTO_TEST == 20
  // test: camera 1a is broken -> static on the monitor
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
  g_mon.area = 0;
  cam_break(0);
#elif FNIA_AUTO_TEST == 21
  // test: the disclaimer, the first screen of the game
  g_scene = SC_DISCLAIMER;
  g_cursor_x = 256;
  g_cursor_y = 320;
#elif FNIA_AUTO_TEST == 22
  // test: the warning screen
  g_scene = SC_WARNING;
  g_cursor_x = 220;
  g_cursor_y = 310;
#elif FNIA_AUTO_TEST == 23
  // test: the main menu with the cursor on NEW GAME
  g_scene = SC_MENU;
  g_cursor_x = 40;
  g_cursor_y = 240;
#elif FNIA_AUTO_TEST == 24
  // test: the HELP WANTED newspaper intro
  g_scene = SC_NEWSPAPER;
  g_cursor_x = 380;
  g_cursor_y = 330;
#elif FNIA_AUTO_TEST == 25
  // test: the game over newspaper
  g_scene = SC_GAMEOVER;
  g_cursor_x = 380;
  g_cursor_y = 330;
#elif FNIA_AUTO_TEST == 26
  // test: menu, then an automatic click on NEW GAME, then the newspaper
  // auto-advance into night 1
  g_scene = SC_MENU;
  g_cursor_x = 20;
  g_cursor_y = 240;
#elif FNIA_AUTO_TEST == 27
  // test: night 3, Mangle at the right door with the light on
  g_scene = SC_NIGHT;
  g_night = 3;
  g_foxy.active = true;
  g_mangle.active = true;
  g_mangle.room = 5;
  g_mangle_room = 5;
  g_cam = 288.0f;  // view_xview at the right end
  g_light[1] = true;
  g_bonnie.movetime = 999999;
  g_chica.movetime = 999999;
  g_foxy.movetime = 999999;
  g_mangle.movetime = 999999;
#elif FNIA_AUTO_TEST == 28
  // test: hold a Golden Freddy jumpscare frame
  g_scene = SC_NIGHT;
  g_night = 4;
  g_scare_role = R_SCARE_GOLDEN;
  g_state = ST_JUMPSCARE;
  g_jump_frame = 10;
#elif FNIA_AUTO_TEST == 29
  // test: night 5, camera 10 (Vent) with Spring Bonnie inside
  g_scene = SC_NIGHT;
  g_night = 5;
  g_spring.active = true;
  g_spring.room = 5;
  g_spring_room = 5;
  g_spring.movetime = 999999;  // keep the test on the camera
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
  g_mon.area = 12;
#elif FNIA_AUTO_TEST == 30
  // test: the demo complete ending screen
  g_scene = SC_ENDING;
#elif FNIA_AUTO_TEST == 31
  // test: the 6 AM fade at half alpha, the clock at 6 AM
  g_scene = SC_NIGHT;
  g_state = ST_SIXAM;
  g_state_timer = 100;
  g_6am_frame = 10;
  g_6am_alpha = 0.5f;
#elif FNIA_AUTO_TEST == 32
  // test: night 4, Golden Freddy waits in the office (obj_office_goldenfreddy)
  g_scene = SC_NIGHT;
  g_night = 4;
  g_golden.active = true;
  g_golden.room = 3;
  g_golden_room = 3;
  g_golden.movetime = 999999;
  g_bonnie.movetime = 999999;
  g_chica.movetime = 999999;
  g_foxy.movetime = 999999;
#elif FNIA_AUTO_TEST == 33
  // test: night 1, L opens the monitor, L again closes it
  g_scene = SC_NIGHT;
  g_night = 1;
#elif FNIA_AUTO_TEST == 34
  // test: Chica jumpscare with its own sound and the looping static
  g_scene = SC_NIGHT;
  g_night = 1;
  start_jumpscare(20);
#elif FNIA_AUTO_TEST == 35
  // test: Mangle at the right door scares while the monitor is up
  g_scene = SC_NIGHT;
  g_night = 3;
  g_mangle.room = 6;
  g_mangle.active = true;
  g_mangle.movetime = 1;
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
#elif FNIA_AUTO_TEST == 36
  // test: Golden Freddy's office scare while the monitor is up; the original
  // destroys obj_camera before event_user(0), so it plays snd_goldenfreddy_death
  g_scene = SC_NIGHT;
  g_night = 4;
  g_golden.active = true;
  g_golden.room = 4;
  g_golden_room = 4;
  g_golden.movetime = 1;
  camera_open();
  g_mon.foreground = true;
  g_mon.image_index = 10.2f;
  g_mon.glitch = 99.0f;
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
    if (g_scene != SC_NIGHT)
      step_scene();
    else
    {
    // obj_mutecallbutton alarm[0] = 1500: the mute icon lives for 50 s.
    if (g_mute_timer < 1500)
      ++g_mute_timer;
    // obj_slidingmovement: the view pans with the mouse. The right stick does
    // the same here. It stops while a jumpscare exists.
    if (g_state != ST_JUMPSCARE && g_state != ST_INTERRUPTED && !g_mon.up)
    {
      // The right stick pans; the left stick also works, so either hand can
      // move the view.
      const float rx = nx_stick_rx();
      const float sx = fabsf(rx) > 0.01f ? rx : nx_stick_x();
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

    // Read the pad every night step. A press made during the jumpscare or
    // the blackout must not stay latched and become a click on the next
    // screen (the original reads a fresh mouse click).
    u64 keys = nx_buttons();
    if (g_state != ST_PLAY)
      keys = 0;
#ifdef FNIA_AUTO_TEST
    // Test build only: press the light buttons on a timer.
#if FNIA_AUTO_TEST < 18
    static unsigned test_step = 0;
    ++test_step;
    if (test_step % 40 == 10)
      keys |= HidNpadButton_A;
    if (test_step % 40 == 30)
      keys |= HidNpadButton_B;
    if (test_step == 50)
      keys |= HidNpadButton_X;  // close the vent once and keep it closed
#endif
#if FNIA_AUTO_TEST == 33
    // test: L opens the monitor, L again closes it
    static unsigned t33 = 0;
    if (++t33 == 30 || t33 == 600)
      keys |= HidNpadButton_L;
#endif
#endif
    // obj_buttons_doors, obj_buttons_light and obj_button_vent exit while
    // obj_camera exists.
    // obj_power destroys the buttons when the power runs out, so the office
    // buttons only work in the play state.
    const bool buttons_live = !g_mon.up && g_state == ST_PLAY;
    // L pulls the monitor up, or down again.
    if (keys & HidNpadButton_L)
    {
      if (g_mon.up)
        camera_close();
      else if (g_state == ST_PLAY)
        camera_open();
    }
    // B is the light button on the side in view; a light turns the other off.
    int light_side = -1;
    if (buttons_live && (keys & HidNpadButton_B))
    {
      if (button_in_view(7))
        light_side = 0;
      else if (button_in_view(8))
        light_side = 1;
      else
        nx_log("gfx: light button off screen");
    }
    if (light_side == 0)
    {
      // obj_buttons_light2: Bonnie at the left door or Spring Bonnie in the
      // vent blocks the left light.
      if (g_bonnie.room == 6 || g_spring.room == 5)
      {
        nx_snd_play("snd_error");
        nx_log("gfx: left light blocked");
      }
      else if (!g_light_btn[0])
      {
        // obj_buttons_light2 mouse pressed: the button image goes on, the
        // other hallway light goes dark but its button stays lit.
        g_light_btn[0] = true;
        g_light[0] = true;
        g_light[1] = false;
        g_poweruse += 1;
        // obj_buttons_light: the door scare sound plays while Bonnie is at
        // the office door.
        if (g_bonnie.room == 5 && g_left_doorscare_sound)
        {
          nx_snd_play("snd_doorscare");
          g_left_doorscare_sound = false;
        }
        nx_snd_loop("snd_lights");
        nx_log("gfx: left light 1");
      }
      else
      {
        // obj_buttons_light2 mouse released: both hallway lights go dark.
        g_light_btn[0] = false;
        g_light[0] = false;
        g_light[1] = false;
        g_poweruse -= 1;
        nx_snd_stop("snd_lights");
        nx_log("gfx: left light 0");
      }
    }
    if (light_side == 1)
    {
      // Chica or Mangle at the right door blocks the right light.
      if (g_chica.room == 6 || g_mangle.room == 6)
      {
        nx_snd_play("snd_error");
        nx_log("gfx: right light blocked");
      }
      else if (!g_light_btn[1])
      {
        // obj_buttons_light2 mouse pressed: the button image goes on, the
        // other hallway light goes dark but its button stays lit.
        g_light_btn[1] = true;
        g_light[1] = true;
        g_light[0] = false;
        g_poweruse += 1;
        // obj_buttons_light2: only the active Chica branch plays the right
        // door scare. The Mangle branch after it is dead code.
        if (g_chica.room == 5 && g_right_doorscare_sound)
        {
          nx_snd_play("snd_doorscare");
          g_right_doorscare_sound = false;
        }
        nx_snd_loop("snd_lights");
        nx_log("gfx: right light 1");
      }
      else
      {
        // obj_buttons_light2 mouse released: both hallway lights go dark.
        g_light_btn[1] = false;
        g_light[0] = false;
        g_light[1] = false;
        g_poweruse -= 1;
        nx_snd_stop("snd_lights");
        nx_log("gfx: right light 0");
      }
    }
    // The camera map has no pointer in the port: a push of the left stick
    // clicks the nearest camera in that direction.
    if (g_mon.up && g_mon.foreground)
      camera_cycle(nx_stick_x(), nx_stick_y());
    // obj_freddynosenoise: a touch near a poster nose plays the beep. The
    // original needs the mouse on a 5x5 sprite; 16 px around it is a finger.
    {
      int tx = 0, ty = 0;
      if (g_state == ST_PLAY && nx_touch(&tx, &ty))
      {
        if (!g_mon.up)
        {
          // obj_mutecallbutton Draw: a right click stops the phone calls.
          // The port uses a touch on the 175x50 icon at view + (16,16).
          const float hx = (tx - g_off_x) / g_scale;
          const float hy = (ty - g_off_y) / g_scale;
          if (g_mute_timer < 1500 && hx >= 16.0f && hx < 16.0f + 175.0f &&
              hy >= 16.0f && hy < 16.0f + 50.0f)
            mute_phone_calls();
          const float vx = (tx - g_off_x) / g_scale + g_cam;
          const float vy = (ty - g_off_y) / g_scale;
          for (unsigned n = 0; n < g_nose_count; ++n)
            if (fabsf(vx - g_noses[n].x) <= 16.0f && fabsf(vy - g_noses[n].y) <= 16.0f)
            {
              nx_snd_play("snd_freddybeepposter");
              nx_log("gfx: freddy poster");
              break;
            }
        }
      }
    }
    // R3 mutes the phone call, like the original's right click.
    if (buttons_live && (keys & HidNpadButton_StickR) && g_state == ST_PLAY &&
        !g_mon.up && g_mute_timer < 1500)
      mute_phone_calls();
    // A is the door button on the side in view; X is the vent button.
    int door_side = -1;
    if (buttons_live && (keys & HidNpadButton_A))
    {
      if (button_in_view(3))
        door_side = 0;
      else if (button_in_view(4))
        door_side = 1;
    }
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      const bool pressed =
          buttons_live &&
          ((role == 1 && door_side == 0) || (role == 2 && door_side == 1) ||
           (role == 9 && (keys & HidNpadButton_X) && button_in_view(10)));
      if (!pressed)
        continue;
      if (role == 1 || role == 2)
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
        else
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
        // obj_buttons_doors sets both light globals to 0. The button images
        // stay lit and keep their power square.
        g_light[0] = false;
        g_light[1] = false;
        const float closed = static_cast<float>(g_instance_frames[i] ? g_instance_frames[i] - 1 : 0);
        g_door_target[i] = (role == 1 ? g_left_door_closed : g_right_door_closed) ? closed : 0.0f;
        nx_snd_play("snd_door");
        g_poweruse += g_door_target[i] > 0.0f ? 1 : -1;
        nx_logf("gfx: door %u target %d", role, static_cast<int>(g_door_target[i]));
        continue;
      }
      // obj_button_vent: only a settled vent door can move.
      if (g_door_pos[i] <= 0.0f && g_vent_can_close)
      {
        g_door_target[i] = 8.0f;
        g_vent_can_close = false;
        g_light[0] = false;
        g_light[1] = false;
        nx_snd_play("snd_door");
        g_poweruse += 1;
        nx_logf("gfx: vent closed");
      }
      else if (g_door_pos[i] >= 8.0f && g_vent_can_open)
      {
        g_door_target[i] = 0.0f;
        g_vent_can_open = false;
        g_light[0] = false;
        g_light[1] = false;
        nx_snd_play("snd_door");
        g_poweruse -= 1;
        nx_logf("gfx: vent open");
      }
      // obj_button_vent: every click sets this, even if the door did not move.
      g_spring.goingback = g_spring.room == 5;
      {
        const unsigned bf = g_door_target[i] > 0.0f ? 3u : 2u;
        for (unsigned k = 0; k < g_instance_count; ++k)
          if (g_role[k] == 10 && g_instance_frames[k] > bf)
            g_instance_frame_idx[k] = bf;
      }
    }
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      if (role == 1 || role == 2 || role == 9)
      {
        if (role == 9 && g_state == ST_POWEROUT)
          continue;  // obj_door_vent Step exits while the power is out
        bool vent_hold = false;
        bool door_hold = false;
        if (role == 9)
        {
          // obj_door_vent: while closing or at frame 8, Spring goes back only
          // from the office vent. A requested opening waits for it.
          if (g_door_target[i] > 0.0f || g_door_pos[i] >= 8.0f)
            g_spring.goingback = g_spring.room == 6;
          if (g_door_target[i] <= 0.0f && g_door_pos[i] >= 8.0f && g_spring.goingback)
            vent_hold = true;
        }
        else if (role == 1)
        {
          // obj_doors: update the going-back flags while the door closes or
          // stays closed, even when an opening is already requested.
          if (g_door_target[i] > 0.0f || g_door_pos[i] >= 8.0f)
          {
            g_bonnie.goingback = g_bonnie.room == 5;
            g_foxy.goingback = g_foxy.room == 4;
          }
          // obj_doors: the left door opens only when Bonnie is not going back.
          if (g_door_target[i] <= 0.0f && g_door_pos[i] > 0.0f && g_bonnie.goingback)
            door_hold = true;
        }
        else if (role == 2)
        {
          if (g_door_target[i] > 0.0f || g_door_pos[i] >= 8.0f)
          {
            // obj_doors nests the Mangle update under the Chica update.
            if (g_chica.room == 5)
              g_chica.goingback = true;
            else
            {
              g_chica.goingback = false;
              g_mangle.goingback = g_mangle.room == 5;
            }
          }
          // obj_doors: the right door opens unless both are going back.
          if (g_door_target[i] <= 0.0f && g_door_pos[i] > 0.0f && g_chica.goingback &&
              g_mangle.goingback)
            door_hold = true;
        }
        // Door step: move image_index toward the target at 0.8 per step.
        if (!vent_hold && !door_hold)
        {
          if (g_door_pos[i] < g_door_target[i])
            g_door_pos[i] = g_door_pos[i] + g_door_speed > g_door_target[i] ? g_door_target[i]
                                                                        : g_door_pos[i] + g_door_speed;
          else if (g_door_pos[i] > g_door_target[i])
            g_door_pos[i] = g_door_pos[i] - g_door_speed < g_door_target[i] ? g_door_target[i]
                                                                        : g_door_pos[i] - g_door_speed;
        }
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
            g_right_can_open = false;  // obj_doors sets this on the left door
            // obj_doors: a fully opened left door scares you if Foxy waited
            // behind it.
            if (g_left_door_opening)
            {
              g_left_door_opening = false;
              if (g_foxy.goingback && g_foxy.room == 4)
              {
                g_foxy.active = false;
                // obj_doors creates the jumpscare with the Foxy sprite and
                // plays no Foxy scare sound; the create's scream is the sound.
                // Then it calls obj_camera event_user(0) if the monitor
                // exists. That event only closes the monitor.
                const bool camera_up = g_mon.up && !g_mon.pull && g_mon.foreground;
                start_jumpscare(21, false);
                if (camera_up)
                {
                  g_poweruse -= 1;
                  nx_snd_loop("snd_energy");
                  nx_snd_stop("snd_monitorup");
                  nx_snd_play("snd_monitordown");
                }
                return;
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
        else
        {
          // obj_door_vent: the end positions unlock the other button.
          if (g_door_target[i] > 0.0f && g_door_pos[i] >= 8.0f)
          {
            g_vent_can_open = true;
            g_vent_can_close = false;
          }
          else if (g_door_target[i] <= 0.0f && g_door_pos[i] <= 0.0f)
          {
            g_vent_can_close = true;
            g_vent_can_open = false;
          }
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
      if (role == 17 || role == 19 || role == 20 || role == 21 ||
          role == R_SCARE_MANGLE || role == R_SCARE_GOLDEN || role == R_SCARE_SPRING)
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
        unsigned want = g_light_btn[role - 7] ? on_frame : off_frame;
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

    // obj_power step: only while the play room exists. obj_jumpscare and
    // obj_powerout destroy it, so the power stops there.
    if (g_state == ST_PLAY)
    {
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
    }

    // obj_controller alarm[0] = 1900 steps, then hours += 1. The alarm runs
    // six times; the sixth one starts 6 AM.
    if (++g_alarm >= 1900)
    {
      g_alarm = 0;
      if (g_hours < 5)
      {
        ++g_hours;
        nx_logf("gfx: hour %d", g_hours);
      }
      else if (g_hours == 5 && (g_state == ST_PLAY || g_state == ST_POWEROUT))
      {
        // obj_controller alarm[0]: if hours = 5, instance_create obj_6am;
        // hours += 1.
        g_hours = 6;
        g_state = ST_SIXAM;
        g_state_timer = 0;
        g_6am_frame = 0;
        g_6am_alpha = 0.0f;
        g_mon.up = false;  // obj_6am deactivates every other object
        g_mon.foreground = false;
        g_mon.pull = false;
        // obj_6am Create: stop_all, play snd_6am, fade in from black.
        nx_snd_stop_all();
        nx_snd_play("snd_6am");
        nx_log("gfx: 6am");
      }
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
      // obj_powerout Create, and obj_camera pulling the monitor down.
      nx_snd_play("snd_powerdown");
      nx_snd_play("snd_breathing");
      nx_snd_stop("snd_energy");
      nx_snd_stop("snd_ambience");
      nx_snd_stop("snd_lights");
      if (g_mon.up && g_mon.foreground)
      {
        g_mon.pull = true;
        g_mon.image_index = 10.2f;
      }
      for (unsigned i = 0; i < g_instance_count; ++i)
        if (g_role[i] == 1 || g_role[i] == 2)
          g_door_target[i] = 0.0f;  // obj_powerout affects obj_doors only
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
        // obj_powerout alarm[0]: image 1 for 10+random(10) steps.
        g_flicker = 10 + (rand() % 10);
        // the music box girl laughs.
        if (!nx_snd_playing("snd_menumusic"))
          nx_snd_play("snd_menumusic");
      }
      else if (g_state_timer > 700 && g_state_timer < 900)
      {
        // alarm[1]: image 0 for 5 steps, then alarm[0] again.
        if (g_flicker && --g_flicker == 0)
        {
          g_powerout_frame = g_powerout_frame ? 0 : 1;
          g_flicker = g_powerout_frame ? 10 + (rand() % 10) : 5;
        }
      }
      else if (g_state_timer == 900)
      {
        g_powerout_frame = 2;
        // obj_powerout alarm[2]: alarm[3] = 200+random(200).
        g_powerout_scare_at = 900 + 200 + (rand() % 200);
        nx_snd_stop("snd_toreadormarch");
      }
      else if (g_state_timer >= g_powerout_scare_at)
      {
        // obj_powerout alarm[3]: instance_create(..., obj_jumpscare) with
        // spr_jumpscare_freddy. Its Create stops the sounds and plays the
        // scream, and alarm[2] = 180 gives the scare its length.
        start_jumpscare(17);
      }
    }
    else if (g_state == ST_JUMPSCARE)
    {
      ++g_state_timer;
      // obj_jumpscare: the scare sprites loop at image_speed 0.5. The step
      // only switches to spr_interrupted for unknown sprites (a < 1); the
      // normal scares loop until alarm[2] = 180 goes to room 6.
      if (g_scare_frames > 0)
        g_jump_frame = (g_state_timer / 2) % g_scare_frames;
      else
        g_jump_frame = 0;
      if (!g_jump_static)
      {
        // obj_jumpscare Step: a starts at 3 (the Create sees the object's own
        // empty sprite before the caller sets the scare sprite). Each time
        // the animation passes the sprite's last frame, a goes down. At a < 1
        // the sprite becomes the interrupted static.
        const float index = g_state_timer * 0.5f;
        bool past = false;
        if (g_scare_role == 20)
          past = index > 13.2f;
        else if (g_scare_role == 19)
          past = index > 10.2f;
        else if (g_scare_role == 21)
          past = index > 9.2f;
        else if (g_scare_role == R_SCARE_MANGLE)
          past = index > 8.2f;
        else if (g_scare_role == R_SCARE_GOLDEN)
          past = index > 28.2f;
        else if (g_scare_role == R_SCARE_SPRING)
          past = index > 59.2f;
        if (past && g_jump_a)
          --g_jump_a;
        if (g_jump_a < 1 || (g_scare_role == 17 && index > 10.2f))
        {
          g_jump_static = true;
          g_intr_frame = 0;
          nx_snd_stop("snd_scream");
          nx_log("gfx: jumpscare static");
        }
      }
      else if (g_state_timer % 2 == 0)
        g_intr_frame = (g_intr_frame + 1) % 6;
#if FNIA_AUTO_TEST == 6 || FNIA_AUTO_TEST == 9 || FNIA_AUTO_TEST == 13 || FNIA_AUTO_TEST == 16 || FNIA_AUTO_TEST == 35
      g_jump_frame = FNIA_AUTO_TEST == 6 ? 8 : (FNIA_AUTO_TEST == 35 ? 0 : 4);  // test: hold a jumpscare frame
#else
      if (g_state_timer >= 180)
      {
        // obj_jumpscare alarm[2]: room 6, rm_gameover. Its two
        // obj_stopaphonecall objects clear the calls and the music.
        g_scene = SC_GAMEOVER;
        g_scene_timer = 0;
        stop_calls_and_music();
        nx_log("gfx: game over");
      }
#endif
    }
    else if (g_state == ST_INTERRUPTED)
    {
      ++g_state_timer;
      // spr_interrupted has 6 frames and keeps looping at image_speed 0.5
      // until alarm[2] fires.
      if (g_state_timer % 2 == 0)
        g_intr_frame = (g_intr_frame + 1) % 6;
      if (g_intr_left && --g_intr_left == 0)
      {
        // obj_jumpscare alarm[2]: room 6, rm_gameover. Its two
        // obj_stopaphonecall objects clear the calls and the music.
        g_scene = SC_GAMEOVER;
        g_scene_timer = 0;
        stop_calls_and_music();
        nx_log("gfx: game over");
      }
    }
    else if (g_state == ST_SIXAM)
    {
      // obj_6am Create sets alarm[0] = 160, so the first clock frame step
      // comes at step 160. After that the alarm is 6.
      ++g_state_timer;
      if (g_state_timer >= 160 && (g_state_timer - 160) % 6 == 0 && g_6am_frame < 10)
        ++g_6am_frame;
      // obj_6am Step: alpha += 0.02, the black screen fades in.
      g_6am_alpha += 0.02f;
      if (g_6am_alpha > 1.0f)
        g_6am_alpha = 1.0f;
#if FNIA_AUTO_TEST == 31
      g_6am_alpha = 0.5f;  // test: hold the half-black frame
      g_state_timer = 100;
#endif
      if (g_state_timer >= 300)
      {
        // obj_6am alarm[1] = 300: savegame and restart_game, which goes back to
        // the first room, rm_disclaimer. obj_6am5 alarm[3] goes to room 9, the
        // demo complete screen.
        if (g_night >= 5)
        {
          // rm_comeplete: obj_endingmusic stops the menu music and loops the
          // ending music.
          g_scene = SC_ENDING;
          g_scene_timer = 0;
          stop_calls_and_music();
          nx_snd_loop("snd_endingmusic");
          nx_log("gfx: ending");
        }
        else
        {
          g_scene = SC_DISCLAIMER;
          g_scene_timer = 0;
          stop_calls_and_music();
          nx_log("gfx: 6am restart");
        }
      }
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

    // The camera timers run with the monitor down too, so step_camera is
    // always called; it handles the monitor state itself.
    step_camera();
    if (g_state == ST_PLAY)
    {
      step_bonnie();
      step_chica();
      step_foxy();
      step_mangle();
      step_golden();
      step_spring();
    }
    }
  }

  // Camera window and cursor vertices, rewritten every frame.
  {
    struct AV
    {
      float x, y, u, v, a;
    };
    unsigned char* base = static_cast<unsigned char*>(dkMemBlockGetCpuAddr(g_data_mem));
    AV* area = reinterpret_cast<AV*>(base + AREA_VERT_OFF);
    const float u0 = (184.0f + g_mon.offset) / AREA_W;
    const float us = VIEW_W / AREA_W;
    area[0] = {-1.0f, -1.0f, u0, 1.0f, 1.0f};
    area[1] = {1.0f, -1.0f, u0 + us, 1.0f, 1.0f};
    area[2] = {1.0f, 1.0f, u0 + us, 0.0f, 1.0f};
    area[3] = {-1.0f, 1.0f, u0, 0.0f, 1.0f};
    AV* cur = reinterpret_cast<AV*>(base + CURSOR_VERT_OFF);
    AV* border = reinterpret_cast<AV*>(base + CURSOR_BORDER_OFF);
    const float cx = g_cursor_x;
    const float cy = g_cursor_y;
    const float px = g_off_x + cx * g_scale;
    const float py = g_off_y + cy * g_scale;
    // A 14 px white square with a 2 px black border, so the pointer is easy
    // to see on the dark menu art.
    auto set_quad = [](AV* q, float x, float y, float w, float h) {
      const float x0 = x / FB_WIDTH * 2.0f - 1.0f;
      const float x1 = (x + w) / FB_WIDTH * 2.0f - 1.0f;
      const float y0 = 1.0f - y / FB_HEIGHT * 2.0f;
      const float y1 = 1.0f - (y + h) / FB_HEIGHT * 2.0f;
      q[0] = {x0, y1, 0.0f, 1.0f, 1.0f};
      q[1] = {x1, y1, 1.0f, 1.0f, 1.0f};
      q[2] = {x1, y0, 1.0f, 0.0f, 1.0f};
      q[3] = {x0, y0, 0.0f, 0.0f, 1.0f};
    };
    set_quad(border, px - 2.0f, py - 2.0f, 18.0f, 18.0f);
    set_quad(cur, px, py, 14.0f, 14.0f);
  }

  // Menu screens: one backdrop plus its buttons, and the mouse cursor.
  if (g_scene != SC_NIGHT)
  {
    int slot = g_queue.acquireImage(g_swapchain);
    g_queue.submitCommands(g_target_lists[slot]);
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      bool want = false;
      switch (g_scene)
      {
        case SC_DISCLAIMER: want = role == R_DISCBG || role == R_WARNBTN; break;
        case SC_WARNING: want = role == R_WARNBG || role == R_MENUBTN; break;
        case SC_MENU: want = (role >= R_MENUBG && role <= R_NIGHT5) || role == R_MENUSTATIC; break;
        case SC_NEWSPAPER: want = role == R_NEWSBG || role == R_CONTINUE; break;
        case SC_GAMEOVER: want = role == R_DEADBG || role == R_CONTINUE; break;
        case SC_ENDING: want = role == R_ENDING; break;
        default: break;
      }
      if (!want || g_instance_frames[i] == 0)
        continue;
      unsigned f = g_instance_frame_idx[i];
      if (f >= g_instance_frames[i])
        f = 0;
      g_queue.submitCommands(g_instance_lists[i][f]);
    }
    if (g_scene == SC_MENU)
      g_queue.submitCommands(g_menu_sel_lists[g_menu_sel]);
    g_queue.presentImage(g_swapchain, slot);
    if (frames == 0)
      nx_log("gfx: frame 1 presented");
    ++frames;
    return;
  }

  int slot = g_queue.acquireImage(g_swapchain);
  g_queue.submitCommands(g_target_lists[slot]);
  g_queue.submitCommands(g_world_bg[g_cam_index]);
  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const unsigned role = g_role[i];
    if ((role >= 11 && role <= 13) || (role >= 15 && role <= 67))
      continue;  // HUD pass below
    if ((role >= R_MENUBG && role <= R_ENDING) || role == R_MENUSTATIC)
      continue;  // menu, newspaper, game over and ending art
    // obj_office_goldenfreddy Draw: only while Golden Freddy waits in the room
    // on the right, at 0,0, the full 800-wide office.
    if (role == R_OFFICE_GOLDEN && (g_golden.room != 3 || g_state != ST_PLAY))
      continue;
    // obj_controller Draw: the lit hallway, or the animatronic at the door.
    if (role == 5 && (!g_light[0] || g_bonnie.room == 5))
      continue;
    if (role == 6 && (!g_light[1] || g_chica.room == 5 || g_mangle.room == 5))
      continue;
    if (role == R_LIGHT_BONNIE && (!g_light[0] || g_bonnie.room != 5))
      continue;
    if (role == R_LIGHT_CHICA && (!g_light[1] || g_chica.room != 5))
      continue;
    if (role == R_LIGHT_MANGLE && (!g_light[1] || g_chica.room == 5 || g_mangle.room != 5))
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
  // obj_6am Draw: the black rectangle fades the room to black. The clock is
  // drawn after it, in the HUD pass.
  if (g_state == ST_SIXAM)
  {
    unsigned k = static_cast<unsigned>(g_6am_alpha * 64.0f + 0.5f);
    if (k > 64)
      k = 64;
    g_queue.submitCommands(g_fade_lists[k]);
  }
  // obj_camera Draw: the area image, the 0.2 static layer, then the monitor
  // frame, the map, the camera buttons and finally the glitch.
  if (g_mon.up && g_mon.foreground)
  {
    const unsigned area = static_cast<unsigned>(g_mon.area);
    if (g_mon.broken[area])
    {
      // area = spr_interrupted while broken: the static frames.
      for (unsigned i = 0; i < g_instance_count; ++i)
        if (g_role[i] == 18 && g_instance_frames[i])
          g_queue.submitCommands(g_instance_lists[i][g_mon.interrupted % g_instance_frames[i]]);
    }
    else
    {
      unsigned img = camera_image();
      if (img >= static_cast<unsigned>(g_areas[area].frames))
        img = 0;
      g_queue.submitCommands(g_area_lists[area][img]);
      if (area == 2 && g_mon.foxyrunning && g_foxy_already_ran != 2)
      {
        unsigned f = static_cast<unsigned>(g_mon.foxyrun);
        if (f > 12)
          f = 12;
        g_queue.submitCommands(g_foxyrun_lists[f]);
      }
    }
    // draw_sprite_ext(spr_interrupted, interruptedimg, ..., alpha 0.2)
    if (g_camera_static_lists[g_mon.interrupted % 6])
      g_queue.submitCommands(g_camera_static_lists[g_mon.interrupted % 6]);
    for (unsigned i = 0; i < g_instance_count; ++i)
    {
      const unsigned role = g_role[i];
      if (role == R_CAM || role == R_MAP)
        g_queue.submitCommands(g_instance_lists[i][0]);
      else if (role >= R_BTN0 && role <= R_BTN0 + AREA_COUNT - 1)
      {
        const unsigned on = g_mon.area == static_cast<int>(role - R_BTN0) ? 1u : 0u;
        if (on < g_instance_frames[i])
          g_queue.submitCommands(g_instance_lists[i][on]);
      }
      else if (role >= R_LBL0 && role <= R_LBL0 + AREA_COUNT - 1)
        g_queue.submitCommands(g_instance_lists[i][0]);
    }
    if (g_mon.glitch <= 2.5f)
    {
      unsigned f = static_cast<unsigned>(g_mon.glitch);
      if (f > 4)
        f = 4;
      g_queue.submitCommands(g_glitch_lists[f]);
    }
  }

  for (unsigned i = 0; i < g_instance_count; ++i)
  {
    const unsigned role = g_role[i];
    if (role == 14)
      continue;  // room overlay, drawn in the world pass
    if (role >= 22 && role != R_MUTE &&
        !(role >= R_SCARE_MANGLE && role <= R_SCARE_SPRING))
      continue;  // camera art, drawn above
    if ((role == 15 || role == 16) && g_state != ST_SIXAM)
      continue;
    if (role == 17 && (g_state != ST_JUMPSCARE || g_scare_role != 17 || g_jump_static))
      continue;
    if (role == 19 && (g_state != ST_JUMPSCARE || g_scare_role != 19 || g_jump_static))
      continue;
    if (role == 20 && (g_state != ST_JUMPSCARE || g_scare_role != 20 || g_jump_static))
      continue;
    if (role == 21 && (g_state != ST_JUMPSCARE || g_scare_role != 21 || g_jump_static))
      continue;
    if (role == R_SCARE_MANGLE &&
        (g_state != ST_JUMPSCARE || g_scare_role != R_SCARE_MANGLE || g_jump_static))
      continue;
    if (role == R_SCARE_GOLDEN &&
        (g_state != ST_JUMPSCARE || g_scare_role != R_SCARE_GOLDEN || g_jump_static))
      continue;
    if (role == R_SCARE_SPRING &&
        (g_state != ST_JUMPSCARE || g_scare_role != R_SCARE_SPRING || g_jump_static))
      continue;
    if (role == 18 &&
        !(g_state == ST_INTERRUPTED || (g_state == ST_JUMPSCARE && g_jump_static)))
      continue;
    if ((role == 11 || role == 12 || role == 13) && g_state != ST_PLAY)
      continue;
    if (role == R_MUTE &&
        (g_state != ST_PLAY || g_mon.up || g_mute_timer >= 1500))
      continue;
    if (!(role == 11 || role == 12 || role == 13 || role == 15 || role == 16 || role == 17 || role == 18 ||
          role == 19 || role == 20 || role == 21 || role == R_SCARE_MANGLE ||
          role == R_SCARE_GOLDEN || role == R_SCARE_SPRING || role == R_MUTE))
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
