// Program entry for the test build. libnx's crt0 calls main(); the real work
// lives in Rust (nx_main).

#include <stdio.h>
#include <switch.h>

extern int nx_main(void);

int main(int argc, char **argv)
{
  (void)argc;
  (void)argv;
  return nx_main();
}

// Shown when the image cannot be loaded or deko3d cannot start, so the reason
// is visible on the screen.
void nx_error_screen(int code)
{
  consoleInit(NULL);
  printf("fnia_nx stopped, code %d\n\n", code);
  printf("10-11  no image pointer or size\n");
  printf("20     pack.bin not found\n");
  printf("21     pack.bin has no FNIA magic\n");
  printf("22     pack.bin has a bad version or count\n");
  printf("23     not enough memory\n");
  printf("24     pack.bin is too short or has a bad image\n");
  printf("25     pack.bin image will not inflate\n\n");
  printf("1 device  2 framebuffer memory  3 swapchain  4 command memory\n");
  printf("5 command buffer  6 queue  7 data memory  8 shader memory\n");
  printf("9 texture memory  11 texture pixel check  12 too many images\n");
  printf("13 empty pack\n\n");
  printf("Press + to quit.\n");
  consoleUpdate(NULL);

  PadState pad;
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad);
  while (appletMainLoop())
  {
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
      break;
    consoleUpdate(NULL);
  }
  consoleExit(NULL);
}
