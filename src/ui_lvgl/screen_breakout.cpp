#include "config.h"
#if HAS_UI_LVGL

#include "screen_breakout.h"
#include "clock_face.h"
#include "panel_fb.h"
#include <math.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_32)
LV_FONT_DECLARE(ui_font_clock)

static const int W = PANEL_W, H = PANEL_H;
static const int ROWS = 5, COLS = 14, GAP = 6, HOP = 34;
#if UI_1024x600
static const int BRICK_W = 66, BRICK_H = 24, BRICK_Y = 20, TIME_Y = 250, DATE_Y = 420;
static const int PADDLE_W = 140, PADDLE_H = 12, PADDLE_Y = 562, BALL = 16;
static const float BALL_STEP = 3.6f, PADDLE_STEP = 9.0f;      // px per step
#else
static const int BRICK_W = 50, BRICK_H = 20, BRICK_Y = 14, TIME_Y = 194, DATE_Y = 338;
static const int PADDLE_W = 112, PADDLE_H = 10, PADDLE_Y = 450, BALL = 14;
static const float BALL_STEP = 2.9f, PADDLE_STEP = 7.0f;
#endif
static const int BRICK_X = (W - COLS * BRICK_W - (COLS - 1) * GAP) / 2;
static const uint32_t STEP_MS = 10, REFILL_MS = 700;
static const uint32_t COLORS[ROWS] = {0xE5484D, 0xF5852A, 0xF5D90A, 0x46A758, 0x3E7BFA};

static struct {
  lv_obj_t *screen, *brick[ROWS][COLS], *ball, *paddle, *date, *ampm;
  ClockFace face;
  char  time[8];
  bool  up[ROWS][COLS];
  int   left, walls;
  float x, y, vx, vy, px;       // ball centre, its step, paddle centre
  float hit;                    // where on the paddle the next bounce is meant to be, -1..1
  float aim;                    // and the angle it leaves at, from straight up
  uint32_t last, cleared;
} ui;

static lv_obj_t* box(lv_obj_t* parent, int w, int h, uint32_t color, int radius) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_radius(o, radius, 0);
  return o;
}

static float brickX(int c) { return BRICK_X + c * (BRICK_W + GAP); }
static float brickY(int r) { return BRICK_Y + r * (BRICK_H + GAP); }

static void refill() {
  ui.left = ROWS * COLS;
  for (int r = 0; r < ROWS; r++)
    for (int c = 0; c < COLS; c++) {
      ui.up[r][c] = true;
      lv_obj_remove_flag(ui.brick[r][c], LV_OBJ_FLAG_HIDDEN);
    }
}

// Picks a brick that still stands and the bounce that sends the ball there, so
// the last ones do not take forever.
static void takeAim() {
  float tx = lv_rand(0, W), ty = BRICK_Y;
  int k = ui.left ? (int)lv_rand(0, ui.left - 1) : -1;
  for (int r = 0; r < ROWS && k >= 0; r++)
    for (int c = 0; c < COLS && k >= 0; c++)
      if (ui.up[r][c] && k-- == 0) {
        tx = brickX(c) + BRICK_W / 2;
        ty = brickY(r) + BRICK_H / 2;
      }
  // Where the ball comes down, side walls included.
  const float floorY = PADDLE_Y - BALL / 2, span = W - BALL;
  float x = ui.x - BALL / 2 + ui.vx * (ui.vy > 0 ? (floorY - ui.y) / ui.vy : 0);
  x = fmodf(fabsf(x), 2 * span);
  if (x > span) x = 2 * span - x;
  ui.aim = atan2f(tx - (x + BALL / 2), floorY - ty) + (int)lv_rand(0, 60) / 1000.0f - 0.03f;
  if (ui.aim > 1.1f) ui.aim = 1.1f;
  if (ui.aim < -1.1f) ui.aim = -1.1f;
  ui.hit = ui.aim / 1.1f * 0.85f;
}

static void launch(float angle) {
  ui.vx = BALL_STEP * sinf(angle);
  ui.vy = -BALL_STEP * cosf(angle);
}

static void serve() {
  ui.x = ui.px;
  ui.y = PADDLE_Y - BALL / 2;
  ui.vx = ui.vy = 0;
  takeAim();
  launch(ui.aim);
}

static void hitBricks() {
  const int r0 = (int)((ui.y - BRICK_Y - BALL / 2) / (BRICK_H + GAP)), c0 = (int)((ui.x - BRICK_X - BALL / 2) / (BRICK_W + GAP));
  for (int r = r0 < 0 ? 0 : r0; r < ROWS && r <= r0 + 1; r++)
    for (int c = c0 < 0 ? 0 : c0; c < COLS && c <= c0 + 1; c++) {
      if (!ui.up[r][c]) continue;
      const float dx = ui.x - (brickX(c) + BRICK_W / 2), dy = ui.y - (brickY(r) + BRICK_H / 2);
      const float ox = (BRICK_W + BALL) / 2 - fabsf(dx), oy = (BRICK_H + BALL) / 2 - fabsf(dy);
      if (ox <= 0 || oy <= 0) continue;
      ui.up[r][c] = false;
      lv_obj_add_flag(ui.brick[r][c], LV_OBJ_FLAG_HIDDEN);
      if (--ui.left == 0) { ui.cleared = lv_tick_get(); ui.walls++; }
      // Off the side it came through, always away from the brick.
      if (ox < oy) ui.vx = dx < 0 ? -fabsf(ui.vx) : fabsf(ui.vx);
      else ui.vy = dy < 0 ? -fabsf(ui.vy) : fabsf(ui.vy);
      return;
    }
}

