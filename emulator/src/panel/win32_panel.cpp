#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>

#include "panel/surface_proto.h"
#include "panel/vnc_client.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kWinW = 1740;
constexpr int kWinH = 940;

struct ColorRGB {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

inline COLORREF to_cref(ColorRGB c) { return RGB(c.r, c.g, c.b); }

struct RectI {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

struct PointI {
  int x = 0;
  int y = 0;
};

bool point_in_rect(int x, int y, const RectI& r) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

struct CliOptions {
  std::string surface_sock = "tcp:127.0.0.1:4592";
  std::string vnc_host = "127.0.0.1";
  int vnc_port = 5932;
  bool self_test = false;
  double timeout_sec = 20.0;
  std::string title = "Behringer X32 Console";
};

bool parse_host_port(const std::string& spec, std::string& host, int& port) {
  auto pos = spec.rfind(':');
  if (pos == std::string::npos) {
    int p = std::atoi(spec.c_str());
    if (p > 0) {
      port = p;
      return true;
    }
    return false;
  }
  host = spec.substr(0, pos);
  if (host.empty()) host = "127.0.0.1";
  port = std::atoi(spec.substr(pos + 1).c_str());
  return port > 0;
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if ((a == "--surface" || a == "--sock") && i + 1 < argc) {
      opts.surface_sock = argv[++i];
    } else if (a == "--vnc" && i + 1 < argc) {
      if (!parse_host_port(argv[++i], opts.vnc_host, opts.vnc_port)) {
        std::fprintf(stderr, "Invalid --vnc value\n");
        return false;
      }
    } else if (a == "--self-test") {
      opts.self_test = true;
    } else if (a == "--timeout" && i + 1 < argc) {
      opts.timeout_sec = std::atof(argv[++i]);
    } else if (a == "--title" && i + 1 < argc) {
      opts.title = argv[++i];
    } else if (a == "-h" || a == "--help") {
      std::printf(
          "Usage: x32panel [--surface ENDPOINT] [--vnc HOST:PORT] [--self-test] "
          "[--timeout SEC] [--title TEXT]\n");
      std::exit(0);
    } else {
      std::fprintf(stderr, "Unknown arg: %s\n", a.c_str());
      return false;
    }
  }
  return true;
}

int run_self_test(const CliOptions& opts) {
  x32::SurfaceClient surf(opts.surface_sock);
  x32::VncClient vnc(opts.vnc_host, opts.vnc_port);
  vnc.set_count_non_black(true);
  surf.start();
  vnc.start();

  const auto start_tp = std::chrono::steady_clock::now();
  const auto deadline =
      start_tp + std::chrono::milliseconds(static_cast<int>(opts.timeout_sec * 1000.0));

  x32::VncSnapshot vs;
  x32::SurfaceSnapshot ss;
  bool ready = false;
  while (std::chrono::steady_clock::now() < deadline) {
    vs = vnc.snapshot(true);
    ss = surf.snapshot();
    const double elapsed_s =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
    if (vs.width == 800 && vs.height == 480 && vs.frame_count > 0 &&
        vs.non_black_pixels > 5000 && ss.rx_F > 0 && ss.rx_L > 0 &&
        ss.rx_M > 0 && ss.rx_D > 0 &&
        (!ss.scribble[0].name_text.empty() || elapsed_s >= 15.0)) {
      ready = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  if (!ready) {
    vs = vnc.snapshot(true);
    ss = surf.snapshot();
    std::fprintf(stderr,
                 "FAIL: timed out waiting for panel readiness "
                 "(vnc=%dx%d frames=%llu non_black=%zu rx_F=%llu rx_L=%llu "
                 "rx_M=%llu rx_D=%llu rx_C=%llu rx_frames=%llu connected=%d/%d)\n",
                 vs.width, vs.height,
                 static_cast<unsigned long long>(vs.frame_count),
                 vs.non_black_pixels,
                 static_cast<unsigned long long>(ss.rx_F),
                 static_cast<unsigned long long>(ss.rx_L),
                 static_cast<unsigned long long>(ss.rx_M),
                 static_cast<unsigned long long>(ss.rx_D),
                 static_cast<unsigned long long>(ss.rx_C),
                 static_cast<unsigned long long>(ss.rx_frames),
                 vs.connected ? 1 : 0, ss.connected ? 1 : 0);
    surf.stop();
    vnc.stop();
    return 1;
  }

  const bool ch1_mute_before = ss.mute_led[0];
  std::string ch1_scribble = ss.scribble[0].top_text + "/" + ss.scribble[0].name_text;

  bool ok_tx = true;
  ok_tx &= surf.send_fader(0, 0x07FCu);
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  ok_tx &= surf.send_strip_button(0, 0x40u, true);
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  ok_tx &= surf.send_strip_button(0, 0x40u, false);
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  ok_tx &= surf.send_encoder(1, 0x0Du, 1);

  bool mute_flipped = false;
  const auto flip_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
  while (std::chrono::steady_clock::now() < flip_deadline) {
    ss = surf.snapshot();
    if (ss.mute_led[0] != ch1_mute_before) {
      mute_flipped = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  vs = vnc.snapshot(true);
  ss = surf.snapshot();

  std::printf("vnc_size=%dx%d\n", vs.width, vs.height);
  std::printf("vnc_frames=%llu\n", static_cast<unsigned long long>(vs.frame_count));
  std::printf("vnc_non_black=%zu\n", vs.non_black_pixels);
  std::printf("rx_frames=%llu\n", static_cast<unsigned long long>(ss.rx_frames));
  std::printf("rx_F=%llu\n", static_cast<unsigned long long>(ss.rx_F));
  std::printf("rx_L=%llu\n", static_cast<unsigned long long>(ss.rx_L));
  std::printf("rx_M=%llu\n", static_cast<unsigned long long>(ss.rx_M));
  std::printf("rx_D=%llu\n", static_cast<unsigned long long>(ss.rx_D));
  std::printf("rx_C=%llu\n", static_cast<unsigned long long>(ss.rx_C));
  std::printf("rx_R=%llu\n", static_cast<unsigned long long>(ss.rx_R));
  std::printf("tx_frames=%llu\n", static_cast<unsigned long long>(ss.tx_frames));
  std::printf("ch1_scribble=%s\n", ch1_scribble.c_str());
  std::printf("ch1_fader_adc=%u\n", static_cast<unsigned>(ss.fader[0]));
  std::printf("ch1_mute_before=%d\n", ch1_mute_before ? 1 : 0);
  std::printf("ch1_mute_after=%d\n", ss.mute_led[0] ? 1 : 0);
  std::fflush(stdout);

  surf.stop();
  vnc.stop();

  if (!ok_tx || !mute_flipped) {
    std::fprintf(stderr, "FAIL: ok_tx=%d mute_flipped=%d\n", ok_tx ? 1 : 0,
                 mute_flipped ? 1 : 0);
    return 1;
  }
  std::printf("PASS: x32panel self-test\n");
  return 0;
}

ColorRGB scribble_color(std::uint8_t idx) {
  switch (idx & 7u) {
    case 0: return {22, 24, 28};
    case 1: return {204, 48, 48};
    case 2: return {44, 184, 78};
    case 3: return {232, 200, 42};
    case 4: return {52, 118, 232};
    case 5: return {202, 58, 184};
    case 6: return {42, 194, 214};
    case 7: default: return {230, 235, 242};
  }
}

struct SectionBox {
  RectI rect{};
  std::string title;
};

struct ButtonWidget {
  RectI rect{};
  std::uint8_t board_id = 0;
  std::uint8_t code = 0;
  std::string label;
  ColorRGB led_color{255, 165, 0};
  bool lit = false;
  bool pressed = false;
  int strip_idx = -1;
  int strip_kind = 0;
  bool is_bank = false;
};

struct EncoderWidget {
  RectI rect{};
  int cx = 0;
  int cy = 0;
  int radius = 16;
  std::uint8_t board_id = 1;
  std::uint8_t enc_subcmd = 0;
  std::uint8_t push_code = 0;
  std::string label;
  float angle = 0.0f;
};

struct FaderWidget {
  RectI rect{};
  int strip_idx = 0;
  std::uint16_t adc12 = 0;
};

RectI fader_cap_rect(const FaderWidget& f) {
  const double norm = static_cast<double>(f.adc12) / 4095.0;
  const int top_y = f.rect.y + 14;
  const int bot_y = f.rect.y + f.rect.h - 14;
  const int cy = bot_y - static_cast<int>(std::round(norm * (bot_y - top_y)));
  return RectI{f.rect.x + 2, cy - 11, f.rect.w - 4, 22};
}

class GdiCanvas {
 public:
  void init(HWND hwnd) {
    HDC wdc = GetDC(hwnd);
    dc_ = CreateCompatibleDC(wdc);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kWinW;
    bmi.bmiHeader.biHeight = -kWinH;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    bmp_ = CreateDIBSection(wdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    old_bmp_ = SelectObject(dc_, bmp_);
    ReleaseDC(hwnd, wdc);

    font_xxs_ = CreateFontA(-10, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    font_xs_ = CreateFontA(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    font_bold_ = CreateFontA(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, "Segoe UI");
    SetBkMode(dc_, TRANSPARENT);
  }

  ~GdiCanvas() {
    if (dc_) {
      if (old_bmp_) SelectObject(dc_, old_bmp_);
      if (bmp_) DeleteObject(bmp_);
      DeleteDC(dc_);
    }
    if (font_xxs_) DeleteObject(font_xxs_);
    if (font_xs_) DeleteObject(font_xs_);
    if (font_bold_) DeleteObject(font_bold_);
  }

  HDC dc() const { return dc_; }

  void fill_rect(const RectI& r, ColorRGB c) {
    RECT wr{r.x, r.y, r.x + r.w, r.y + r.h};
    SetDCBrushColor(dc_, to_cref(c));
    FillRect(dc_, &wr, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
  }

  void draw_rect(const RectI& r, ColorRGB c) {
    HGDIOBJ old_p = SelectObject(dc_, GetStockObject(DC_PEN));
    HGDIOBJ old_b = SelectObject(dc_, GetStockObject(NULL_BRUSH));
    SetDCPenColor(dc_, to_cref(c));
    Rectangle(dc_, r.x, r.y, r.x + r.w, r.y + r.h);
    SelectObject(dc_, old_b);
    SelectObject(dc_, old_p);
  }

  void draw_line(int x0, int y0, int x1, int y1, ColorRGB c) {
    HGDIOBJ old_p = SelectObject(dc_, GetStockObject(DC_PEN));
    SetDCPenColor(dc_, to_cref(c));
    MoveToEx(dc_, x0, y0, nullptr);
    LineTo(dc_, x1, y1);
    SelectObject(dc_, old_p);
  }

  void fill_circle(int cx, int cy, int r, ColorRGB c) {
    COLORREF cr = to_cref(c);
    HGDIOBJ old_b = SelectObject(dc_, GetStockObject(DC_BRUSH));
    HGDIOBJ old_p = SelectObject(dc_, GetStockObject(DC_PEN));
    SetDCBrushColor(dc_, cr);
    SetDCPenColor(dc_, cr);
    Ellipse(dc_, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc_, old_p);
    SelectObject(dc_, old_b);
  }

  void draw_circle(int cx, int cy, int r, ColorRGB c) {
    HGDIOBJ old_b = SelectObject(dc_, GetStockObject(NULL_BRUSH));
    HGDIOBJ old_p = SelectObject(dc_, GetStockObject(DC_PEN));
    SetDCPenColor(dc_, to_cref(c));
    Ellipse(dc_, cx - r, cy - r, cx + r + 1, cy + r + 1);
    SelectObject(dc_, old_p);
    SelectObject(dc_, old_b);
  }

  void draw_text(const std::string& text, int x, int y, ColorRGB c, int font_kind,
                 bool center_x = true, bool center_y = true) {
    if (text.empty()) return;
    HFONT f = (font_kind == 2) ? font_bold_ : ((font_kind == 1) ? font_xs_ : font_xxs_);
    HGDIOBJ old_f = SelectObject(dc_, f);
    SetTextColor(dc_, to_cref(c));
    RECT tr{x, y, x + 1, y + 1};
    UINT flags = DT_SINGLELINE | DT_NOCLIP;
    if (center_x || center_y) {
      SIZE sz{};
      GetTextExtentPoint32A(dc_, text.c_str(), static_cast<int>(text.size()), &sz);
      const int dx = center_x ? (x - sz.cx / 2) : x;
      const int dy = center_y ? (y - sz.cy / 2) : y;
      tr = {dx, dy, dx + sz.cx + 4, dy + sz.cy + 4};
    }
    DrawTextA(dc_, text.c_str(), static_cast<int>(text.size()), &tr, flags);
    SelectObject(dc_, old_f);
  }

 private:
  HDC dc_ = nullptr;
  HBITMAP bmp_ = nullptr;
  HGDIOBJ old_bmp_ = nullptr;
  HFONT font_xxs_ = nullptr;
  HFONT font_xs_ = nullptr;
  HFONT font_bold_ = nullptr;
};

struct PanelApp {
  CliOptions opts;
  std::unique_ptr<x32::SurfaceClient> surf;
  std::unique_ptr<x32::VncClient> vnc;
  GdiCanvas canvas;
  HWND hwnd = nullptr;

  std::vector<SectionBox> sections;
  std::vector<EncoderWidget> encoders;
  std::vector<ButtonWidget> buttons;
  std::vector<FaderWidget> faders;
  std::vector<RectI> strip_rects;
  std::vector<RectI> scribble_rects;
  std::vector<RectI> strip_meter_rects;
  std::vector<PointI> gate_led_pts;
  std::vector<PointI> comp_led_pts;
  std::vector<RectI> assign_scrib_rects;

  RectI vnc_rect{670, 30, 800, 480};
  RectI ch_in_meter_rect{100, 52, 16, 76};
  RectI ch_gr_meter_rect{96, 434, 14, 96};
  RectI main_l_rect{1504, 266, 18, 264};
  RectI main_r_rect{1528, 266, 18, 264};
  RectI solo_bar_rect{1562, 266, 18, 264};

  struct EqModeLed {
    std::uint8_t code;
    const char* lbl;
  };
  const EqModeLed eq_mode_leds[6] = {
      {0x1C, "HCUT"}, {0x1B, "HSHV"}, {0x1A, "VEQ"},
      {0x19, "PEQ"},  {0x18, "LSHV"}, {0x17, "LCUT"},
  };

  std::vector<std::uint32_t> vnc_bgra;
  BITMAPINFO vnc_bmi{};
  std::uint64_t last_vnc_frame = 0;

  std::uint32_t fader_seen[25]{};
  std::chrono::steady_clock::time_point fader_hold_until[25]{};
  std::chrono::steady_clock::time_point last_fader_tx = std::chrono::steady_clock::now();

  int active_btn = -1;
  int active_fader = -1;
  int fader_grab_offset = 0;
  int active_enc = -1;
  int enc_last_pos = 0;
  bool enc_moved = false;
  int pending_enc_release_idx = -1;
  std::chrono::steady_clock::time_point pending_enc_release_at{};
  int mouse_x = -1;
  int mouse_y = -1;
  bool vnc_mouse_down = false;
  std::uint8_t vnc_btn_mask = 0;
  int wheel_accum = 0;
  int last_send_bank_base = -1;

  std::string status_text = "BEHRINGER X32  |  Connecting...";
  std::chrono::steady_clock::time_point last_status_at{};

  void build_layout() {
    auto add_btn = [&](int x, int y, int w, int h, std::uint8_t brd,
                       std::uint8_t code, const std::string& lbl,
                       ColorRGB col = {245, 165, 35}, bool is_bank = false) {
      ButtonWidget b;
      b.rect = {x, y, w, h};
      b.board_id = brd;
      b.code = code;
      b.label = lbl;
      b.led_color = col;
      b.is_bank = is_bank;
      buttons.push_back(b);
    };
    auto add_enc = [&](int cx, int cy, int r, std::uint8_t brd, std::uint8_t sub,
                       std::uint8_t push, const std::string& lbl) {
      EncoderWidget e;
      e.cx = cx;
      e.cy = cy;
      e.radius = r;
      e.rect = {cx - r - 10, cy - r - 8, (r + 10) * 2, r * 2 + 24};
      e.board_id = brd;
      e.enc_subcmd = sub;
      e.push_code = push;
      e.label = lbl;
      encoders.push_back(e);
    };

    sections.push_back({{12, 26, 192, 214}, "CONFIG / PREAMP"});
    add_enc(50, 78, 16, 1, 0x00, 0x00, "GAIN");
    add_enc(166, 78, 16, 1, 0x01, 0x00, "FREQ");
    add_btn(22, 146, 52, 24, 1, 0x01, "48V", {238, 64, 64});
    add_btn(82, 146, 46, 24, 1, 0x02, "POL", {245, 195, 45});
    add_btn(136, 146, 58, 24, 1, 0x03, "LO CUT", {245, 165, 35});
    add_btn(136, 206, 58, 22, 1, 0x00, "VIEW", {224, 230, 240});

    sections.push_back({{12, 248, 192, 152}, "GATE"});
    add_enc(58, 304, 16, 1, 0x02, 0x00, "THRESH");
    add_btn(116, 286, 76, 26, 1, 0x06, "GATE", {245, 165, 35});
    add_btn(116, 322, 76, 22, 1, 0x04, "VIEW", {224, 230, 240});

    sections.push_back({{12, 408, 192, 154}, "DYNAMICS"});
    add_enc(58, 464, 16, 1, 0x03, 0x00, "THRESH");
    add_btn(120, 448, 72, 26, 1, 0x07, "COMP", {245, 165, 35});
    add_btn(120, 484, 72, 22, 1, 0x05, "VIEW", {224, 230, 240});

    sections.push_back({{212, 26, 186, 536}, "EQUALIZER"});
    add_btn(224, 206, 68, 24, 1, 0x08, "MODE", {245, 165, 35});
    add_enc(340, 86, 16, 1, 0x04, 0x00, "Q");
    add_enc(340, 164, 16, 1, 0x05, 0x00, "FREQ");
    add_enc(340, 242, 16, 1, 0x06, 0x00, "GAIN");
    add_btn(224, 304, 162, 26, 1, 0x09, "EQUALIZER", {245, 165, 35});
    add_btn(224, 354, 76, 32, 1, 0x0B, "HIGH", {245, 195, 45});
    add_btn(310, 354, 76, 32, 1, 0x0C, "HI MID", {245, 195, 45});
    add_btn(224, 398, 76, 32, 1, 0x0D, "LO MID", {245, 195, 45});
    add_btn(310, 398, 76, 32, 1, 0x0E, "LOW", {245, 195, 45});
    add_btn(310, 526, 76, 24, 1, 0x0A, "VIEW", {224, 230, 240});

    sections.push_back({{406, 26, 142, 536}, "BUS SENDS"});
    add_enc(442, 86, 15, 1, 0x07, 0x00, "SEND 1");
    add_enc(442, 196, 15, 1, 0x08, 0x00, "SEND 2");
    add_enc(442, 306, 15, 1, 0x09, 0x00, "SEND 3");
    add_enc(442, 416, 15, 1, 0x0A, 0x00, "SEND 4");
    add_btn(482, 74, 56, 28, 1, 0x10, "1-4", {245, 165, 35});
    add_btn(482, 184, 56, 28, 1, 0x11, "5-8", {245, 165, 35});
    add_btn(482, 294, 56, 28, 1, 0x12, "9-12", {245, 165, 35});
    add_btn(482, 404, 56, 28, 1, 0x13, "13-16", {245, 165, 35});
    add_btn(482, 526, 56, 24, 1, 0x0F, "VIEW", {224, 230, 240});

    sections.push_back({{556, 26, 102, 84}, "USB REC"});
    add_btn(584, 74, 62, 24, 1, 0x30, "VIEW", {224, 230, 240});

    sections.push_back({{556, 118, 102, 444}, "MAIN BUS"});
    add_enc(607, 174, 16, 1, 0x0B, 0x00, "M/C LVL");
    add_btn(568, 224, 78, 28, 1, 0x15, "MONO BUS", {245, 165, 35});
    add_enc(607, 304, 16, 1, 0x0C, 0x00, "PAN/BAL");
    add_btn(568, 356, 78, 28, 1, 0x16, "STEREO", {245, 165, 35});
    add_btn(568, 526, 78, 24, 1, 0x14, "VIEW", {224, 230, 240});

    for (int i = 0; i < 6; ++i) {
      add_enc(vnc_rect.x + 68 + i * 132, 536, 15, 1,
              static_cast<std::uint8_t>(0x0D + i),
              static_cast<std::uint8_t>(0x17 + i), "ENC " + std::to_string(i + 1));
    }

    struct NavDef { std::uint8_t code; const char* label; };
    const NavDef navs[] = {
        {0x22, "HOME"},    {0x23, "METERS"},   {0x24, "ROUTING"}, {0x25, "SETUP"},
        {0x26, "LIBRARY"}, {0x27, "EFFECTS"},  {0x28, "MUTE GRP"},{0x29, "UTILITY"},
        {0x1e, "LEFT"},    {0x1f, "RIGHT"},    {0x1d, "UP"},      {0x20, "DOWN"},
    };
    const int nav_x = 1482;
    for (int i = 0; i < 12; ++i) {
      int col = i % 2;
      int row = i / 2;
      add_btn(nav_x + col * 74, 26 + row * 34, 70, 28, 1, navs[i].code,
              navs[i].label, {245, 145, 30});
    }

    sections.push_back({{1482, 236, 144, 326}, "MAIN / SOLO"});
    sections.push_back({{1634, 26, 94, 258}, "MONITOR"});
    add_btn(1644, 62, 74, 28, 0, 0x01, "MONO", {245, 195, 45});
    add_btn(1644, 102, 74, 28, 0, 0x02, "DIM", {238, 64, 64});
    add_btn(1644, 248, 74, 24, 0, 0x00, "VIEW", {224, 230, 240});

    sections.push_back({{1634, 294, 94, 268}, "TALKBACK"});
    add_btn(1644, 330, 74, 28, 0, 0x03, "TALK A", {245, 165, 35});
    add_btn(1644, 370, 74, 28, 0, 0x04, "TALK B", {245, 165, 35});
    add_btn(1644, 526, 74, 24, 0, 0x05, "VIEW", {224, 230, 240});

    const NavDef left_banks[] = {
        {0x00, "DAW"}, {0x01, "CH 1-16"}, {0x02, "CH 17-32"},
        {0x03, "AUX/FX"}, {0x04, "BUS MSTR"},
    };
    for (int i = 0; i < 5; ++i) {
      add_btn(12, 588 + i * 64, 66, 46, 4, left_banks[i].code,
              left_banks[i].label, {55, 208, 98}, true);
    }

    const NavDef right_banks[] = {
        {0x00, "SENDS"}, {0x01, "DCA 1-8"}, {0x02, "BUS 1-8"},
        {0x03, "BUS 9-16"}, {0x04, "MTX / MC"},
    };
    for (int i = 0; i < 5; ++i) {
      const ColorRGB col = (i == 0) ? ColorRGB{245, 92, 32}
                                    : ColorRGB{55, 196, 232};
      add_btn(880, 588 + i * 64, 66, 46, 8, right_banks[i].code,
              right_banks[i].label, col, true);
    }

    const int strip_h = 358;
    const int strip_y = 572;
    for (int s = 0; s < 25; ++s) {
      int sx = 0;
      int sw = 48;
      if (s < 16) {
        sx = 84 + s * 49 + (s >= 8 ? 6 : 0);
      } else if (s < 24) {
        sx = 952 + (s - 16) * 49;
      } else {
        sx = 952 + 8 * 49 + 6;
        sw = 50;
      }

      std::uint8_t brd = 4, slot = static_cast<std::uint8_t>(s);
      x32::strip_to_board_slot(s, brd, slot);
      strip_rects.push_back({sx, strip_y, sw, strip_h});

      ButtonWidget sel;
      sel.rect = {sx + 4, strip_y + 4, sw - 8, 20};
      sel.board_id = brd;
      sel.code = static_cast<std::uint8_t>(0x20 + slot);
      sel.label = (s == 24) ? "MAIN" : "SEL";
      sel.led_color = {55, 208, 98};
      sel.strip_idx = s;
      sel.strip_kind = 1;
      buttons.push_back(sel);

      comp_led_pts.push_back({sx + 7, strip_y + 30});
      gate_led_pts.push_back({sx + sw - 7, strip_y + 30});
      strip_meter_rects.push_back({sx + 3, strip_y + 132, 8, strip_h - 142});
      scribble_rects.push_back({sx + 2, strip_y + 38, sw - 4, 38});

      ButtonWidget solo;
      solo.rect = {sx + 4, strip_y + 80, sw - 8, 20};
      solo.board_id = brd;
      solo.code = static_cast<std::uint8_t>(0x30 + slot);
      solo.label = "SOLO";
      solo.led_color = {245, 200, 45};
      solo.strip_idx = s;
      solo.strip_kind = 2;
      buttons.push_back(solo);

      ButtonWidget mute;
      mute.rect = {sx + 4, strip_y + 104, sw - 8, 20};
      mute.board_id = brd;
      mute.code = static_cast<std::uint8_t>(0x40 + slot);
      mute.label = "MUTE";
      mute.led_color = {238, 56, 56};
      mute.strip_idx = s;
      mute.strip_kind = 3;
      buttons.push_back(mute);

      FaderWidget f;
      f.rect = {sx + 13, strip_y + 128, sw - 15, strip_h - 134};
      f.strip_idx = s;
      faders.push_back(f);
    }

    const int br_x = 1408;
    sections.push_back({{br_x, 572, 320, 62}, "SCENES"});
    add_btn(br_x + 8, 596, 54, 28, 1, 0x2B, "PREV", {224, 230, 240});
    add_btn(br_x + 68, 596, 54, 28, 1, 0x2C, "NEXT", {224, 230, 240});
    add_btn(br_x + 128, 596, 58, 28, 1, 0x2E, "UNDO", {245, 195, 45});
    add_btn(br_x + 192, 596, 54, 28, 1, 0x2F, "GO", {55, 208, 98});
    add_btn(br_x + 252, 596, 58, 28, 1, 0x2D, "VIEW", {224, 230, 240});

    sections.push_back({{br_x, 640, 320, 222}, "ASSIGN"});
    for (int i = 0; i < 4; ++i) {
      const int ax = br_x + 42 + i * 78;
      add_enc(ax, 680, 14, 0, static_cast<std::uint8_t>(i), 0x00,
              "A" + std::to_string(i + 1));
      assign_scrib_rects.push_back({ax - 34, 712, 68, 26});
    }
    for (int i = 0; i < 8; ++i) {
      int col = i % 4;
      int row = i / 4;
      add_btn(br_x + 10 + col * 76, 746 + row * 34, 70, 26, 0,
              static_cast<std::uint8_t>(0x06 + i), "BTN " + std::to_string(i + 5),
              {245, 165, 35});
    }
    add_btn(br_x + 10, 822, 62, 28, 0, 0x0E, "SET A", {238, 64, 64});
    add_btn(br_x + 80, 822, 62, 28, 0, 0x0F, "SET B", {245, 165, 35});
    add_btn(br_x + 150, 822, 62, 28, 0, 0x10, "SET C", {55, 196, 232});
    add_btn(br_x + 244, 822, 66, 28, 1, 0x31, "VIEW", {224, 230, 240});

    sections.push_back({{br_x, 868, 320, 62}, "MUTE GROUPS"});
    for (int i = 0; i < 6; ++i) {
      add_btn(br_x + 10 + i * 51, 892, 44, 28, 0,
              static_cast<std::uint8_t>(0x11 + i), "M" + std::to_string(i + 1),
              {238, 56, 56});
    }
    add_btn(1494, 534, 120, 22, 8, 0x05, "CLR SOLO", {245, 195, 45});

    vnc_bgra.assign(800u * 480u, 0xFF000000u);
    vnc_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vnc_bmi.bmiHeader.biWidth = 800;
    vnc_bmi.bmiHeader.biHeight = -480;
    vnc_bmi.bmiHeader.biPlanes = 1;
    vnc_bmi.bmiHeader.biBitCount = 32;
    vnc_bmi.bmiHeader.biCompression = BI_RGB;
  }

  static std::uint16_t quantize_adc(int raw) {
    int c = std::max(0, std::min(4092, raw));
    return static_cast<std::uint16_t>((c + 2) & ~3);
  }

  void update_fader_from_y(int idx, int my, bool force_tx) {
    FaderWidget& f = faders[idx];
    const int top = f.rect.y + 14;
    const int bot = f.rect.y + f.rect.h - 14;
    const bool fine = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const int eff_y = my - fader_grab_offset;
    double norm = 1.0 - static_cast<double>(eff_y - top) / std::max(1, bot - top);
    norm = std::max(0.0, std::min(1.0, norm));
    std::uint16_t next_adc = quantize_adc(static_cast<int>(std::lround(norm * 4092.0)));
    if (fine && !force_tx) {
      int delta = static_cast<int>(next_adc) - static_cast<int>(f.adc12);
      int step = delta / 3;
      if (step == 0 && std::abs(delta) >= 4) step = (delta > 0) ? 4 : -4;
      next_adc = quantize_adc(static_cast<int>(f.adc12) + step);
      f.adc12 = next_adc;
      RectI cap = fader_cap_rect(f);
      fader_grab_offset = my - (cap.y + cap.h / 2);
    } else {
      f.adc12 = next_adc;
    }
    const auto now = std::chrono::steady_clock::now();
    fader_hold_until[idx] = now + std::chrono::milliseconds(120);
    if (force_tx || now - last_fader_tx >= std::chrono::milliseconds(20)) {
      last_fader_tx = now;
      surf->send_fader(f.strip_idx, f.adc12);
    }
  }

  void draw_meter_bar(const RectI& r, std::uint32_t bits, int num_segs,
                      bool top_down_gr = false) {
    canvas.fill_rect(r, {14, 16, 20});
    canvas.draw_rect(r, {48, 52, 60});
    const int gap = 2;
    const int seg_h = std::max(2, (r.h - (num_segs + 1) * gap) / num_segs);
    for (int i = 0; i < num_segs; ++i) {
      const int sy = top_down_gr
                         ? (r.y + gap + i * (seg_h + gap))
                         : (r.y + r.h - gap - (i + 1) * seg_h - i * gap);
      RectI sr{r.x + 2, sy, std::max(2, r.w - 4), seg_h};
      const bool on = (bits & (1u << i)) != 0;
      ColorRGB c{34, 38, 44};
      if (on) {
        if (top_down_gr) {
          c = {(i >= num_segs - 2) ? std::uint8_t(235) : std::uint8_t(245),
               (i >= num_segs - 2) ? std::uint8_t(65) : std::uint8_t(165), 38};
        } else if (i >= num_segs - 2) {
          c = {238, 52, 52};
        } else if (i >= num_segs - 5) {
          c = {244, 196, 40};
        } else {
          c = {46, 214, 92};
        }
      }
      canvas.fill_rect(sr, c);
    }
  }

  void draw_scribble(const RectI& r, const x32::ScribbleStrip& sc,
                     const std::string& fallback_top) {
    canvas.fill_rect({r.x - 1, r.y - 1, r.w + 2, r.h + 2}, {10, 12, 15});
    const bool inv = (sc.color & 8u) != 0;
    ColorRGB base = scribble_color(sc.color);
    ColorRGB bg = inv ? ColorRGB{16, 18, 22} : base;
    ColorRGB fg = inv ? base : ((sc.color & 7u) == 0 ? ColorRGB{225, 230, 238}
                                                     : ColorRGB{14, 16, 20});
    canvas.fill_rect(r, bg);
    canvas.draw_rect(r, inv ? base : ColorRGB{72, 78, 88});

    std::string top = sc.top_text.empty() ? fallback_top : sc.top_text;
    if (!sc.sub_text.empty() && r.h >= 34) top += ">" + sc.sub_text;
    if (r.h >= 34) {
      canvas.draw_text(top, r.x + r.w / 2, r.y + 9, fg, 0);
      if (!sc.name_text.empty()) {
        canvas.draw_text(sc.name_text, r.x + r.w / 2, r.y + r.h - 10, fg, 2);
      } else if (!sc.sub_text.empty()) {
        canvas.draw_text(sc.sub_text, r.x + r.w / 2, r.y + r.h - 10, fg, 0);
      }
    } else {
      canvas.draw_text(top, r.x + r.w / 2, r.y + r.h / 2, fg, 0);
    }
  }

  void draw_encoder(const EncoderWidget& e, std::uint16_t ring_bits,
                    bool hovered, bool pushed) {
    const int ring_r = e.radius + 6;
    const bool ring_en = (ring_bits & 0x1FFFu) != 0;
    for (int i = 0; i < 13; ++i) {
      const float t = static_cast<float>(i) / 12.0f;
      const float ang = (-135.0f + t * 270.0f) * (kPi / 180.0f);
      const int lx = e.cx + static_cast<int>(std::round(std::sin(ang) * ring_r));
      const int ly = e.cy - static_cast<int>(std::round(std::cos(ang) * ring_r));
      const bool on = ring_en && ((ring_bits & (1u << i)) != 0);
      if (on) {
        canvas.fill_circle(lx, ly, 2, {255, 178, 42});
      } else {
        canvas.fill_rect({lx - 1, ly - 1, 2, 2}, {48, 52, 60});
      }
    }

    canvas.fill_circle(e.cx + 1, e.cy + 2, e.radius, {12, 14, 17});
    const int kr = pushed ? (e.radius - 1) : e.radius;
    canvas.fill_circle(e.cx, e.cy, kr,
                       {hovered ? std::uint8_t(66) : std::uint8_t(54),
                        hovered ? std::uint8_t(72) : std::uint8_t(59),
                        hovered ? std::uint8_t(82) : std::uint8_t(68)});
    canvas.fill_circle(e.cx, e.cy, std::max(4, kr - 4), {34, 37, 44});
    canvas.draw_circle(e.cx, e.cy, kr,
                       {hovered ? std::uint8_t(140) : std::uint8_t(96),
                        hovered ? std::uint8_t(148) : std::uint8_t(104),
                        hovered ? std::uint8_t(162) : std::uint8_t(118)});

    float disp_angle = e.angle;
    if (ring_en) {
      int lo = -1, hi = -1;
      for (int i = 0; i < 13; ++i) {
        if ((ring_bits & (1u << i)) != 0) {
          if (lo < 0) lo = i;
          hi = i;
        }
      }
      if (hi >= 0) {
        const float pos = (lo > 0 && lo + hi == 12)
                              ? (0.5f * static_cast<float>(lo + hi))
                              : static_cast<float>(hi);
        disp_angle = (-135.0f + (pos / 12.0f) * 270.0f) * (kPi / 180.0f);
      }
    }
    const float ix = std::sin(disp_angle);
    const float iy = -std::cos(disp_angle);
    canvas.draw_line(e.cx + static_cast<int>(ix * 4.0f),
                     e.cy + static_cast<int>(iy * 4.0f),
                     e.cx + static_cast<int>(ix * static_cast<float>(kr - 2)),
                     e.cy + static_cast<int>(iy * static_cast<float>(kr - 2)),
                     {236, 240, 248});
    canvas.draw_text(e.label, e.cx, e.rect.y + e.rect.h - 6, {195, 202, 214}, 0);
  }

  void draw_button(const ButtonWidget& b, bool hovered) {
    RectI r = b.rect;
    if (b.pressed) {
      r.x += 1;
      r.y += 1;
    }
    canvas.fill_rect({b.rect.x + 1, b.rect.y + 2, b.rect.w, b.rect.h}, {12, 13, 16});

    ColorRGB bg{48, 52, 60};
    ColorRGB fg{214, 220, 230};
    ColorRGB rim{86, 92, 106};
    if (b.pressed) {
      bg = {88, 94, 108};
      fg = {255, 255, 255};
      rim = {160, 168, 184};
    } else if (b.lit) {
      bg = b.led_color;
      const int lum = (bg.r * 299 + bg.g * 587 + bg.b * 114) / 1000;
      fg = (lum > 135) ? ColorRGB{14, 16, 20} : ColorRGB{250, 252, 255};
      rim = {static_cast<std::uint8_t>(std::min(255, bg.r + 40)),
             static_cast<std::uint8_t>(std::min(255, bg.g + 40)),
             static_cast<std::uint8_t>(std::min(255, bg.b + 40))};
    } else if (hovered) {
      bg = {62, 67, 78};
      rim = {128, 136, 152};
    }
    canvas.fill_rect(r, bg);
    if (!b.pressed) {
      canvas.draw_line(
          r.x + 1, r.y + 1, r.x + r.w - 2, r.y + 1,
          {static_cast<std::uint8_t>(std::min(255, bg.r + 24)),
           static_cast<std::uint8_t>(std::min(255, bg.g + 24)),
           static_cast<std::uint8_t>(std::min(255, bg.b + 24))});
    }
    canvas.draw_rect(r, rim);
    canvas.draw_text(b.label, r.x + r.w / 2, r.y + r.h / 2, fg, 0);
  }

  void draw_fader(const FaderWidget& f, bool is_main, bool hovered, bool active) {
    const int tx = f.rect.x + f.rect.w / 2;
    const int top_y = f.rect.y + 14;
    const int bot_y = f.rect.y + f.rect.h - 14;
    constexpr double kTickNorms[] = {1.0, 0.875, 0.75, 0.625, 0.50, 0.375, 0.25, 0.125, 0.0};
    for (std::size_t ti = 0; ti < 9; ++ti) {
      const int ty = bot_y - static_cast<int>(std::round(kTickNorms[ti] * (bot_y - top_y)));
      if (ti == 2) {
        canvas.draw_line(f.rect.x + 2, ty, tx - 5, ty, {235, 190, 65});
        canvas.draw_line(tx + 5, ty, f.rect.x + f.rect.w - 3, ty, {235, 190, 65});
      } else {
        canvas.draw_line(f.rect.x + 4, ty, tx - 6, ty, {92, 98, 112});
        canvas.draw_line(tx + 6, ty, f.rect.x + f.rect.w - 5, ty, {92, 98, 112});
      }
    }
    RectI slot_outer{tx - 3, f.rect.y + 8, 6, f.rect.h - 16};
    canvas.fill_rect(slot_outer, {12, 13, 16});
    canvas.draw_rect(slot_outer, {52, 56, 66});

    const RectI cap = fader_cap_rect(f);
    const int cy = cap.y + cap.h / 2;
    canvas.fill_rect({cap.x + 1, cap.y + 3, cap.w, cap.h}, {10, 11, 14});
    ColorRGB body = is_main ? ColorRGB{216, 168, 52} : ColorRGB{194, 200, 210};
    if (active || hovered) {
      body.r = static_cast<std::uint8_t>(std::min(255, body.r + 18));
      body.g = static_cast<std::uint8_t>(std::min(255, body.g + 18));
      body.b = static_cast<std::uint8_t>(std::min(255, body.b + 18));
    }
    canvas.fill_rect(cap, body);
    canvas.draw_line(
        cap.x + 1, cap.y + 1, cap.x + cap.w - 2, cap.y + 1,
        {static_cast<std::uint8_t>(std::min(255, body.r + 30)),
         static_cast<std::uint8_t>(std::min(255, body.g + 30)),
         static_cast<std::uint8_t>(std::min(255, body.b + 30))});
    ColorRGB dark{static_cast<std::uint8_t>(std::max(0, body.r - 55)),
                  static_cast<std::uint8_t>(std::max(0, body.g - 55)),
                  static_cast<std::uint8_t>(std::max(0, body.b - 55))};
    canvas.draw_rect(cap, dark);
    canvas.draw_line(cap.x + 3, cy - 4, cap.x + cap.w - 4, cy - 4, dark);
    canvas.draw_line(cap.x + 3, cy + 4, cap.x + cap.w - 4, cy + 4, dark);
    canvas.draw_line(cap.x + 1, cy, cap.x + cap.w - 2, cy, {18, 20, 24});
  }

  void tick_and_render() {
    const auto now = std::chrono::steady_clock::now();
    if (pending_enc_release_idx >= 0 && now >= pending_enc_release_at) {
      const auto& pe = encoders[pending_enc_release_idx];
      surf->send_button(pe.board_id, pe.push_code, false);
      pending_enc_release_idx = -1;
    }

    const x32::SurfaceSnapshot ss = surf->snapshot();
    const std::uint64_t fc = vnc->frame_count();
    if (fc != last_vnc_frame) {
      const x32::VncSnapshot vs = vnc->snapshot(false);
      if (vs.width == 800 && vs.height == 480 && vs.rgba.size() >= 800u * 480u * 4u) {
        last_vnc_frame = vs.frame_count;
        const auto* src = reinterpret_cast<const std::uint32_t*>(vs.rgba.data());
        for (std::size_t i = 0; i < 800u * 480u; ++i) {
          const std::uint32_t px = src[i];
          vnc_bgra[i] = ((px & 0xFFu) << 16) | (px & 0xFF00u) |
                        ((px >> 16) & 0xFFu) | 0xFF000000u;
        }
      }
    }

    if (now - last_status_at >= std::chrono::milliseconds(250)) {
      const x32::VncSnapshot vs_meta = vnc->snapshot(true);
      char buf[240];
      std::snprintf(
          buf, sizeof(buf),
          "BEHRINGER X32   |   VNC:%s (%dx%d #%llu)   |   UART2:%s (F=%llu D=%llu L=%llu R=%llu M=%llu tx=%llu)",
          vs_meta.connected ? "OK" : "WAIT", vs_meta.width, vs_meta.height,
          static_cast<unsigned long long>(vs_meta.frame_count),
          ss.connected ? "OK" : "WAIT",
          static_cast<unsigned long long>(ss.rx_F),
          static_cast<unsigned long long>(ss.rx_D),
          static_cast<unsigned long long>(ss.rx_L),
          static_cast<unsigned long long>(ss.rx_R),
          static_cast<unsigned long long>(ss.rx_M),
          static_cast<unsigned long long>(ss.tx_frames));
      status_text = buf;
      last_status_at = now;
    }

    for (auto& b : buttons) {
      if (b.strip_idx >= 0) {
        if (b.strip_kind == 1) b.lit = ss.sel_led[b.strip_idx];
        else if (b.strip_kind == 2) b.lit = ss.solo_led[b.strip_idx];
        else if (b.strip_kind == 3) b.lit = ss.mute_led[b.strip_idx];
      } else if (b.board_id < 16 && b.code < 128) {
        b.lit = ss.led_map[b.board_id][b.code];
      }
    }

    for (int s = 0; s < 25; ++s) {
      if (active_fader == s) {
        fader_seen[s] = ss.fader_seq[s];
      } else if (ss.fader_seq[s] != fader_seen[s]) {
        fader_seen[s] = ss.fader_seq[s];
        if (now >= fader_hold_until[s]) faders[s].adc12 = ss.fader[s];
      }
    }

    int send_bank_base = 1;
    if (ss.led_map[1][0x11]) send_bank_base = 5;
    else if (ss.led_map[1][0x12]) send_bank_base = 9;
    else if (ss.led_map[1][0x13]) send_bank_base = 13;
    if (send_bank_base != last_send_bank_base) {
      last_send_bank_base = send_bank_base;
      for (auto& e : encoders) {
        if (e.board_id == 1 && e.enc_subcmd >= 0x07u && e.enc_subcmd <= 0x0Au) {
          e.label = "SEND " + std::to_string(send_bank_base + (e.enc_subcmd - 0x07));
        }
      }
    }

    canvas.fill_rect({0, 0, kWinW, kWinH}, {24, 26, 31});
    canvas.fill_rect({0, 0, kWinW, 21}, {17, 19, 23});
    canvas.draw_line(0, 21, kWinW, 21, {46, 50, 60});
    canvas.draw_text(status_text, 12, 10, {182, 190, 204}, 2, false, true);
    canvas.draw_text(
        "Drag/Wheel: Encoders | Click: Push ENC1-6 | Dbl-Click Fader: 0 dB | Shift-Drag: Fine",
        kWinW - 440, 10, {128, 136, 150}, 1, false, true);

    for (const auto& sec : sections) {
      canvas.fill_rect(sec.rect, {34, 37, 44});
      canvas.fill_rect({sec.rect.x + 1, sec.rect.y + 1, sec.rect.w - 2, 18}, {44, 48, 58});
      canvas.draw_rect(sec.rect, {62, 68, 80});
      canvas.draw_text(sec.title, sec.rect.x + 8, sec.rect.y + 10,
                       {192, 200, 214}, 2, false, true);
    }

    draw_meter_bar(ch_in_meter_rect, ss.ch_in_meter, 8, false);
    canvas.draw_text("IN", ch_in_meter_rect.x + ch_in_meter_rect.w / 2,
                     ch_in_meter_rect.y + ch_in_meter_rect.h + 8, {155, 162, 175}, 0);
    draw_meter_bar(ch_gr_meter_rect, ss.ch_gr_meter, 8, true);
    canvas.draw_text("GR", ch_gr_meter_rect.x + ch_gr_meter_rect.w / 2,
                     ch_gr_meter_rect.y + ch_gr_meter_rect.h + 8, {155, 162, 175}, 0);

    for (int i = 0; i < 6; ++i) {
      const bool on = ss.led_map[1][eq_mode_leds[i].code];
      const int ly = 64 + i * 22;
      canvas.fill_circle(232, ly, 4,
                         on ? ColorRGB{245, 165, 35} : ColorRGB{44, 48, 56});
      canvas.draw_circle(232, ly, 4, {90, 96, 108});
      canvas.draw_text(eq_mode_leds[i].lbl, 242, ly,
                       on ? ColorRGB{245, 195, 95} : ColorRGB{148, 156, 170},
                       0, false, true);
    }

    {
      const bool usb_on = ss.led_map[1][0x21];
      canvas.fill_circle(570, 86, 5,
                         usb_on ? ColorRGB{55, 210, 95} : ColorRGB{44, 48, 56});
      canvas.draw_circle(570, 86, 5, {90, 96, 108});
    }

    canvas.fill_rect({vnc_rect.x - 4, vnc_rect.y - 4, vnc_rect.w + 8, vnc_rect.h + 8},
                     {10, 12, 15});
    canvas.draw_rect({vnc_rect.x - 4, vnc_rect.y - 4, vnc_rect.w + 8, vnc_rect.h + 8},
                     {66, 72, 84});
    SetDIBitsToDevice(canvas.dc(), vnc_rect.x, vnc_rect.y, 800, 480, 0, 0, 0,
                      480, vnc_bgra.data(), &vnc_bmi, DIB_RGB_COLORS);

    for (std::size_t i = 0; i < encoders.size(); ++i) {
      const auto& e = encoders[i];
      std::uint16_t ring = 0;
      if (e.board_id < 2 && e.enc_subcmd < 32) {
        ring = ss.enc_ring[e.board_id][e.enc_subcmd];
      }
      const bool hov = point_in_rect(mouse_x, mouse_y, e.rect);
      const bool pushed = (static_cast<int>(i) == active_enc && !enc_moved) ||
                          (static_cast<int>(i) == pending_enc_release_idx);
      draw_encoder(e, ring, hov, pushed);
    }

    for (int i = 0; i < 4; ++i) {
      draw_scribble(assign_scrib_rects[i], ss.assign_scribble[i],
                    "A" + std::to_string(i + 1));
    }

    for (int s = 0; s < 25; ++s) {
      canvas.fill_rect(strip_rects[s], {34, 37, 44});
      canvas.draw_rect(strip_rects[s], {56, 62, 72});
      const bool comp_on = (ss.strip_meter[s] & 0x80u) != 0;
      const bool gate_on = (ss.strip_meter[s] & 0x40u) != 0;
      canvas.fill_circle(comp_led_pts[s].x, comp_led_pts[s].y, 3,
                         comp_on ? ColorRGB{245, 105, 45} : ColorRGB{44, 48, 56});
      canvas.fill_circle(gate_led_pts[s].x, gate_led_pts[s].y, 3,
                         gate_on ? ColorRGB{245, 195, 45} : ColorRGB{44, 48, 56});
      draw_scribble(scribble_rects[s], ss.scribble[s],
                    (s == 24 ? "Main" : ("Ch" + std::to_string(s + 1))));
      draw_meter_bar(strip_meter_rects[s], ss.strip_meter[s] & 0x3Fu, 6, false);
      draw_fader(faders[s], s == 24, point_in_rect(mouse_x, mouse_y, faders[s].rect),
                 active_fader == s);
    }

    for (const auto& b : buttons) {
      draw_button(b, point_in_rect(mouse_x, mouse_y, b.rect));
    }

    draw_meter_bar(main_l_rect, ss.main_l_bits, 24, false);
    draw_meter_bar(main_r_rect, ss.main_r_bits, 24, false);
    draw_meter_bar(solo_bar_rect, ss.solo_bits, 24, false);
    canvas.draw_text("L", main_l_rect.x + main_l_rect.w / 2, 258, {188, 195, 208}, 0);
    canvas.draw_text("R", main_r_rect.x + main_r_rect.w / 2, 258, {188, 195, 208}, 0);
    canvas.draw_text("SOLO", solo_bar_rect.x + solo_bar_rect.w / 2, 258, {245, 200, 65}, 0);
    canvas.draw_text("CLIP", 1604, 272, {235, 80, 80}, 0);
    canvas.draw_text("0 dB", 1604, 342, {235, 195, 70}, 0);
    canvas.draw_text("-18", 1604, 422, {155, 162, 175}, 0);
    canvas.draw_text("-60", 1604, 520, {155, 162, 175}, 0);
  }

  void get_fit_rect(int cw, int ch, RECT& out) const {
    const double sx = static_cast<double>(cw) / kWinW;
    const double sy = static_cast<double>(ch) / kWinH;
    const double s = std::min(sx, sy);
    const int dw = std::max(1, static_cast<int>(std::round(kWinW * s)));
    const int dh = std::max(1, static_cast<int>(std::round(kWinH * s)));
    out.left = (cw - dw) / 2;
    out.top = (ch - dh) / 2;
    out.right = out.left + dw;
    out.bottom = out.top + dh;
  }

  void to_logical(LPARAM lp, int& mx, int& my) const {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
    const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
    RECT fit{};
    get_fit_rect(cw, ch, fit);
    const int fw = std::max(1, static_cast<int>(fit.right - fit.left));
    const int fh = std::max(1, static_cast<int>(fit.bottom - fit.top));
    mx = ((GET_X_LPARAM(lp) - fit.left) * kWinW) / fw;
    my = ((GET_Y_LPARAM(lp) - fit.top) * kWinH) / fh;
  }

  void release_all_active() {
    if (vnc_mouse_down) {
      vnc_mouse_down = false;
      vnc_btn_mask = 0;
      vnc->send_pointer_event(0, 0, 0);
    }
    if (active_btn >= 0) {
      buttons[active_btn].pressed = false;
      surf->send_button(buttons[active_btn].board_id,
                        buttons[active_btn].code, false);
      active_btn = -1;
    }
    if (active_fader >= 0) {
      surf->send_fader_touch(faders[active_fader].strip_idx, false);
      active_fader = -1;
    }
    active_enc = -1;
  }

  static std::uint32_t vk_to_x11_keysym(WPARAM vk) {
    switch (vk) {
      case VK_RETURN: return 0xFF0D;
      case VK_ESCAPE: return 0xFF1B;
      case VK_BACK: return 0xFF08;
      case VK_TAB: return 0xFF09;
      case VK_LEFT: return 0xFF51;
      case VK_UP: return 0xFF52;
      case VK_RIGHT: return 0xFF53;
      case VK_DOWN: return 0xFF54;
      default: {
        UINT ch = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_CHAR);
        if (ch >= 0x20 && ch <= 0x7E) return ch;
        return 0;
      }
    }
  }
};

PanelApp* g_app = nullptr;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  PanelApp* app = g_app;
  if (!app) return DefWindowProcA(hwnd, msg, wp, lp);

  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_TIMER:
      if (wp == 1) {
        app->tick_and_render();
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT rc{};
      GetClientRect(hwnd, &rc);
      const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
      const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
      if (cw == kWinW && ch == kWinH) {
        BitBlt(hdc, 0, 0, kWinW, kWinH, app->canvas.dc(), 0, 0, SRCCOPY);
      } else {
        RECT fit{};
        app->get_fit_rect(cw, ch, fit);
        HBRUSH bg = CreateSolidBrush(RGB(17, 19, 23));
        RECT full{0, 0, cw, ch};
        FillRect(hdc, &full, bg);
        DeleteObject(bg);
        SetStretchBltMode(hdc, HALFTONE);
        StretchBlt(hdc, fit.left, fit.top, fit.right - fit.left,
                   fit.bottom - fit.top, app->canvas.dc(), 0, 0, kWinW, kWinH,
                   SRCCOPY);
      }
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_KILLFOCUS:
      app->release_all_active();
      return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
      SetCapture(hwnd);
      int mx = 0, my = 0;
      app->to_logical(lp, mx, my);
      app->mouse_x = mx;
      app->mouse_y = my;
      const bool right_btn = (msg == WM_RBUTTONDOWN);
      const bool dbl_click = (msg == WM_LBUTTONDBLCLK);

      if (point_in_rect(mx, my, app->vnc_rect)) {
        app->vnc_mouse_down = true;
        app->vnc_btn_mask |= right_btn ? 4u : 1u;
        app->vnc->send_pointer_event(
            app->vnc_btn_mask, static_cast<std::uint16_t>(mx - app->vnc_rect.x),
            static_cast<std::uint16_t>(my - app->vnc_rect.y));
        return 0;
      }

      for (std::size_t i = 0; i < app->buttons.size(); ++i) {
        if (point_in_rect(mx, my, app->buttons[i].rect)) {
          app->active_btn = static_cast<int>(i);
          app->buttons[i].pressed = true;
          if (app->buttons[i].is_bank || app->buttons[i].strip_kind == 1) {
            for (auto& tp : app->fader_hold_until) {
              tp = std::chrono::steady_clock::time_point{};
            }
          }
          app->surf->send_button(app->buttons[i].board_id, app->buttons[i].code, true);
          return 0;
        }
      }

      for (std::size_t i = 0; i < app->faders.size(); ++i) {
        if (point_in_rect(mx, my, app->faders[i].rect)) {
          if (dbl_click) {
            app->fader_grab_offset = 0;
            app->faders[i].adc12 = 3072;
            app->fader_hold_until[i] =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
            app->surf->send_fader_touch(app->faders[i].strip_idx, true);
            app->surf->send_fader(app->faders[i].strip_idx, app->faders[i].adc12);
            app->surf->send_fader_touch(app->faders[i].strip_idx, false);
            app->active_fader = -1;
          } else {
            app->active_fader = static_cast<int>(i);
            app->surf->send_fader_touch(app->faders[i].strip_idx, true);
            RectI cap = fader_cap_rect(app->faders[i]);
            if (point_in_rect(mx, my, cap)) {
              app->fader_grab_offset = my - (cap.y + cap.h / 2);
            } else {
              app->fader_grab_offset = 0;
              app->update_fader_from_y(app->active_fader, my, true);
            }
          }
          return 0;
        }
      }

      for (std::size_t i = 0; i < app->encoders.size(); ++i) {
        if (point_in_rect(mx, my, app->encoders[i].rect)) {
          app->active_enc = static_cast<int>(i);
          app->enc_last_pos = mx - my;
          app->enc_moved = false;
          if (right_btn) {
            std::int8_t d = (mx < app->encoders[i].cx) ? -1 : 1;
            app->encoders[i].angle += static_cast<float>(d) * 0.25f;
            app->surf->send_encoder(app->encoders[i].board_id,
                                    app->encoders[i].enc_subcmd, d);
            app->enc_moved = true;
          }
          return 0;
        }
      }
      return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
      int mx = 0, my = 0;
      app->to_logical(lp, mx, my);
      app->mouse_x = mx;
      app->mouse_y = my;
      if (app->vnc_mouse_down) {
        app->vnc_btn_mask &= static_cast<std::uint8_t>(
            ~((msg == WM_RBUTTONUP) ? 4u : 1u));
        if (app->vnc_btn_mask == 0) app->vnc_mouse_down = false;
        int vx = std::max(0, std::min(799, mx - app->vnc_rect.x));
        int vy = std::max(0, std::min(479, my - app->vnc_rect.y));
        app->vnc->send_pointer_event(app->vnc_btn_mask,
                                     static_cast<std::uint16_t>(vx),
                                     static_cast<std::uint16_t>(vy));
      }
      if (msg == WM_LBUTTONUP || app->vnc_btn_mask == 0) {
        ReleaseCapture();
      }
      if (app->active_btn >= 0) {
        app->buttons[app->active_btn].pressed = false;
        app->surf->send_button(app->buttons[app->active_btn].board_id,
                               app->buttons[app->active_btn].code, false);
        app->active_btn = -1;
      }
      if (app->active_fader >= 0) {
        app->update_fader_from_y(app->active_fader, my, true);
        app->surf->send_fader_touch(app->faders[app->active_fader].strip_idx, false);
        app->active_fader = -1;
      }
      if (app->active_enc >= 0) {
        if (!app->enc_moved && app->encoders[app->active_enc].push_code != 0) {
          if (app->pending_enc_release_idx >= 0) {
            const auto& prev = app->encoders[app->pending_enc_release_idx];
            app->surf->send_button(prev.board_id, prev.push_code, false);
          }
          const auto& e = app->encoders[app->active_enc];
          app->surf->send_button(e.board_id, e.push_code, true);
          app->pending_enc_release_idx = app->active_enc;
          app->pending_enc_release_at =
              std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
        }
        app->active_enc = -1;
      }
      return 0;
    }
    case WM_MOUSEMOVE: {
      int mx = 0, my = 0;
      app->to_logical(lp, mx, my);
      app->mouse_x = mx;
      app->mouse_y = my;
      if (app->vnc_mouse_down) {
        int vx = std::max(0, std::min(799, mx - app->vnc_rect.x));
        int vy = std::max(0, std::min(479, my - app->vnc_rect.y));
        app->vnc->send_pointer_event(app->vnc_btn_mask,
                                     static_cast<std::uint16_t>(vx),
                                     static_cast<std::uint16_t>(vy));
      } else if (app->active_fader >= 0) {
        app->update_fader_from_y(app->active_fader, my, false);
      } else if (app->active_enc >= 0) {
        const int cur_pos = mx - my;
        const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 12 : 5;
        const int diff = cur_pos - app->enc_last_pos;
        const int steps = diff / step;
        if (steps != 0) {
          const int clamped = std::max(-8, std::min(8, steps));
          const auto d = static_cast<std::int8_t>(clamped);
          app->encoders[app->active_enc].angle += static_cast<float>(d) * 0.25f;
          app->surf->send_encoder(app->encoders[app->active_enc].board_id,
                                  app->encoders[app->active_enc].enc_subcmd, d);
          app->enc_last_pos += steps * step;
          app->enc_moved = true;
        }
      }
      return 0;
    }
    case WM_MOUSEWHEEL: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(hwnd, &pt);
      int mx = 0, my = 0;
      app->to_logical(MAKELPARAM(pt.x, pt.y), mx, my);
      app->mouse_x = mx;
      app->mouse_y = my;
      app->wheel_accum += GET_WHEEL_DELTA_WPARAM(wp);
      int delta = app->wheel_accum / WHEEL_DELTA;
      app->wheel_accum -= delta * WHEEL_DELTA;
      if (delta != 0) {
        bool handled = false;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        for (auto& e : app->encoders) {
          if (point_in_rect(mx, my, e.rect)) {
            const int d = std::max(-4, std::min(4, delta * (shift ? 1 : 2)));
            e.angle += static_cast<float>(d) * 0.25f;
            app->surf->send_encoder(e.board_id, e.enc_subcmd,
                                    static_cast<std::int8_t>(d));
            handled = true;
            break;
          }
        }
        if (!handled) {
          for (std::size_t i = 0; i < app->faders.size(); ++i) {
            if (point_in_rect(mx, my, app->faders[i].rect)) {
              const int step = shift ? 32 : 128;
              int next = static_cast<int>(app->faders[i].adc12) + delta * step;
              app->faders[i].adc12 = static_cast<std::uint16_t>(
                  std::max(0, std::min(4095, next)));
              app->fader_hold_until[i] =
                  std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
              app->surf->send_fader_touch(app->faders[i].strip_idx, true);
              app->surf->send_fader(app->faders[i].strip_idx, app->faders[i].adc12);
              app->surf->send_fader_touch(app->faders[i].strip_idx, false);
              break;
            }
          }
        }
      }
      return 0;
    }
    case WM_CHAR: {
      if (wp >= 0x20 && wp <= 0x7E) {
        const std::uint32_t ch = static_cast<std::uint32_t>(wp);
        app->vnc->send_key_event(true, ch);
        app->vnc->send_key_event(false, ch);
      }
      return 0;
    }
    case WM_KEYDOWN:
    case WM_KEYUP: {
      const bool ctrl_or_alt =
          (GetKeyState(VK_CONTROL) & 0x8000) != 0 ||
          (GetKeyState(VK_MENU) & 0x8000) != 0;
      const bool is_printable_vk =
          !ctrl_or_alt &&
          ((wp >= '0' && wp <= '9') || (wp >= 'A' && wp <= 'Z') ||
           wp == VK_SPACE || (wp >= VK_NUMPAD0 && wp <= VK_NUMPAD9) ||
           wp == VK_MULTIPLY || wp == VK_ADD || wp == VK_SUBTRACT ||
           wp == VK_DECIMAL || wp == VK_DIVIDE ||
           (wp >= VK_OEM_1 && wp <= VK_OEM_3) ||
           (wp >= VK_OEM_4 && wp <= VK_OEM_8) || wp == VK_OEM_102);
      // Printable ASCII is delivered via WM_CHAR with proper shift/layout.
      if (!is_printable_vk) {
        std::uint32_t sym = PanelApp::vk_to_x11_keysym(wp);
        if (sym != 0) {
          app->vnc->send_key_event(msg == WM_KEYDOWN, sym);
        }
      }
      return 0;
    }
    case WM_DESTROY:
      KillTimer(hwnd, 1);
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcA(hwnd, msg, wp, lp);
  }
}

}  // namespace

int main(int argc, char** argv) {
  CliOptions opts;
  if (!parse_args(argc, argv, opts)) return 2;
  if (opts.self_test) return run_self_test(opts);

  PanelApp app;
  app.opts = opts;
  app.build_layout();
  app.surf = std::make_unique<x32::SurfaceClient>(opts.surface_sock);
  app.vnc = std::make_unique<x32::VncClient>(opts.vnc_host, opts.vnc_port);

  HINSTANCE hinst = GetModuleHandleA(nullptr);
  WNDCLASSA wc{};
  wc.style = CS_DBLCLKS | CS_OWNDC;
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = hinst;
  wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
  wc.lpszClassName = "X32Win32PanelWnd";
  RegisterClassA(&wc);

  RECT wr{0, 0, kWinW, kWinH};
  AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
  const int scr_w = GetSystemMetrics(SM_CXSCREEN);
  const int scr_h = GetSystemMetrics(SM_CYSCREEN);
  int init_w = wr.right - wr.left;
  int init_h = wr.bottom - wr.top;
  if (scr_w > 0 && init_w > scr_w - 40) init_w = scr_w - 40;
  if (scr_h > 0 && init_h > scr_h - 60) init_h = scr_h - 60;

  g_app = &app;
  app.hwnd = CreateWindowExA(
      0, wc.lpszClassName, opts.title.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE,
      CW_USEDEFAULT, CW_USEDEFAULT, init_w, init_h, nullptr, nullptr, hinst, nullptr);
  if (!app.hwnd) {
    std::fprintf(stderr, "CreateWindowExA failed\n");
    return 1;
  }

  app.canvas.init(app.hwnd);
  app.surf->start();
  app.vnc->start();
  SetTimer(app.hwnd, 1, 16, nullptr);

  MSG msg{};
  while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageA(&msg);
  }

  app.vnc->stop();
  app.surf->stop();
  g_app = nullptr;
  return 0;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN &&
      AttachConsole(ATTACH_PARENT_PROCESS)) {
    std::freopen("CONOUT$", "w", stdout);
    std::freopen("CONOUT$", "w", stderr);
  }
  return main(__argc, __argv);
}
