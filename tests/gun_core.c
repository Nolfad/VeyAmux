/* A libretro core with a light gun, as FinalBurn Neo's gun games are: it offers a light gun for players 1 and 2, and
 * names a gun among its inputs only for player 1 (a one-gun game). Its picture shows what the gun sends: pixel 0
 * red = trigger, green / blue = the high bytes of x / y + 0x8000; pixel 1 red = off screen, green = start (gun or
 * controller), blue = 255 when player 2 is still a controller. Built by tests/run_retro_test.sh, never shipped. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "../third_party/libretro/libretro.h"

static retro_video_refresh_t video;
static retro_environment_t env;
static retro_input_poll_t poll_cb;
static retro_input_state_t input;
static uint32_t pixels[64 * 48];
static unsigned device[2] = {RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD};

static void describe(void) {
    struct retro_input_descriptor d[4];
    int n = 0;
    if (device[0] == RETRO_DEVICE_LIGHTGUN) {
        d[n++] = (struct retro_input_descriptor){0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER, "P1 Fire"};
        d[n++] = (struct retro_input_descriptor){0, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_START, "P1 Start"};
    } else d[n++] = (struct retro_input_descriptor){0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "P1 Start"};
    d[n++] = (struct retro_input_descriptor){1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "P2 Start"};
    d[n] = (struct retro_input_descriptor){0, 0, 0, 0, NULL};
    env(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d);
}

RETRO_API void retro_set_environment(retro_environment_t cb) {
    env = cb;
    static const struct retro_controller_description types[] = {
        {"Classic", RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0)}, {"Lightgun", RETRO_DEVICE_LIGHTGUN}};
    static const struct retro_controller_info info[] = {{types, 2}, {types, 2}, {NULL, 0}};
    env(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*)info);
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { (void)cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input = cb; }
RETRO_API void retro_init(void) {}
RETRO_API void retro_deinit(void) {}
RETRO_API unsigned retro_api_version(void) { return RETRO_API_VERSION; }
RETRO_API void retro_get_system_info(struct retro_system_info* i) {
    memset(i, 0, sizeof *i); i->library_name = "Gun test"; i->library_version = "1"; i->valid_extensions = "guntest";
}
RETRO_API void retro_get_system_av_info(struct retro_system_av_info* i) {
    memset(i, 0, sizeof *i);
    i->geometry.base_width = 64; i->geometry.base_height = 48; i->geometry.max_width = 64; i->geometry.max_height = 48;
    i->geometry.aspect_ratio = 4.0f / 3.0f; i->timing.fps = 60; i->timing.sample_rate = 48000;
}
RETRO_API void retro_set_controller_port_device(unsigned p, unsigned d) {
    if (p < 2 && device[p] != d) { device[p] = d; describe(); }
}
RETRO_API void retro_reset(void) {}
RETRO_API void retro_run(void) {
    poll_cb();
    const unsigned g = RETRO_DEVICE_LIGHTGUN;
    const int trig = input(0, g, 0, RETRO_DEVICE_ID_LIGHTGUN_TRIGGER);
    const int x = input(0, g, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X) + 0x8000, y = input(0, g, 0, RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y) + 0x8000;
    const int off = input(0, g, 0, RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN), start = input(0, g, 0, RETRO_DEVICE_ID_LIGHTGUN_START);
    for (int i = 0; i < 64 * 48; ++i) pixels[i] = 0;
    for (int yy = 0; yy < 8; ++yy)
        for (int xx = 0; xx < 8; ++xx) {
            pixels[yy * 64 + xx] = (uint32_t)(trig ? 255 : 0) << 16 | (uint32_t)((x >> 8) & 255) << 8 | (uint32_t)((y >> 8) & 255);
            pixels[yy * 64 + 8 + xx] = (uint32_t)(off ? 255 : 0) << 16 | (uint32_t)(start ? 255 : 0) << 8 | (device[1] == RETRO_DEVICE_LIGHTGUN ? 0 : 255);
        }
    video(pixels, 64, 48, 64 * 4);
}
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void* d, size_t n) { (void)d; (void)n; return false; }
RETRO_API bool retro_unserialize(const void* d, size_t n) { (void)d; (void)n; return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned i, bool e, const char* c) { (void)i; (void)e; (void)c; }
RETRO_API bool retro_load_game(const struct retro_game_info* g) {
    (void)g;
    enum retro_pixel_format f = RETRO_PIXEL_FORMAT_XRGB8888;
    env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &f);
    describe();
    return true;
}
RETRO_API bool retro_load_game_special(unsigned t, const struct retro_game_info* g, size_t n) { (void)t; (void)g; (void)n; return false; }
RETRO_API void retro_unload_game(void) {}
RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
RETRO_API void* retro_get_memory_data(unsigned id) { (void)id; return NULL; }
RETRO_API size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
