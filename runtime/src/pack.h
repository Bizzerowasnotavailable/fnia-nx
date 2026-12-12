// Shared description of a game pack file.
//
// Version 6, little endian:
//   "FNIA" | u32 version (6) | u32 image count | u32 instance count
//   | u32 room width | u32 room height
//   images, 68 bytes each:
//     char name[44] | u32 width | u32 height | u32 data offset
//     | u32 compressed size (0 = raw) | u32 origin_x | u32 origin_y
//   instances, 32 bytes each:
//     u32 first image | u32 frame count | i32 x | i32 y | i32 depth
//     | u32 flags (bit 0 = mirror, bits 1-3 = role) | u32 initial frame
//     | i32 speed in 1/1000
//   role: 1 left door, 2 right door, 3 left door button, 4 right door button
//   then the RGBA8 pixels of every image, zlib compressed when that is
//   smaller. The runtime inflates each image before it uploads the texture.
//
// Image 0 is the room backdrop. Instances are sorted back to front by the
// packer, so the runtime draws them in file order. Every sprite frame is a
// separate image, so an instance animates by moving through its frame range.

#pragma once

typedef struct
{
  char name[44];
  unsigned width;
  unsigned height;
  unsigned origin_x;
  unsigned origin_y;
  unsigned compressed_size;   // 0 = pixels are raw RGBA8
  const unsigned char *pixels;
} NxPackImage;

typedef struct
{
  unsigned first_image;
  unsigned frame_count;
  int x;
  int y;
  int depth;
  unsigned flags;         // bit 0: mirror horizontally
  unsigned initial_frame;
  int speed_milli;        // image_speed * 1000, 0 = not animated
} NxPackInstance;

typedef struct
{
  unsigned width;
  unsigned height;
  unsigned image_count;
  unsigned instance_count;
  unsigned char *file;
  NxPackImage *images;
  NxPackInstance *instances;
} NxPack;

NxPack *nx_pack_open(const char *path, int *error);
void nx_pack_close(NxPack *pack);