static void step() {
  const bool wasUp = ui.vy < 0;
  ui.x += ui.vx;
  ui.y += ui.vy;
  if (ui.x < BALL / 2) { ui.x = BALL / 2; ui.vx = fabsf(ui.vx); }
  if (ui.x > W - BALL / 2) { ui.x = W - BALL / 2; ui.vx = -fabsf(ui.vx); }
  if (ui.y < BALL / 2) { ui.y = BALL / 2; ui.vy = fabsf(ui.vy); }
  hitBricks();
  if (wasUp && ui.vy > 0) takeAim();

  float want = ui.vy > 0 ? ui.x - ui.hit * PADDLE_W / 2 : W / 2;
  const float lo = PADDLE_W / 2, hi = W - PADDLE_W / 2;
  want = want < lo ? lo : want > hi ? hi : want;
  const float d = want - ui.px, pace = ui.vy > 0 ? PADDLE_STEP : 2.0f;
  ui.px += d > pace ? pace : d < -pace ? -pace : d;

  if (ui.vy > 0 && ui.y >= PADDLE_Y - BALL / 2 && ui.y < PADDLE_Y + PADDLE_H && fabsf(ui.x - ui.px) <= (PADDLE_W + BALL) / 2) {
    ui.y = PADDLE_Y - BALL / 2;
    launch(ui.aim);
  }
  if (ui.y > H + BALL) serve();
}

lv_obj_t* breakoutCreate() {
  memset(&ui, 0, sizeof(ui));
  ui.screen = lv_obj_create(nullptr);
  lv_obj_remove_flag(ui.screen, LV_OBJ_FLAG_SCROLLABLE);
  for (int r = 0; r < ROWS; r++)
    for (int c = 0; c < COLS; c++) {
      ui.brick[r][c] = box(ui.screen, BRICK_W, BRICK_H, COLORS[r], 4);
      lv_obj_set_pos(ui.brick[r][c], (int)brickX(c), (int)brickY(r));
    }
  ui.paddle = box(ui.screen, PADDLE_W, PADDLE_H, 0x2BD4E8, PADDLE_H / 2);
  ui.ball = box(ui.screen, BALL, BALL, 0xFFFFFF, LV_RADIUS_CIRCLE);

  // After the ball: it passes behind the time.
  lv_obj_t* line = lv_obj_create(ui.screen);
  lv_obj_remove_style_all(line);
  lv_obj_remove_flag(line, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
  lv_obj_set_size(line, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(line, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_align(line, LV_ALIGN_TOP_MID, 0, TIME_Y - HOP);
  clockFaceCreate(ui.face, line, &ui_font_clock);
  lv_obj_set_style_pad_top(ui.face.row, HOP, 0);      // room to hop, or the digits get cut
  ui.ampm = lv_label_create(line);
  lv_obj_set_style_text_font(ui.ampm, &ui_font_32, 0);
  lv_obj_set_style_margin_left(ui.ampm, 14, 0);
  lv_label_set_text(ui.ampm, "");
  ui.date = lv_label_create(ui.screen);
  lv_obj_set_style_text_font(ui.date, &ui_font_32, 0);
  lv_label_set_text(ui.date, "");
  lv_obj_align(ui.date, LV_ALIGN_TOP_MID, 0, DATE_Y);

  ui.px = W / 2;
  refill();
  serve();
  return ui.screen;
}

static void hopCb(void* o, int32_t y) { lv_obj_set_style_translate_y((lv_obj_t*)o, y, 0); }

static void hop(lv_obj_t* o) {
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, o);
  lv_anim_set_exec_cb(&a, hopCb);
  lv_anim_set_values(&a, 0, -HOP);
  lv_anim_set_duration(&a, 200);
  lv_anim_set_reverse_duration(&a, 260);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_start(&a);
}

static void setText(lv_obj_t* l, const char* t, uint32_t color) {
  if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
  const lv_color_t c = lv_color_hex(color);
  if (!lv_color_eq(lv_obj_get_style_text_color(l, LV_PART_MAIN), c)) lv_obj_set_style_text_color(l, c, 0);
}

void breakoutUpdate(const UiClock& m) {
  const lv_color_t bg = lv_color_hex(m.bg);
  if (lv_obj_get_style_bg_opa(ui.screen, LV_PART_MAIN) != LV_OPA_COVER || !lv_color_eq(lv_obj_get_style_bg_color(ui.screen, LV_PART_MAIN), bg)) {
    lv_obj_set_style_bg_opa(ui.screen, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.screen, bg, 0);
  }
  const char *was = strchr(ui.time, ':'), *now = strchr(m.time, ':');
  if (was && now && strcmp(ui.time, m.time)) {
    if (strcmp(was, now)) hop(ui.face.minutes);
    if (was - ui.time != now - m.time || strncmp(ui.time, m.time, now - m.time)) hop(ui.face.hours);
  }
  memcpy(ui.time, m.time, sizeof(ui.time));
  clockFaceSet(ui.face, m.time, m.timeColor);
  setText(ui.ampm, m.ampm, m.dateColor);
  setText(ui.date, m.date, m.dateColor);
}

int breakoutWalls() { return ui.walls; }

void breakoutTick() {
  const uint32_t now = lv_tick_get();
  if (now - ui.last > 100) ui.last = now - STEP_MS;     // it was off the glass
  if (now - ui.last < STEP_MS) return;
  for (; now - ui.last >= STEP_MS; ui.last += STEP_MS) step();
  // Not on top of the ball.
  if (!ui.left && now - ui.cleared > REFILL_MS && ui.y > brickY(ROWS) + BALL) refill();
  lv_obj_set_pos(ui.ball, (int)(ui.x - BALL / 2), (int)(ui.y - BALL / 2));
  lv_obj_set_pos(ui.paddle, (int)(ui.px - PADDLE_W / 2), PADDLE_Y);
}

#endif  // HAS_UI_LVGL
