#include "setup_screen.h"

#include <lvgl.h>
#include <stdio.h>
#include <string.h>

#include "setup_portal.h"

namespace setup_screen {
namespace {

using setup_portal::State;

constexpr lv_color_t kBg = LV_COLOR_MAKE(0x10, 0x18, 0x28);
constexpr lv_color_t kText = LV_COLOR_MAKE(0xE6, 0xED, 0xF3);
constexpr lv_color_t kMuted = LV_COLOR_MAKE(0x9F, 0xB3, 0xC8);
constexpr lv_color_t kAccent = LV_COLOR_MAKE(0x4C, 0xC9, 0xF0);
constexpr lv_color_t kUp = LV_COLOR_MAKE(0x3D, 0xD5, 0x8A);
constexpr lv_color_t kDown = LV_COLOR_MAKE(0xF2, 0x5F, 0x5C);
constexpr lv_color_t kButton = LV_COLOR_MAKE(0x2A, 0x3B, 0x5C);
constexpr lv_color_t kGreen = LV_COLOR_MAKE(0x2E, 0x7D, 0x32);

constexpr int QR_PX = 280;
constexpr int QR_PAD = 20;  // the white border a scanner needs
constexpr int TEXT_X = 392, TEXT_W = 384;

lv_obj_t *g_scr = nullptr;
lv_obj_t *g_page = nullptr;
lv_obj_t *g_countdown = nullptr;
uint32_t g_shown = 0;  // Status::version on the glass
bool g_built = false;
Mode g_mode = Mode::Test;
const char *g_notice = nullptr;
Action g_action = Action::None;
bool g_retry = false;  // KeyFailed, and "Enter key again" was tapped

lv_obj_t *label(int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *text) {
  lv_obj_t *l = lv_label_create(g_page);
  lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
  lv_obj_set_width(l, w);
  lv_obj_set_pos(l, x, y);
  lv_label_set_text(l, text);
  return l;
}

void button(const char *text, int right, lv_color_t color, lv_event_cb_t cb) {
  constexpr int W = 200, H = 56;
  lv_obj_t *b = lv_button_create(g_page);
  lv_obj_set_size(b, W, H);
  lv_obj_set_pos(b, 800 - right - W, 404);
  lv_obj_set_style_bg_color(b, color, LV_PART_MAIN);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *l = lv_label_create(b);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_label_set_text(l, text);
  lv_obj_center(l);
}

void row(int y, const char *what, const char *detail, const char *result, lv_color_t color) {
  label(32, y, 210, &lv_font_montserrat_24, kText, what);
  lv_obj_t *d = label(262, y + 3, 380, &lv_font_montserrat_20, kMuted, detail);
  lv_label_set_long_mode(d, LV_LABEL_LONG_DOT);
  lv_obj_set_height(d, 26);
  lv_obj_t *r = label(648, y, 120, &lv_font_montserrat_24, color, result);
  lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

void onClose(lv_event_t *) {
  if (g_mode == Mode::Test) {
    setup_portal::end();
  } else {
    g_action = Action::Cancel;
  }
}
void onOpen(lv_event_t *) {
  if (g_mode == Mode::Test) {
    setup_portal::begin();
  } else {
    g_action = Action::Open;
  }
}
void onCard(lv_event_t *) { g_action = Action::Card; }
void onFinish(lv_event_t *) { g_action = Action::Finish; }
void onRetry(lv_event_t *) {
  g_retry = true;
  g_built = false;
}

// The way out while nothing has been entered yet.
void wayOut() {
  if (g_mode == Mode::FirstStart) {
    button("Load from SD card", 32, kButton, onCard);
  } else {
    button("Cancel", 32, kButton, onClose);
  }
}

void steps(const setup_portal::Status &s) {
  static const char *const names[] = {"WiFi", "Clock", "Kraken prices", "Kraken account"};
  const int n = g_mode == Mode::Test ? 1 : 4;
  for (int i = 0; i < n; ++i) {
    const setup_portal::StepStatus &x = s.steps[i];
    const char *text = "";
    lv_color_t color = kMuted;
    switch (x.state) {
      case setup_portal::StepState::Pending: break;
      case setup_portal::StepState::Running: text = "..."; color = kAccent; break;
      case setup_portal::StepState::Ok: text = "OK"; color = kUp; break;
      case setup_portal::StepState::Failed: text = "Failed"; color = kDown; break;
      case setup_portal::StepState::Skipped: text = "-"; break;
    }
    row(84 + i * 60, names[i], x.detail, text, color);
  }
}

void header(int step) {
  label(24, 14, 200, &lv_font_montserrat_24, kText, "Set up");
  static const char *const names[] = {"1. Connect phone", "2. WiFi and Kraken key", "3. Test"};
  static const int x[] = {396, 546, 730};
  for (int i = 0; i < 3; ++i) {
    label(x[i], 20, i == 2 ? 60 : 180, &lv_font_montserrat_14, i == step ? kAccent : kMuted, names[i]);
  }
  lv_obj_t *rule = lv_obj_create(g_page);
  lv_obj_remove_style_all(rule);
  lv_obj_set_size(rule, 800, 1);
  lv_obj_set_pos(rule, 0, 56);
  lv_obj_set_style_bg_color(rule, kMuted, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(rule, LV_OPA_30, LV_PART_MAIN);
}

void qr(const char *data) {
  lv_obj_t *box = lv_obj_create(g_page);
  lv_obj_remove_style_all(box);
  lv_obj_set_size(box, QR_PX + 2 * QR_PAD, QR_PX + 2 * QR_PAD);
  lv_obj_set_pos(box, 32, 66);
  lv_obj_set_style_bg_color(box, lv_color_white(), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_t *q = lv_qrcode_create(box);
  lv_qrcode_set_size(q, QR_PX);
  lv_qrcode_set_dark_color(q, lv_color_black());
  lv_qrcode_set_light_color(q, lv_color_white());
  lv_obj_center(q);
  if (lv_qrcode_update(q, data, strlen(data)) != LV_RESULT_OK) {
    // The text beside it still says everything the code does.
    lv_obj_delete(box);
    label(32, 200, 320, &lv_font_montserrat_20, kMuted, "The code could not be drawn. Use the text on the right.");
  }
}

void build(const setup_portal::Status &s) {
  lv_obj_clean(g_page);
  g_countdown = nullptr;
  char b[96];
  // After a rejected key the pages for joining come back on request.
  State view = s.state;
  if (view == State::KeyFailed && g_retry) {
    view = s.phones > 0 ? State::Joined : State::Waiting;
  }
  switch (view) {
    case State::Starting:
      header(0);
      label(32, 200, 736, &lv_font_montserrat_28, kText, "Opening the setup WiFi ...");
      break;
    case State::Waiting:
      header(0);
      // Neither the name nor the password holds a character that this
      // format would want escaped.
      snprintf(b, sizeof(b), "WIFI:T:WPA;S:%s;P:%s;;", s.ssid, s.password);
      qr(b);
      memset(b, 0, sizeof(b));
      label(TEXT_X, 76, TEXT_W, &lv_font_montserrat_28, kText, "Scan with your phone camera");
      label(TEXT_X, 158, TEXT_W, &lv_font_montserrat_20, kMuted,
            "Copy your Kraken key first: your phone may have no internet during setup. You can also add the key later.");
      label(TEXT_X, 270, TEXT_W, &lv_font_montserrat_14, kMuted, "Network");
      label(TEXT_X, 288, TEXT_W, &lv_font_montserrat_20, kText, s.ssid);
      label(TEXT_X, 326, TEXT_W, &lv_font_montserrat_14, kMuted, "Password, new every time");
      label(TEXT_X, 344, TEXT_W, &lv_font_montserrat_24, kText, s.password);
      g_countdown = label(32, 424, 400, &lv_font_montserrat_14, kMuted, "");
      if (g_notice != nullptr) {
        label(32, 396, 500, &lv_font_montserrat_14, kDown, g_notice);
      }
      wayOut();
      break;
    case State::Joined:
    case State::WifiFailed: {
      const bool failed = s.state == State::WifiFailed;
      header(1);
      qr(setup_portal::URL);
      if (failed) {
        label(TEXT_X, 92, TEXT_W, &lv_font_montserrat_28, kDown, "WiFi did not connect");
        snprintf(b, sizeof(b), "Check the password for %s and try again on your phone.", s.tested_ssid);
        label(TEXT_X, 136, TEXT_W, &lv_font_montserrat_20, kText, b);
        label(TEXT_X, 226, TEXT_W, &lv_font_montserrat_20, kMuted, "Join the setup WiFi again if your phone left it:");
        snprintf(b, sizeof(b), "%s\n%s", s.ssid, s.password);
        label(TEXT_X, 284, TEXT_W, &lv_font_montserrat_20, kText, b);
        memset(b, 0, sizeof(b));
      } else if (s.state == State::KeyFailed) {
        label(TEXT_X, 110, TEXT_W, &lv_font_montserrat_28, kText, "Enter the key again");
        label(TEXT_X, 156, TEXT_W, &lv_font_montserrat_20, kText, "Continue on the page on your phone.");
        label(TEXT_X, 216, TEXT_W, &lv_font_montserrat_20, kMuted,
              "Page closed? Scan this code, or open this address in your browser:");
        label(TEXT_X, 308, TEXT_W, &lv_font_montserrat_24, kText, "http://192.168.4.1");
      } else {
        label(TEXT_X, 110, TEXT_W, &lv_font_montserrat_28, kUp, "Phone connected");
        // Android does not open the page after a QR join; it posts a
        // "sign in" notification (seen on the user's phone, m30).
        label(TEXT_X, 152, TEXT_W, &lv_font_montserrat_20, kText, "Now tap the \"Sign in\" message on your phone.");
        label(TEXT_X, 216, TEXT_W, &lv_font_montserrat_20, kMuted,
              "No message? Scan this code, or open this address in your browser:");
        label(TEXT_X, 292, TEXT_W, &lv_font_montserrat_24, kText, "http://192.168.4.1");
      }
      g_countdown = label(32, 424, 400, &lv_font_montserrat_14, kMuted, "");
      if (s.state == State::KeyFailed) {
        button("Go on without it", 32, kButton, onFinish);
      } else if (g_mode != Mode::FirstStart) {
        button("Cancel", 32, kButton, onClose);
      }
      break;
    }
    case State::Testing:
      header(2);
      steps(s);
      break;
    case State::KeyFailed:
      header(2);
      steps(s);
      label(32, 328, 736, &lv_font_montserrat_20, kMuted, "Your WiFi is saved, this key is not.");
      button("Go on without it", 248, kButton, onFinish);
      button("Enter key again", 32, kGreen, onRetry);
      break;
    case State::Done:
      header(2);
      steps(s);
      if (g_mode == Mode::Test) {
        row(148, "Address", s.tested_ip, "OK", kUp);
        row(212, "Kraken key", s.key_entered ? "received, not tested" : "skipped", "", kMuted);
        label(32, 300, 736, &lv_font_montserrat_20, kMuted,
              "Test build: nothing was saved. The setup WiFi is off, your phone goes back to its own network.");
        button("Open again", 32, kGreen, onOpen);
      } else if (s.not_stored) {
        label(32, 328, 736, &lv_font_montserrat_20, kDown, "The settings could not be stored on the display.");
        button("Try again", 32, kGreen, onOpen);
      } else {
        const bool all = s.steps[1].state == setup_portal::StepState::Ok && s.steps[2].state == setup_portal::StepState::Ok;
        label(32, 328, 736, &lv_font_montserrat_20, kMuted,
              all ? "Saved. The setup WiFi is off, your phone goes back to its own network."
                  : "Saved. The WiFi works, but not everything answered. The display keeps trying after the start.");
        button("Start", 32, kGreen, onFinish);
      }
      break;
    case State::TimedOut:
    case State::Off:
      header(-1);
      label(32, 140, 736, &lv_font_montserrat_28, kText,
            s.state == State::TimedOut ? "The setup WiFi closed after 10 minutes" : "The setup WiFi is closed");
      if (setup_portal::lastError()[0] != '\0') {
        label(32, 200, 736, &lv_font_montserrat_20, kDown, setup_portal::lastError());
      }
      button("Open setup WiFi", 32, kGreen, onOpen);
      if (g_mode == Mode::FirstStart) {
        button("Load from SD card", 248, kButton, onCard);
      } else if (g_mode == Mode::Change) {
        button("Cancel", 248, kButton, onClose);
      }
      break;
  }
}

}  // namespace

void begin(Mode mode, const char *notice) {
  g_mode = mode;
  g_notice = notice;
  g_action = Action::None;
  g_retry = false;
  g_built = false;
  g_scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(g_scr, kBg, LV_PART_MAIN);
  lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);
  g_page = lv_obj_create(g_scr);
  lv_obj_remove_style_all(g_page);
  lv_obj_set_size(g_page, 800, 480);
  lv_obj_remove_flag(g_page, LV_OBJ_FLAG_SCROLLABLE);
  refresh();
  lv_screen_load(g_scr);
}

void refresh() {
  setup_portal::Status s = setup_portal::status();
  if (!g_built || s.version != g_shown) {
    g_built = true;
    g_shown = s.version;
    g_retry = g_retry && s.state == State::KeyFailed;
    build(s);
  }
  if (g_countdown != nullptr) {
    char b[48];
    const unsigned sec = static_cast<unsigned>((s.remaining_ms + 999) / 1000);
    snprintf(b, sizeof(b), "Setup WiFi closes in %u:%02u", sec / 60, sec % 60);
    if (strcmp(lv_label_get_text(g_countdown), b) != 0) {
      lv_label_set_text(g_countdown, b);
    }
  }
}

Action takeAction() {
  const Action a = g_action;
  g_action = Action::None;
  return a;
}

}  // namespace setup_screen
