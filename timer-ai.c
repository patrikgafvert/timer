#include "font.h"
#include "raylib.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifdef __linux__
#include <fcntl.h>
#include <linux/uinput.h>
#include <unistd.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

typedef struct {
  int x;
  int y;
  int width;
  int height;
  int font_size;
  int left_border;
  int top_border;
  int right_border;
  int bottom_border;
  int shadow_offset;
} WindowConfig;

typedef struct {
  int round;
  int max_rounds;
  int tick;
  int ticks_per_round;
  double step_seconds;
  double accumulator;
  bool paused;
  bool should_exit;
} TimerState;

#ifdef __linux__
typedef struct {
  int fd;
  bool ready;
} VirtualInput;

static bool emit_event(int fd, uint16_t type, uint16_t code, int32_t value) {
  struct input_event ie;
  memset(&ie, 0, sizeof(ie));
  ie.type = type;
  ie.code = code;
  ie.value = value;
  return write(fd, &ie, sizeof(ie)) == (ssize_t)sizeof(ie);
}

static void tap_key(VirtualInput *input, uint16_t key_code) {
  if (!input->ready || input->fd < 0) {
    return;
  }
  emit_event(input->fd, EV_KEY, key_code, 1);
  emit_event(input->fd, EV_SYN, SYN_REPORT, 0);
  emit_event(input->fd, EV_KEY, key_code, 0);
  emit_event(input->fd, EV_SYN, SYN_REPORT, 0);
}

static VirtualInput virtual_input_init(void) {
  VirtualInput input = {.fd = -1, .ready = false};
  int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
  if (fd < 0) {
    TraceLog(LOG_WARNING, "Could not open /dev/uinput; skipping virtual keys");
    return input;
  }

  struct uinput_setup usetup;
  memset(&usetup, 0, sizeof(usetup));
  usetup.id.bustype = BUS_USB;
  usetup.id.vendor = 0x1234;
  usetup.id.product = 0x5678;
  snprintf(usetup.name, sizeof(usetup.name), "Raylib Timer Virtual Device");

  if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
      ioctl(fd, UI_SET_KEYBIT, KEY_RIGHT) < 0 ||
      ioctl(fd, UI_SET_KEYBIT, KEY_NEXTSONG) < 0 ||
      ioctl(fd, UI_DEV_SETUP, &usetup) < 0 ||
      ioctl(fd, UI_DEV_CREATE) < 0) {
    TraceLog(LOG_WARNING, "Failed to configure /dev/uinput device");
    close(fd);
    return input;
  }

  // Kort paus så systemet hinner registrera enheten innan första tangenttrycket
  usleep(200000);
  input.fd = fd;
  input.ready = true;
  return input;
}

static void virtual_input_destroy(VirtualInput *input) {
  if (input->ready && input->fd >= 0) {
    ioctl(input->fd, UI_DEV_DESTROY);
    close(input->fd);
  }
  input->fd = -1;
  input->ready = false;
}
#endif

static Font load_embedded_font(int font_size) {
  int decompressed_size = 0;
  unsigned char *decompressed =
      DecompressData(font, (int)sizeof(font), &decompressed_size);
  if (decompressed == NULL || decompressed_size <= 0) {
    TraceLog(LOG_WARNING, "Failed to decompress font; falling back to default");
    return GetFontDefault();
  }

  Font loaded =
      LoadFontFromMemory(".ttf", decompressed, decompressed_size, font_size, NULL, 0);
  RL_FREE(decompressed);

  if (loaded.texture.id == 0) {
    TraceLog(LOG_WARNING, "Failed to load TTF font; falling back to default");
    return GetFontDefault();
  }

  return loaded;
}

static void update_timer(TimerState *state, double dt
#ifdef __linux__
                         ,
                         VirtualInput *input
#endif
) {
  if (IsKeyPressed(KEY_ESCAPE) || WindowShouldClose()) {
    state->should_exit = true;
    return;
  }
  if (IsKeyPressed(KEY_SPACE)) {
    state->paused = !state->paused;
  }
  if (state->paused) {
    return;
  }

  state->accumulator += dt;
  while (state->accumulator >= state->step_seconds && !state->should_exit) {
    state->accumulator -= state->step_seconds;
    state->tick--;

    if (state->tick < 0) {
      state->round++;
      state->tick = state->ticks_per_round - 1;
#ifdef __linux__
      tap_key(input, KEY_RIGHT);
      tap_key(input, KEY_NEXTSONG);
#endif
    }

    if (state->round > state->max_rounds) {
      state->should_exit = true;
    }
  }
}

static void draw_timer(const WindowConfig *cfg, const TimerState *state, Font font) {
  char label[32];
  snprintf(label, sizeof(label), "%02d-%02d", state->round, state->tick);

  int render_height = GetRenderHeight();
  int usable_height = render_height - cfg->top_border - cfg->bottom_border;
  if (usable_height < 1) {
    usable_height = 1;
  }

  float draw_font_size = (float)usable_height;
  Vector2 shadow_pos = {
      (float)(cfg->left_border + cfg->shadow_offset),
      (float)(cfg->top_border + cfg->shadow_offset)};
  Vector2 text_pos = {
      (float)cfg->left_border,
      (float)cfg->top_border};

  BeginDrawing();
  ClearBackground((Color){30, 30, 30, 255});
  DrawTextEx(font, label, shadow_pos, draw_font_size, 0.0f, BLACK);
  DrawTextEx(font, label, text_pos, draw_font_size, 0.0f, GREEN);
  EndDrawing();
}

int main(void) {
  WindowConfig cfg = {
      .x = 0,
      .y = 0,
      .width = 100,
      .height = 100,
      .font_size = 100,
      .left_border = 30,
      .top_border = 30,
      .right_border = 30,
      .bottom_border = 30,
      .shadow_offset = 20};

  TimerState state = {
      .round = 1,
      .max_rounds = 20,
      .tick = 19,
      .ticks_per_round = 20,
      .step_seconds = 1.0,
      .accumulator = 0.0,
      .paused = false,
      .should_exit = false};

#ifdef __linux__
  VirtualInput virtual_input = virtual_input_init();
#endif

  SetTargetFPS(60);
  InitWindow(cfg.width, cfg.height, "Timer");
  SetWindowPosition(cfg.x, cfg.y);
  SetWindowState(FLAG_WINDOW_TOPMOST | FLAG_WINDOW_RESIZABLE);

  Font font_ttf = load_embedded_font(cfg.font_size);

  char sample[32];
  snprintf(sample, sizeof(sample), "%02d-%02d", state.round, state.tick);
  float text_width =
      MeasureTextEx(font_ttf, sample, (float)cfg.font_size, 0.0f).x;

  cfg.width = cfg.left_border + (int)text_width + cfg.right_border;
  cfg.height = cfg.font_size + cfg.top_border + cfg.bottom_border;
  SetWindowSize(cfg.width, cfg.height);

  while (!state.should_exit) {
#ifdef __linux__
    update_timer(&state, (double)GetFrameTime(), &virtual_input);
#else
    update_timer(&state, (double)GetFrameTime());
#endif
    draw_timer(&cfg, &state, font_ttf);
  }

  if (font_ttf.texture.id != GetFontDefault().texture.id) {
    UnloadFont(font_ttf);
  }
  CloseWindow();

#ifdef __linux__
  virtual_input_destroy(&virtual_input);
#endif

  return 0;
}
