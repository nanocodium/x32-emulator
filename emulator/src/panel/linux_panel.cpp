#include "panel/surface_proto.h"
#include "panel/vnc_client.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

constexpr float kPi = 3.14159265358979323846f;

struct CliOptions {
  std::string surface_sock = "/tmp/x32-console/surface.sock";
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
          "Usage: x32panel [--surface SOCK] [--vnc HOST:PORT] [--self-test] "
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

SDL_Color scribble_color(std::uint8_t idx) {
  switch (idx & 7u) {
    case 0: return {22, 24, 28, 255};
    case 1: return {204, 48, 48, 255};
    case 2: return {44, 184, 78, 255};
    case 3: return {232, 200, 42, 255};
    case 4: return {52, 118, 232, 255};
    case 5: return {202, 58, 184, 255};
    case 6: return {42, 194, 214, 255};
    case 7: default: return {230, 235, 242, 255};
  }
}

struct SectionBox {
  SDL_Rect rect{};
  std::string title;
};

struct ButtonWidget {
  SDL_Rect rect{};
  std::uint8_t board_id = 0;
  std::uint8_t code = 0;
  std::string label;
  SDL_Color led_color{255, 165, 0, 255};
  bool lit = false;
  bool pressed = false;
  int strip_idx = -1;
  int strip_kind = 0;  // 1=SEL, 2=SOLO, 3=MUTE
  bool is_bank = false;
};

struct EncoderWidget {
  SDL_Rect rect{};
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
  SDL_Rect rect{};
  int strip_idx = 0;
  std::uint16_t adc12 = 0;
};

bool point_in_rect(int x, int y, const SDL_Rect& r) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

TTF_Font* open_best_font(int pt, bool bold = false) {
  const char* paths_reg[] = {
      "/usr/share/fonts/noto/NotoSans-Regular.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
  };
  const char* paths_bold[] = {
      "/usr/share/fonts/noto/NotoSans-Bold.ttf",
      "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
      "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
      "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
  };
  if (bold) {
    for (const char* p : paths_bold) {
      if (TTF_Font* f = TTF_OpenFont(p, pt)) return f;
    }
  }
  for (const char* p : paths_reg) {
    if (TTF_Font* f = TTF_OpenFont(p, pt)) return f;
  }
  // Fallback: query fontconfig via fc-match if standard paths are absent.
  const char* cmd = bold ? "fc-match -f '%{file}' 'sans:bold' 2>/dev/null"
                         : "fc-match -f '%{file}' 'sans' 2>/dev/null";
  if (FILE* fp = ::popen(cmd, "r")) {
    char buf[512]{};
    if (std::fgets(buf, sizeof(buf), fp)) {
      std::size_t n = std::strlen(buf);
      while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
      if (n > 0) {
        ::pclose(fp);
        if (TTF_Font* f = TTF_OpenFont(buf, pt)) return f;
        return nullptr;
      }
    }
    ::pclose(fp);
  }
  return nullptr;
}

class TextCache {
 public:
  explicit TextCache(SDL_Renderer* ren, TTF_Font* font)
      : ren_(ren), font_(font) {}
  ~TextCache() { clear(); }

  void clear() {
    for (auto& kv : cache_) {
      if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    cache_.clear();
  }

  void draw(const std::string& text, int cx, int cy, SDL_Color col,
            bool center_x = true, bool center_y = true) {
    if (!font_ || text.empty()) return;
    std::string key = text + "|" + std::to_string(col.r) + "," +
                      std::to_string(col.g) + "," + std::to_string(col.b);
    auto it = cache_.find(key);
    if (it == cache_.end()) {
      if (cache_.size() > 1536) clear();
      SDL_Surface* surf = TTF_RenderUTF8_Blended(font_, text.c_str(), col);
      if (!surf) return;
      SDL_Texture* tex = SDL_CreateTextureFromSurface(ren_, surf);
      Entry e{tex, surf->w, surf->h};
      SDL_FreeSurface(surf);
      if (!tex) return;
      it = cache_.emplace(std::move(key), e).first;
    }
    const Entry& e = it->second;
    SDL_Rect dst{
        center_x ? (cx - e.w / 2) : cx,
        center_y ? (cy - e.h / 2) : cy,
        e.w,
        e.h,
    };
    SDL_RenderCopy(ren_, e.tex, nullptr, &dst);
  }

 private:
  struct Entry {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
  };
  SDL_Renderer* ren_;
  TTF_Font* font_;
  std::unordered_map<std::string, Entry> cache_;
};

void draw_filled_circle(SDL_Renderer* ren, int cx, int cy, int r) {
  if (r <= 0) {
    SDL_RenderDrawPoint(ren, cx, cy);
    return;
  }
  constexpr int kMaxCachedR = 48;
  static struct CircleSpanCache {
    int dx[kMaxCachedR + 1][kMaxCachedR + 1]{};
    CircleSpanCache() {
      for (int cr = 1; cr <= kMaxCachedR; ++cr) {
        for (int ady = 0; ady <= cr; ++ady) {
          dx[cr][ady] = static_cast<int>(
              std::sqrt(static_cast<double>(cr * cr - ady * ady)));
        }
      }
    }
  } kCache;
  if (r <= kMaxCachedR) {
    for (int dy = -r; dy <= r; ++dy) {
      int dx = kCache.dx[r][dy < 0 ? -dy : dy];
      SDL_RenderDrawLine(ren, cx - dx, cy + dy, cx + dx, cy + dy);
    }
    return;
  }
  for (int dy = -r; dy <= r; ++dy) {
    int dx = static_cast<int>(std::sqrt(static_cast<double>(r * r - dy * dy)));
    SDL_RenderDrawLine(ren, cx - dx, cy + dy, cx + dx, cy + dy);
  }
}

void draw_circle_outline(SDL_Renderer* ren, int cx, int cy, int r) {
  if (r <= 0) {
    SDL_RenderDrawPoint(ren, cx, cy);
    return;
  }
  SDL_Point pts[512];
  int n = 0;
  int x = r;
  int y = 0;
  int err = 1 - r;
  while (x >= y) {
    if (n + 8 > static_cast<int>(sizeof(pts) / sizeof(pts[0]))) {
      SDL_RenderDrawPoints(ren, pts, n);
      n = 0;
    }
    pts[n++] = {cx + x, cy + y};
    pts[n++] = {cx + y, cy + x};
    pts[n++] = {cx - y, cy + x};
    pts[n++] = {cx - x, cy + y};
    pts[n++] = {cx - x, cy - y};
    pts[n++] = {cx - y, cy - x};
    pts[n++] = {cx + y, cy - x};
    pts[n++] = {cx + x, cy - y};
    ++y;
    if (err < 0) {
      err += 2 * y + 1;
    } else {
      --x;
      err += 2 * (y - x) + 1;
    }
  }
  if (n > 0) SDL_RenderDrawPoints(ren, pts, n);
}

void draw_meter_bar(SDL_Renderer* ren, const SDL_Rect& r, std::uint32_t bits,
                    int num_segs, bool top_down_gr = false) {
  SDL_SetRenderDrawColor(ren, 14, 16, 20, 255);
  SDL_RenderFillRect(ren, &r);
  SDL_SetRenderDrawColor(ren, 48, 52, 60, 255);
  SDL_RenderDrawRect(ren, &r);
  const int gap = 2;
  const int seg_h = std::max(2, (r.h - (num_segs + 1) * gap) / num_segs);
  for (int i = 0; i < num_segs; ++i) {
    const int sy = top_down_gr
                       ? (r.y + gap + i * (seg_h + gap))
                       : (r.y + r.h - gap - (i + 1) * seg_h - i * gap);
    SDL_Rect sr{r.x + 2, sy, std::max(2, r.w - 4), seg_h};
    const bool on = (bits & (1u << i)) != 0;
    if (!on) {
      SDL_SetRenderDrawColor(ren, 34, 38, 44, 255);
    } else if (top_down_gr) {
      SDL_SetRenderDrawColor(ren, (i >= num_segs - 2) ? 235 : 245,
                             (i >= num_segs - 2) ? 65 : 165, 38, 255);
    } else if (i >= num_segs - 2) {
      SDL_SetRenderDrawColor(ren, 238, 52, 52, 255);
    } else if (i >= num_segs - 5) {
      SDL_SetRenderDrawColor(ren, 244, 196, 40, 255);
    } else {
      SDL_SetRenderDrawColor(ren, 46, 214, 92, 255);
    }
    SDL_RenderFillRect(ren, &sr);
  }
}

void draw_scribble_box(SDL_Renderer* ren, const SDL_Rect& r,
                       const x32::ScribbleStrip& sc,
                       const std::string& fallback_top,
                       TextCache& txt_top, TextCache& txt_name) {
  SDL_Rect bezel{r.x - 1, r.y - 1, r.w + 2, r.h + 2};
  SDL_SetRenderDrawColor(ren, 10, 12, 15, 255);
  SDL_RenderFillRect(ren, &bezel);

  const bool inv = (sc.color & 8u) != 0;
  SDL_Color base_col = scribble_color(sc.color);
  SDL_Color bg = inv ? SDL_Color{16, 18, 22, 255} : base_col;
  SDL_Color fg = inv ? base_col : ((sc.color & 7u) == 0 ? SDL_Color{225, 230, 238, 255}
                                                        : SDL_Color{14, 16, 20, 255});

  SDL_SetRenderDrawColor(ren, bg.r, bg.g, bg.b, 255);
  SDL_RenderFillRect(ren, &r);
  SDL_SetRenderDrawColor(ren, inv ? base_col.r : 72, inv ? base_col.g : 78,
                         inv ? base_col.b : 88, 255);
  SDL_RenderDrawRect(ren, &r);

  std::string top = sc.top_text.empty() ? fallback_top : sc.top_text;
  if (!sc.sub_text.empty() && r.h >= 34) {
    top += ">" + sc.sub_text;
  }
  if (r.h >= 34) {
    txt_top.draw(top, r.x + r.w / 2, r.y + 9, fg);
    if (!sc.name_text.empty()) {
      txt_name.draw(sc.name_text, r.x + r.w / 2, r.y + r.h - 10, fg);
    } else if (!sc.sub_text.empty()) {
      txt_top.draw(sc.sub_text, r.x + r.w / 2, r.y + r.h - 10, fg);
    }
  } else {
    txt_top.draw(top, r.x + r.w / 2, r.y + r.h / 2, fg);
  }
}

void draw_encoder_widget(SDL_Renderer* ren, const EncoderWidget& e,
                         std::uint16_t ring_bits, bool hovered, bool pushed,
                         TextCache& txt_lbl) {
  // 13-LED amber ring arc (-135 deg to +135 deg)
  const int ring_r = e.radius + 6;
  const bool ring_en = (ring_bits & 0x1FFFu) != 0;
  for (int i = 0; i < 13; ++i) {
    const float t = static_cast<float>(i) / 12.0f;
    const float ang = (-135.0f + t * 270.0f) * (kPi / 180.0f);
    const int lx = e.cx + static_cast<int>(std::round(std::sin(ang) * ring_r));
    const int ly = e.cy - static_cast<int>(std::round(std::cos(ang) * ring_r));
    const bool on = ring_en && ((ring_bits & (1u << i)) != 0);
    if (on) {
      SDL_SetRenderDrawColor(ren, 255, 178, 42, 255);
      draw_filled_circle(ren, lx, ly, 2);
    } else {
      SDL_SetRenderDrawColor(ren, 48, 52, 60, 255);
      SDL_Rect dot{lx - 1, ly - 1, 2, 2};
      SDL_RenderFillRect(ren, &dot);
    }
  }

  // Outer shadow + metallic knob body
  SDL_SetRenderDrawColor(ren, 12, 14, 17, 255);
  draw_filled_circle(ren, e.cx + 1, e.cy + 2, e.radius);

  const int kr = pushed ? (e.radius - 1) : e.radius;
  SDL_SetRenderDrawColor(ren, hovered ? 66 : 54, hovered ? 72 : 59,
                         hovered ? 82 : 68, 255);
  draw_filled_circle(ren, e.cx, e.cy, kr);

  SDL_SetRenderDrawColor(ren, 34, 37, 44, 255);
  draw_filled_circle(ren, e.cx, e.cy, std::max(4, kr - 4));

  SDL_SetRenderDrawColor(ren, hovered ? 140 : 96, hovered ? 148 : 104,
                         hovered ? 162 : 118, 255);
  draw_circle_outline(ren, e.cx, e.cy, kr);

  // Indicator notch (follow live 13-LED hardware ring when available)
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
  SDL_SetRenderDrawColor(ren, 236, 240, 248, 255);
  SDL_RenderDrawLine(ren,
                     e.cx + static_cast<int>(ix * 4.0f),
                     e.cy + static_cast<int>(iy * 4.0f),
                     e.cx + static_cast<int>(ix * static_cast<float>(kr - 2)),
                     e.cy + static_cast<int>(iy * static_cast<float>(kr - 2)));

  txt_lbl.draw(e.label, e.cx, e.rect.y + e.rect.h - 6, {195, 202, 214, 255});
}

void draw_button_widget(SDL_Renderer* ren, const ButtonWidget& b, bool hovered,
                        TextCache& txt_lbl) {
  SDL_Rect r = b.rect;
  if (b.pressed) {
    r.x += 1;
    r.y += 1;
  }

  // Subtle drop shadow
  SDL_Rect sh{b.rect.x + 1, b.rect.y + 2, b.rect.w, b.rect.h};
  SDL_SetRenderDrawColor(ren, 12, 13, 16, 255);
  SDL_RenderFillRect(ren, &sh);

  SDL_Color bg{48, 52, 60, 255};
  SDL_Color fg{214, 220, 230, 255};
  SDL_Color rim{86, 92, 106, 255};

  if (b.pressed) {
    bg = {88, 94, 108, 255};
    fg = {255, 255, 255, 255};
    rim = {160, 168, 184, 255};
  } else if (b.lit) {
    bg = b.led_color;
    const int lum = (bg.r * 299 + bg.g * 587 + bg.b * 114) / 1000;
    fg = (lum > 135) ? SDL_Color{14, 16, 20, 255} : SDL_Color{250, 252, 255, 255};
    rim = {static_cast<Uint8>(std::min(255, bg.r + 40)),
           static_cast<Uint8>(std::min(255, bg.g + 40)),
           static_cast<Uint8>(std::min(255, bg.b + 40)), 255};
  } else if (hovered) {
    bg = {62, 67, 78, 255};
    rim = {128, 136, 152, 255};
  }

  SDL_SetRenderDrawColor(ren, bg.r, bg.g, bg.b, 255);
  SDL_RenderFillRect(ren, &r);

  // Top highlight bevel
  if (!b.pressed) {
    SDL_SetRenderDrawColor(ren,
                           static_cast<Uint8>(std::min(255, bg.r + 24)),
                           static_cast<Uint8>(std::min(255, bg.g + 24)),
                           static_cast<Uint8>(std::min(255, bg.b + 24)), 255);
    SDL_RenderDrawLine(ren, r.x + 1, r.y + 1, r.x + r.w - 2, r.y + 1);
  }
  SDL_SetRenderDrawColor(ren, rim.r, rim.g, rim.b, 255);
  SDL_RenderDrawRect(ren, &r);

  txt_lbl.draw(b.label, r.x + r.w / 2, r.y + r.h / 2, fg);
}

SDL_Rect fader_cap_rect(const FaderWidget& f) {
  const double norm = static_cast<double>(f.adc12) / 4095.0;
  const int top_y = f.rect.y + 14;
  const int bot_y = f.rect.y + f.rect.h - 14;
  const int cy = bot_y - static_cast<int>(std::round(norm * (bot_y - top_y)));
  return SDL_Rect{f.rect.x + 2, cy - 11, f.rect.w - 4, 22};
}

void draw_fader_widget(SDL_Renderer* ren, const FaderWidget& f, bool is_main,
                       bool hovered, bool active) {
  const int tx = f.rect.x + f.rect.w / 2;
  const int top_y = f.rect.y + 14;
  const int bot_y = f.rect.y + f.rect.h - 14;

  // Etched dB ticks along both sides (+10..0..-inf)
  constexpr double kTickNorms[] = {1.0, 0.875, 0.75, 0.625, 0.50, 0.375, 0.25, 0.125, 0.0};
  for (std::size_t ti = 0; ti < sizeof(kTickNorms) / sizeof(kTickNorms[0]); ++ti) {
    const int ty = bot_y - static_cast<int>(std::round(kTickNorms[ti] * (bot_y - top_y)));
    const bool is_unity = (ti == 2);  // 0.75 == 0 dB
    if (is_unity) {
      SDL_SetRenderDrawColor(ren, 235, 190, 65, 255);
      SDL_RenderDrawLine(ren, f.rect.x + 2, ty, tx - 5, ty);
      SDL_RenderDrawLine(ren, tx + 5, ty, f.rect.x + f.rect.w - 3, ty);
    } else {
      SDL_SetRenderDrawColor(ren, 92, 98, 112, 255);
      SDL_RenderDrawLine(ren, f.rect.x + 4, ty, tx - 6, ty);
      SDL_RenderDrawLine(ren, tx + 6, ty, f.rect.x + f.rect.w - 5, ty);
    }
  }

  // Recessed fader slot
  SDL_Rect slot_outer{tx - 3, f.rect.y + 8, 6, f.rect.h - 16};
  SDL_SetRenderDrawColor(ren, 12, 13, 16, 255);
  SDL_RenderFillRect(ren, &slot_outer);
  SDL_SetRenderDrawColor(ren, 52, 56, 66, 255);
  SDL_RenderDrawRect(ren, &slot_outer);

  // Contoured 3D fader cap
  const SDL_Rect cap = fader_cap_rect(f);
  const int cy = cap.y + cap.h / 2;
  SDL_Rect cap_sh{cap.x + 1, cap.y + 3, cap.w, cap.h};
  SDL_SetRenderDrawColor(ren, 10, 11, 14, 255);
  SDL_RenderFillRect(ren, &cap_sh);

  SDL_Color body = is_main ? SDL_Color{216, 168, 52, 255}
                           : SDL_Color{194, 200, 210, 255};
  if (active || hovered) {
    body.r = static_cast<Uint8>(std::min(255, body.r + 18));
    body.g = static_cast<Uint8>(std::min(255, body.g + 18));
    body.b = static_cast<Uint8>(std::min(255, body.b + 18));
  }
  SDL_SetRenderDrawColor(ren, body.r, body.g, body.b, 255);
  SDL_RenderFillRect(ren, &cap);

  // Top/bottom bevel shading + grip lines + center hairline
  SDL_SetRenderDrawColor(ren,
                         static_cast<Uint8>(std::min(255, body.r + 30)),
                         static_cast<Uint8>(std::min(255, body.g + 30)),
                         static_cast<Uint8>(std::min(255, body.b + 30)), 255);
  SDL_RenderDrawLine(ren, cap.x + 1, cap.y + 1, cap.x + cap.w - 2, cap.y + 1);
  SDL_SetRenderDrawColor(ren,
                         static_cast<Uint8>(std::max(0, body.r - 55)),
                         static_cast<Uint8>(std::max(0, body.g - 55)),
                         static_cast<Uint8>(std::max(0, body.b - 55)), 255);
  SDL_RenderDrawRect(ren, &cap);
  SDL_RenderDrawLine(ren, cap.x + 3, cy - 4, cap.x + cap.w - 4, cy - 4);
  SDL_RenderDrawLine(ren, cap.x + 3, cy + 4, cap.x + cap.w - 4, cy + 4);

  SDL_SetRenderDrawColor(ren, 18, 20, 24, 255);
  SDL_RenderDrawLine(ren, cap.x + 1, cy, cap.x + cap.w - 2, cy);
}

std::uint32_t sdl_key_to_x11_keysym(SDL_Keycode key) {
  switch (key) {
    case SDLK_RETURN: return 0xFF0D;
    case SDLK_ESCAPE: return 0xFF1B;
    case SDLK_BACKSPACE: return 0xFF08;
    case SDLK_TAB: return 0xFF09;
    case SDLK_LEFT: return 0xFF51;
    case SDLK_UP: return 0xFF52;
    case SDLK_RIGHT: return 0xFF53;
    case SDLK_DOWN: return 0xFF54;
    default:
      if (key >= 0x20 && key <= 0x7E) return static_cast<std::uint32_t>(key);
      return 0;
  }
}

}  // namespace

int main(int argc, char** argv) {
  CliOptions opts;
  if (!parse_args(argc, argv, opts)) return 2;

  if (opts.self_test) {
    return run_self_test(opts);
  }

  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  if (TTF_Init() != 0) {
    std::fprintf(stderr, "TTF_Init failed: %s\n", TTF_GetError());
    SDL_Quit();
    return 1;
  }

  constexpr int kWinW = 1740;
  constexpr int kWinH = 940;
  SDL_Window* win = SDL_CreateWindow(
      opts.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
      kWinW, kWinH, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
  if (!win) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    TTF_Quit();
    SDL_Quit();
    return 1;
  }
  SDL_Renderer* ren = SDL_CreateRenderer(
      win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  bool has_vsync = false;
  if (ren) {
    SDL_RendererInfo ri{};
    if (SDL_GetRendererInfo(ren, &ri) == 0 && (ri.flags & SDL_RENDERER_PRESENTVSYNC)) {
      has_vsync = true;
    }
  } else {
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
  }
  SDL_RenderSetLogicalSize(ren, kWinW, kWinH);

  TTF_Font* font_xxs = open_best_font(8, false);
  TTF_Font* font_xs = open_best_font(10, false);
  TTF_Font* font_xs_bold = open_best_font(10, true);
  TTF_Font* font_sm = open_best_font(11, true);
  TextCache txt_xxs(ren, font_xxs ? font_xxs : font_xs);
  TextCache txt_xs(ren, font_xs);
  TextCache txt_bold(ren, font_xs_bold ? font_xs_bold : font_xs);
  TextCache txt_sm(ren, font_sm ? font_sm : font_xs);

  SDL_Texture* vnc_tex = SDL_CreateTexture(
      ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 800, 480);

  x32::SurfaceClient surf(opts.surface_sock);
  x32::VncClient vnc(opts.vnc_host, opts.vnc_port);
  surf.start();
  vnc.start();

  std::vector<SectionBox> sections;
  std::vector<EncoderWidget> encoders;
  std::vector<ButtonWidget> buttons;

  auto add_btn = [&](int x, int y, int w, int h, std::uint8_t brd,
                     std::uint8_t code, const std::string& lbl,
                     SDL_Color col = {245, 165, 35, 255}, bool is_bank = false) {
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

  // =========================================================================
  // TOP-LEFT: Channel Strip (chedit = board 1)
  // =========================================================================
  // CONFIG / PREAMP (x=12..204, y=26..240)
  sections.push_back({{12, 26, 192, 214}, "CONFIG / PREAMP"});
  add_enc(50, 78, 16, 1, 0x00, 0x00, "GAIN");
  add_enc(166, 78, 16, 1, 0x01, 0x00, "FREQ");
  const SDL_Rect ch_in_meter_rect{100, 52, 16, 76};
  add_btn(22, 146, 52, 24, 1, 0x01, "48V", {238, 64, 64, 255});
  add_btn(82, 146, 46, 24, 1, 0x02, "POL", {245, 195, 45, 255});
  add_btn(136, 146, 58, 24, 1, 0x03, "LO CUT", {245, 165, 35, 255});
  add_btn(136, 206, 58, 22, 1, 0x00, "VIEW", {224, 230, 240, 255});

  // GATE & DYNAMICS (x=12..204, y=248..562)
  sections.push_back({{12, 248, 192, 152}, "GATE"});
  add_enc(58, 304, 16, 1, 0x02, 0x00, "THRESH");
  add_btn(116, 286, 76, 26, 1, 0x06, "GATE", {245, 165, 35, 255});
  add_btn(116, 322, 76, 22, 1, 0x04, "VIEW", {224, 230, 240, 255});

  sections.push_back({{12, 408, 192, 154}, "DYNAMICS"});
  add_enc(58, 464, 16, 1, 0x03, 0x00, "THRESH");
  const SDL_Rect ch_gr_meter_rect{96, 434, 14, 96};
  add_btn(120, 448, 72, 26, 1, 0x07, "COMP", {245, 165, 35, 255});
  add_btn(120, 484, 72, 22, 1, 0x05, "VIEW", {224, 230, 240, 255});

  // EQUALIZER (x=212..398, y=26..562)
  sections.push_back({{212, 26, 186, 536}, "EQUALIZER"});
  // 6 Filter Mode LEDs (HCUT..LCUT = led_map[1][0x1C..0x17])
  struct EqModeLed { std::uint8_t code; const char* lbl; };
  const EqModeLed eq_mode_leds[6] = {
      {0x1C, "HCUT"}, {0x1B, "HSHV"}, {0x1A, "VEQ"},
      {0x19, "PEQ"},  {0x18, "LSHV"}, {0x17, "LCUT"},
  };
  add_btn(224, 206, 68, 24, 1, 0x08, "MODE", {245, 165, 35, 255});
  add_enc(340, 86, 16, 1, 0x04, 0x00, "Q");
  add_enc(340, 164, 16, 1, 0x05, 0x00, "FREQ");
  add_enc(340, 242, 16, 1, 0x06, 0x00, "GAIN");
  add_btn(224, 304, 162, 26, 1, 0x09, "EQUALIZER", {245, 165, 35, 255});
  add_btn(224, 354, 76, 32, 1, 0x0B, "HIGH", {245, 195, 45, 255});
  add_btn(310, 354, 76, 32, 1, 0x0C, "HI MID", {245, 195, 45, 255});
  add_btn(224, 398, 76, 32, 1, 0x0D, "LO MID", {245, 195, 45, 255});
  add_btn(310, 398, 76, 32, 1, 0x0E, "LOW", {245, 195, 45, 255});
  add_btn(310, 526, 76, 24, 1, 0x0A, "VIEW", {224, 230, 240, 255});

  // BUS SENDS (x=406..548, y=26..562)
  sections.push_back({{406, 26, 142, 536}, "BUS SENDS"});
  add_enc(442, 86, 15, 1, 0x07, 0x00, "SEND 1");
  add_enc(442, 196, 15, 1, 0x08, 0x00, "SEND 2");
  add_enc(442, 306, 15, 1, 0x09, 0x00, "SEND 3");
  add_enc(442, 416, 15, 1, 0x0A, 0x00, "SEND 4");
  add_btn(482, 74, 56, 28, 1, 0x10, "1-4", {245, 165, 35, 255});
  add_btn(482, 184, 56, 28, 1, 0x11, "5-8", {245, 165, 35, 255});
  add_btn(482, 294, 56, 28, 1, 0x12, "9-12", {245, 165, 35, 255});
  add_btn(482, 404, 56, 28, 1, 0x13, "13-16", {245, 165, 35, 255});
  add_btn(482, 526, 56, 24, 1, 0x0F, "VIEW", {224, 230, 240, 255});

  // USB RECORDER + MAIN BUS (x=556..658, y=26..562)
  sections.push_back({{556, 26, 102, 84}, "USB REC"});
  add_btn(584, 74, 62, 24, 1, 0x30, "VIEW", {224, 230, 240, 255});

  sections.push_back({{556, 118, 102, 444}, "MAIN BUS"});
  add_enc(607, 174, 16, 1, 0x0B, 0x00, "M/C LVL");
  add_btn(568, 224, 78, 28, 1, 0x15, "MONO BUS", {245, 165, 35, 255});
  add_enc(607, 304, 16, 1, 0x0C, 0x00, "PAN/BAL");
  add_btn(568, 356, 78, 28, 1, 0x16, "STEREO", {245, 165, 35, 255});
  add_btn(568, 526, 78, 24, 1, 0x14, "VIEW", {224, 230, 240, 255});

  // =========================================================================
  // TOP-CENTER: Native 1:1 800x480 VNC LCD + 6 Screen Encoders
  // =========================================================================
  const SDL_Rect vnc_rect{670, 30, 800, 480};
  for (int i = 0; i < 6; ++i) {
    add_enc(vnc_rect.x + 68 + i * 132, 536, 15, 1,
            static_cast<std::uint8_t>(0x0D + i),
            static_cast<std::uint8_t>(0x17 + i), "ENC " + std::to_string(i + 1));
  }

  // =========================================================================
  // TOP-RIGHT: Screen Nav + Main L/R/Solo Meters + Monitor / Talkback
  // =========================================================================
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
            navs[i].label, {245, 145, 30, 255});
  }

  sections.push_back({{1482, 236, 144, 326}, "MAIN / SOLO"});
  const SDL_Rect main_l_rect{1504, 266, 18, 264};
  const SDL_Rect main_r_rect{1528, 266, 18, 264};
  const SDL_Rect solo_bar_rect{1562, 266, 18, 264};

  sections.push_back({{1634, 26, 94, 258}, "MONITOR"});
  add_btn(1644, 62, 74, 28, 0, 0x01, "MONO", {245, 195, 45, 255});
  add_btn(1644, 102, 74, 28, 0, 0x02, "DIM", {238, 64, 64, 255});
  add_btn(1644, 248, 74, 24, 0, 0x00, "VIEW", {224, 230, 240, 255});

  sections.push_back({{1634, 294, 94, 268}, "TALKBACK"});
  add_btn(1644, 330, 74, 28, 0, 0x03, "TALK A", {245, 165, 35, 255});
  add_btn(1644, 370, 74, 28, 0, 0x04, "TALK B", {245, 165, 35, 255});
  add_btn(1644, 526, 74, 24, 0, 0x05, "VIEW", {224, 230, 240, 255});

  // =========================================================================
  // BOTTOM-LEFT & CENTER: Bank Rails + 25 Motorized Channel Strips
  // =========================================================================
  const NavDef left_banks[] = {
      {0x00, "DAW"}, {0x01, "CH 1-16"}, {0x02, "CH 17-32"},
      {0x03, "AUX/FX"}, {0x04, "BUS MSTR"},
  };
  for (int i = 0; i < 5; ++i) {
    add_btn(12, 588 + i * 64, 66, 46, 4, left_banks[i].code,
            left_banks[i].label, {55, 208, 98, 255}, true);
  }

  const NavDef right_banks[] = {
      {0x00, "SENDS"}, {0x01, "DCA 1-8"}, {0x02, "BUS 1-8"},
      {0x03, "BUS 9-16"}, {0x04, "MTX / MC"},
  };
  for (int i = 0; i < 5; ++i) {
    const SDL_Color col = (i == 0) ? SDL_Color{245, 92, 32, 255}
                                   : SDL_Color{55, 196, 232, 255};
    add_btn(880, 588 + i * 64, 66, 46, 8, right_banks[i].code,
            right_banks[i].label, col, true);
  }

  std::vector<FaderWidget> faders;
  std::vector<SDL_Rect> strip_rects;
  std::vector<SDL_Rect> scribble_rects;
  std::vector<SDL_Rect> strip_meter_rects;
  std::vector<SDL_Point> gate_led_pts;
  std::vector<SDL_Point> comp_led_pts;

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
    sel.led_color = {55, 208, 98, 255};
    sel.strip_idx = s;
    sel.strip_kind = 1;
    buttons.push_back(sel);

    // Strip mini gate/comp LEDs + meter
    comp_led_pts.push_back({sx + 7, strip_y + 30});
    gate_led_pts.push_back({sx + sw - 7, strip_y + 30});
    strip_meter_rects.push_back({sx + 3, strip_y + 132, 8, strip_h - 142});

    scribble_rects.push_back({sx + 2, strip_y + 38, sw - 4, 38});

    ButtonWidget solo;
    solo.rect = {sx + 4, strip_y + 80, sw - 8, 20};
    solo.board_id = brd;
    solo.code = static_cast<std::uint8_t>(0x30 + slot);
    solo.label = "SOLO";
    solo.led_color = {245, 200, 45, 255};
    solo.strip_idx = s;
    solo.strip_kind = 2;
    buttons.push_back(solo);

    ButtonWidget mute;
    mute.rect = {sx + 4, strip_y + 104, sw - 8, 20};
    mute.board_id = brd;
    mute.code = static_cast<std::uint8_t>(0x40 + slot);
    mute.label = "MUTE";
    mute.led_color = {238, 56, 56, 255};
    mute.strip_idx = s;
    mute.strip_kind = 3;
    buttons.push_back(mute);

    FaderWidget f;
    f.rect = {sx + 13, strip_y + 128, sw - 15, strip_h - 134};
    f.strip_idx = s;
    faders.push_back(f);
  }

  // =========================================================================
  // BOTTOM-RIGHT: SCENES (board 1), ASSIGN (board 0/1), MUTE GROUPS (board 0)
  // =========================================================================
  const int br_x = 1408;
  sections.push_back({{br_x, 572, 320, 62}, "SCENES"});
  add_btn(br_x + 8, 596, 54, 28, 1, 0x2B, "PREV", {224, 230, 240, 255});
  add_btn(br_x + 68, 596, 54, 28, 1, 0x2C, "NEXT", {224, 230, 240, 255});
  add_btn(br_x + 128, 596, 58, 28, 1, 0x2E, "UNDO", {245, 195, 45, 255});
  add_btn(br_x + 192, 596, 54, 28, 1, 0x2F, "GO", {55, 208, 98, 255});
  add_btn(br_x + 252, 596, 58, 28, 1, 0x2D, "VIEW", {224, 230, 240, 255});

  sections.push_back({{br_x, 640, 320, 222}, "ASSIGN"});
  std::vector<SDL_Rect> assign_scrib_rects;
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
            {245, 165, 35, 255});
  }
  add_btn(br_x + 10, 822, 62, 28, 0, 0x0E, "SET A", {238, 64, 64, 255});
  add_btn(br_x + 80, 822, 62, 28, 0, 0x0F, "SET B", {245, 165, 35, 255});
  add_btn(br_x + 150, 822, 62, 28, 0, 0x10, "SET C", {55, 196, 232, 255});
  add_btn(br_x + 244, 822, 66, 28, 1, 0x31, "VIEW", {224, 230, 240, 255});

  sections.push_back({{br_x, 868, 320, 62}, "MUTE GROUPS"});
  for (int i = 0; i < 6; ++i) {
    add_btn(br_x + 10 + i * 51, 892, 44, 28, 0,
            static_cast<std::uint8_t>(0x11 + i), "M" + std::to_string(i + 1),
            {238, 56, 56, 255});
  }
  // CLR SOLO directly above Main LR strip area (in top-right MAIN/SOLO box bottom)
  add_btn(1494, 534, 120, 22, 8, 0x05, "CLR SOLO", {245, 195, 45, 255});

  std::uint32_t fader_seen[25]{};
  int active_btn = -1;
  int active_fader = -1;
  int fader_grab_offset = 0;
  std::chrono::steady_clock::time_point fader_hold_until[25]{};
  auto last_fader_tx = std::chrono::steady_clock::now();

  int active_enc = -1;
  int enc_last_pos = 0;
  bool enc_moved = false;
  int pending_enc_release_idx = -1;
  std::chrono::steady_clock::time_point pending_enc_release_at{};

  int mouse_x = -1;
  int mouse_y = -1;
  bool vnc_mouse_down = false;
  std::uint8_t vnc_btn_mask = 0;
  std::uint64_t last_vnc_frame = 0;

  auto quantize_adc = [](int raw) -> std::uint16_t {
    int c = std::max(0, std::min(4092, raw));
    return static_cast<std::uint16_t>((c + 2) & ~3);
  };

  auto update_fader_from_y = [&](int idx, int my, bool force_tx) {
    FaderWidget& f = faders[idx];
    const int top = f.rect.y + 14;
    const int bot = f.rect.y + f.rect.h - 14;
    const bool fine = (SDL_GetModState() & KMOD_SHIFT) != 0;
    const int eff_y = my - fader_grab_offset;
    double norm = 1.0 - static_cast<double>(eff_y - top) / std::max(1, bot - top);
    norm = std::max(0.0, std::min(1.0, norm));
    std::uint16_t next_adc = quantize_adc(static_cast<int>(std::lround(norm * 4092.0)));
    if (fine && force_tx == false) {
      int delta = static_cast<int>(next_adc) - static_cast<int>(f.adc12);
      int step = delta / 3;
      if (step == 0 && std::abs(delta) >= 4) step = (delta > 0) ? 4 : -4;
      next_adc = quantize_adc(static_cast<int>(f.adc12) + step);
      f.adc12 = next_adc;
      SDL_Rect cap = fader_cap_rect(f);
      fader_grab_offset = my - (cap.y + cap.h / 2);
    } else {
      f.adc12 = next_adc;
    }
    const auto now = std::chrono::steady_clock::now();
    fader_hold_until[idx] = now + std::chrono::milliseconds(120);
    if (force_tx || now - last_fader_tx >= std::chrono::milliseconds(20)) {
      last_fader_tx = now;
      surf.send_fader(f.strip_idx, f.adc12);
    }
  };

  int last_send_bank_base = -1;
  SDL_Texture* status_tex = nullptr;
  int status_w = 0;
  int status_h = 0;
  std::string last_status_str;
  auto last_status_at = std::chrono::steady_clock::time_point{};
  bool last_vnc_conn = false;
  bool last_surf_conn = false;
  SDL_StartTextInput();
  bool running = true;
  while (running) {
    const auto now = std::chrono::steady_clock::now();
    if (pending_enc_release_idx >= 0 && now >= pending_enc_release_at) {
      const auto& pe = encoders[pending_enc_release_idx];
      surf.send_button(pe.board_id, pe.push_code, false);
      pending_enc_release_idx = -1;
    }

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) {
        running = false;
      } else if (ev.type == SDL_WINDOWEVENT &&
                 ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
        if (vnc_mouse_down) {
          vnc_mouse_down = false;
          vnc_btn_mask = 0;
          vnc.send_pointer_event(0, 0, 0);
        }
        if (active_btn >= 0) {
          buttons[active_btn].pressed = false;
          surf.send_button(buttons[active_btn].board_id,
                           buttons[active_btn].code, false);
          active_btn = -1;
        }
        if (active_fader >= 0) {
          surf.send_fader_touch(faders[active_fader].strip_idx, false);
          active_fader = -1;
        }
        active_enc = -1;
      } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
        const int mx = ev.button.x;
        const int my = ev.button.y;
        mouse_x = mx;
        mouse_y = my;
        if (point_in_rect(mx, my, vnc_rect)) {
          vnc_mouse_down = true;
          vnc_btn_mask |= (ev.button.button == SDL_BUTTON_RIGHT) ? 4u : 1u;
          vnc.send_pointer_event(vnc_btn_mask, static_cast<std::uint16_t>(mx - vnc_rect.x),
                                 static_cast<std::uint16_t>(my - vnc_rect.y));
        } else {
          bool hit = false;
          for (std::size_t i = 0; i < buttons.size(); ++i) {
            if (point_in_rect(mx, my, buttons[i].rect)) {
              active_btn = static_cast<int>(i);
              buttons[i].pressed = true;
              if (buttons[i].is_bank || buttons[i].strip_kind == 1) {
                for (auto& tp : fader_hold_until) {
                  tp = std::chrono::steady_clock::time_point{};
                }
              }
              surf.send_button(buttons[i].board_id, buttons[i].code, true);
              hit = true;
              break;
            }
          }
          if (!hit) {
            for (std::size_t i = 0; i < faders.size(); ++i) {
              if (point_in_rect(mx, my, faders[i].rect)) {
                if (ev.button.clicks >= 2) {
                  fader_grab_offset = 0;
                  faders[i].adc12 = 3072;  // 0 dB unity
                  fader_hold_until[i] = now + std::chrono::milliseconds(120);
                  surf.send_fader_touch(faders[i].strip_idx, true);
                  surf.send_fader(faders[i].strip_idx, faders[i].adc12);
                  surf.send_fader_touch(faders[i].strip_idx, false);
                  active_fader = -1;
                } else {
                  active_fader = static_cast<int>(i);
                  surf.send_fader_touch(faders[i].strip_idx, true);
                  SDL_Rect cap = fader_cap_rect(faders[i]);
                  if (point_in_rect(mx, my, cap)) {
                    fader_grab_offset = my - (cap.y + cap.h / 2);
                  } else {
                    fader_grab_offset = 0;
                    update_fader_from_y(active_fader, my, true);
                  }
                }
                hit = true;
                break;
              }
            }
          }
          if (!hit) {
            for (std::size_t i = 0; i < encoders.size(); ++i) {
              if (point_in_rect(mx, my, encoders[i].rect)) {
                active_enc = static_cast<int>(i);
                enc_last_pos = mx - my;
                enc_moved = false;
                if (ev.button.button == SDL_BUTTON_RIGHT) {
                  std::int8_t d = (mx < encoders[i].cx) ? -1 : 1;
                  encoders[i].angle += static_cast<float>(d) * 0.25f;
                  surf.send_encoder(encoders[i].board_id, encoders[i].enc_subcmd, d);
                  enc_moved = true;
                }
                break;
              }
            }
          }
        }
      } else if (ev.type == SDL_MOUSEBUTTONUP) {
        const int mx = ev.button.x;
        const int my = ev.button.y;
        mouse_x = mx;
        mouse_y = my;
        if (vnc_mouse_down) {
          vnc_btn_mask &= static_cast<std::uint8_t>(
              ~((ev.button.button == SDL_BUTTON_RIGHT) ? 4u : 1u));
          if (vnc_btn_mask == 0) vnc_mouse_down = false;
          int vx = std::max(0, std::min(799, mx - vnc_rect.x));
          int vy = std::max(0, std::min(479, my - vnc_rect.y));
          vnc.send_pointer_event(vnc_btn_mask, static_cast<std::uint16_t>(vx),
                                 static_cast<std::uint16_t>(vy));
        }
        if (active_btn >= 0) {
          buttons[active_btn].pressed = false;
          surf.send_button(buttons[active_btn].board_id,
                           buttons[active_btn].code, false);
          active_btn = -1;
        }
        if (active_fader >= 0) {
          update_fader_from_y(active_fader, my, true);
          surf.send_fader_touch(faders[active_fader].strip_idx, false);
          active_fader = -1;
        }
        if (active_enc >= 0) {
          if (!enc_moved && encoders[active_enc].push_code != 0) {
            if (pending_enc_release_idx >= 0) {
              const auto& prev = encoders[pending_enc_release_idx];
              surf.send_button(prev.board_id, prev.push_code, false);
            }
            const auto& e = encoders[active_enc];
            surf.send_button(e.board_id, e.push_code, true);
            pending_enc_release_idx = active_enc;
            pending_enc_release_at =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
          }
          active_enc = -1;
        }
      } else if (ev.type == SDL_MOUSEMOTION) {
        const int mx = ev.motion.x;
        const int my = ev.motion.y;
        mouse_x = mx;
        mouse_y = my;
        if (vnc_mouse_down) {
          int vx = std::max(0, std::min(799, mx - vnc_rect.x));
          int vy = std::max(0, std::min(479, my - vnc_rect.y));
          vnc.send_pointer_event(vnc_btn_mask, static_cast<std::uint16_t>(vx),
                                 static_cast<std::uint16_t>(vy));
        } else if (active_fader >= 0) {
          update_fader_from_y(active_fader, my, false);
        } else if (active_enc >= 0) {
          const int cur_pos = mx - my;
          const int step = (SDL_GetModState() & KMOD_SHIFT) ? 12 : 5;
          const int diff = cur_pos - enc_last_pos;
          const int steps = diff / step;
          if (steps != 0) {
            const int clamped = std::max(-8, std::min(8, steps));
            const std::int8_t d = static_cast<std::int8_t>(clamped);
            encoders[active_enc].angle += static_cast<float>(d) * 0.25f;
            surf.send_encoder(encoders[active_enc].board_id,
                              encoders[active_enc].enc_subcmd, d);
            enc_last_pos += steps * step;
            enc_moved = true;
          }
        }
      } else if (ev.type == SDL_MOUSEWHEEL) {
        int wx = 0, wy = 0;
        SDL_GetMouseState(&wx, &wy);
        float fx = 0.0f, fy = 0.0f;
        SDL_RenderWindowToLogical(ren, wx, wy, &fx, &fy);
        const int mx = static_cast<int>(fx);
        const int my = static_cast<int>(fy);
        mouse_x = mx;
        mouse_y = my;
        const int wheel_y = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -ev.wheel.y : ev.wheel.y;
        for (auto& e : encoders) {
          if (point_in_rect(mx, my, e.rect) && wheel_y != 0) {
            const int mult = (SDL_GetModState() & KMOD_SHIFT) ? 1 : 3;
            const std::int8_t d =
                static_cast<std::int8_t>((wheel_y > 0 ? 1 : -1) * mult);
            e.angle += static_cast<float>(d) * 0.25f;
            surf.send_encoder(e.board_id, e.enc_subcmd, d);
            break;
          }
        }
        for (std::size_t i = 0; i < faders.size(); ++i) {
          if (point_in_rect(mx, my, faders[i].rect) && wheel_y != 0) {
            const int step = (SDL_GetModState() & KMOD_SHIFT) ? 32 : 128;
            int next = static_cast<int>(faders[i].adc12) + wheel_y * step;
            faders[i].adc12 = quantize_adc(next);
            fader_hold_until[i] =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
            surf.send_fader_touch(faders[i].strip_idx, true);
            surf.send_fader(faders[i].strip_idx, faders[i].adc12);
            surf.send_fader_touch(faders[i].strip_idx, false);
            break;
          }
        }
      } else if (ev.type == SDL_TEXTINPUT) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(ev.text.text);
        while (*p) {
          std::uint32_t ch = *p++;
          if (ch >= 0x20u && ch <= 0x7Eu) {
            vnc.send_key_event(true, ch);
            vnc.send_key_event(false, ch);
          }
        }
      } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
        std::uint8_t nav_code = 0;
        switch (ev.key.keysym.sym) {
          case SDLK_UP: nav_code = 0x1Du; break;
          case SDLK_LEFT: nav_code = 0x1Eu; break;
          case SDLK_RIGHT: nav_code = 0x1Fu; break;
          case SDLK_DOWN: nav_code = 0x20u; break;
          default: break;
        }
        if (nav_code != 0) {
          if (!ev.key.repeat) {
            surf.send_button(1, nav_code, ev.type == SDL_KEYDOWN);
          }
        } else {
          const SDL_Keycode kc = ev.key.keysym.sym;
          const bool printable_ascii =
              (kc >= 0x20 && kc <= 0x7E) &&
              !(ev.key.keysym.mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI));
          // Printable ASCII is delivered via SDL_TEXTINPUT with proper shift/layout.
          if (!printable_ascii) {
            std::uint32_t sym = sdl_key_to_x11_keysym(kc);
            if (sym != 0) {
              vnc.send_key_event(ev.type == SDL_KEYDOWN, sym);
            }
          }
        }
      }
    }

    const x32::SurfaceSnapshot ss = surf.snapshot();
    const std::uint64_t cur_vnc_frame = vnc.frame_count();
    if (cur_vnc_frame != last_vnc_frame) {
      const x32::VncSnapshot vs = vnc.snapshot(false);
      if (vs.width == 800 && vs.height == 480 && vs.rgba.size() >= 800 * 480 * 4) {
        last_vnc_frame = vs.frame_count;
        SDL_UpdateTexture(vnc_tex, nullptr, vs.rgba.data(), 800 * 4);
      }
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
    const auto now_sync = std::chrono::steady_clock::now();
    // Absorb mid-drag console 'F' frames on the active fader so releasing the
    // fader never snaps back; apply console updates once hold-off expires.
    for (int s = 0; s < 25; ++s) {
      if (active_fader == s) {
        fader_seen[s] = ss.fader_seq[s];
      } else if (ss.fader_seq[s] != fader_seen[s]) {
        fader_seen[s] = ss.fader_seq[s];
        if (now_sync >= fader_hold_until[s]) {
          faders[s].adc12 = ss.fader[s];
        }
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

    // =========================================================================
    // RENDER CONSOLE SURFACE
    // =========================================================================
    SDL_SetRenderDrawColor(ren, 24, 26, 31, 255);
    SDL_RenderClear(ren);

    // Top telemetry header
    SDL_Rect hdr{0, 0, kWinW, 21};
    SDL_SetRenderDrawColor(ren, 17, 19, 23, 255);
    SDL_RenderFillRect(ren, &hdr);
    SDL_SetRenderDrawColor(ren, 46, 50, 60, 255);
    SDL_RenderDrawLine(ren, 0, 21, kWinW, 21);

    const auto now_hdr = std::chrono::steady_clock::now();
    if (!status_tex || ss.connected != last_surf_conn ||
        now_hdr - last_status_at >= std::chrono::milliseconds(250)) {
      const x32::VncSnapshot vs_meta = vnc.snapshot(true);
      char status[240];
      std::snprintf(
          status, sizeof(status),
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
      last_status_at = now_hdr;
      last_surf_conn = ss.connected;
      if (vs_meta.connected != last_vnc_conn || last_status_str != status || !status_tex) {
        last_vnc_conn = vs_meta.connected;
        last_status_str = status;
        if (font_xs_bold) {
          SDL_Surface* surf_st = TTF_RenderUTF8_Blended(
              font_xs_bold, status, SDL_Color{182, 190, 204, 255});
          if (surf_st) {
            SDL_Texture* next_tex = SDL_CreateTextureFromSurface(ren, surf_st);
            if (next_tex) {
              if (status_tex) SDL_DestroyTexture(status_tex);
              status_tex = next_tex;
              status_w = surf_st->w;
              status_h = surf_st->h;
            }
            SDL_FreeSurface(surf_st);
          }
        }
      }
    }
    if (status_tex) {
      SDL_Rect dst_st{12, 10 - status_h / 2, status_w, status_h};
      SDL_RenderCopy(ren, status_tex, nullptr, &dst_st);
    }
    txt_xs.draw("Drag/Wheel: Encoders | Click: Push ENC1-6 | Dbl-Click Fader: 0 dB | Shift-Drag: Fine",
                kWinW - 440, 10, {128, 136, 150, 255}, false, true);

    // Module section frames
    for (const auto& sec : sections) {
      SDL_SetRenderDrawColor(ren, 34, 37, 44, 255);
      SDL_RenderFillRect(ren, &sec.rect);
      SDL_Rect title_bar{sec.rect.x + 1, sec.rect.y + 1, sec.rect.w - 2, 18};
      SDL_SetRenderDrawColor(ren, 44, 48, 58, 255);
      SDL_RenderFillRect(ren, &title_bar);
      SDL_SetRenderDrawColor(ren, 62, 68, 80, 255);
      SDL_RenderDrawRect(ren, &sec.rect);
      txt_bold.draw(sec.title, sec.rect.x + 8, sec.rect.y + 10,
                    {192, 200, 214, 255}, false, true);
    }

    // Channel Input & Gain Reduction meters
    draw_meter_bar(ren, ch_in_meter_rect, ss.ch_in_meter, 8, false);
    txt_xxs.draw("IN", ch_in_meter_rect.x + ch_in_meter_rect.w / 2,
                 ch_in_meter_rect.y + ch_in_meter_rect.h + 8, {155, 162, 175, 255});
    draw_meter_bar(ren, ch_gr_meter_rect, ss.ch_gr_meter, 8, true);
    txt_xxs.draw("GR", ch_gr_meter_rect.x + ch_gr_meter_rect.w / 2,
                 ch_gr_meter_rect.y + ch_gr_meter_rect.h + 8, {155, 162, 175, 255});

    // EQ Filter Mode LEDs (HCUT..LCUT)
    for (int i = 0; i < 6; ++i) {
      const bool on = ss.led_map[1][eq_mode_leds[i].code];
      const int ly = 64 + i * 22;
      SDL_SetRenderDrawColor(ren, on ? 245 : 44, on ? 165 : 48, on ? 35 : 56, 255);
      draw_filled_circle(ren, 232, ly, 4);
      SDL_SetRenderDrawColor(ren, 90, 96, 108, 255);
      draw_circle_outline(ren, 232, ly, 4);
      txt_xxs.draw(eq_mode_leds[i].lbl, 242, ly,
                   on ? SDL_Color{245, 195, 95, 255} : SDL_Color{148, 156, 170, 255},
                   false, true);
    }

    // USB Access LED
    {
      const bool usb_on = ss.led_map[1][0x21];
      SDL_SetRenderDrawColor(ren, usb_on ? 55 : 44, usb_on ? 210 : 48,
                             usb_on ? 95 : 56, 255);
      draw_filled_circle(ren, 570, 86, 5);
      SDL_SetRenderDrawColor(ren, 90, 96, 108, 255);
      draw_circle_outline(ren, 570, 86, 5);
    }

    // VNC 800x480 TFT Bezel
    SDL_Rect lcd_bezel{vnc_rect.x - 4, vnc_rect.y - 4, vnc_rect.w + 8, vnc_rect.h + 8};
    SDL_SetRenderDrawColor(ren, 10, 12, 15, 255);
    SDL_RenderFillRect(ren, &lcd_bezel);
    SDL_SetRenderDrawColor(ren, 66, 72, 84, 255);
    SDL_RenderDrawRect(ren, &lcd_bezel);
    {
      // Reflect hardware UART2 'C' brightness (0x00..0x64) gently on the LCD.
      const int br = std::clamp<int>(ss.brightness, 0, 100);
      const Uint8 mod = static_cast<Uint8>(140 + (br * 115) / 100);
      SDL_SetTextureColorMod(vnc_tex, mod, mod, mod);
    }
    SDL_RenderCopy(ren, vnc_tex, nullptr, &vnc_rect);

    // Encoders with live 13-LED amber rings
    for (std::size_t i = 0; i < encoders.size(); ++i) {
      const auto& e = encoders[i];
      std::uint16_t ring = 0;
      if (e.board_id < 2 && e.enc_subcmd < 32) {
        ring = ss.enc_ring[e.board_id][e.enc_subcmd];
      }
      const bool hov = point_in_rect(mouse_x, mouse_y, e.rect);
      const bool pushed = (static_cast<int>(i) == active_enc && !enc_moved) ||
                          (static_cast<int>(i) == pending_enc_release_idx);
      draw_encoder_widget(ren, e, ring, hov, pushed, txt_xxs);
    }

    // 4 Live Assign Scribble LCDs
    for (int i = 0; i < 4; ++i) {
      draw_scribble_box(ren, assign_scrib_rects[i], ss.assign_scribble[i],
                        "A" + std::to_string(i + 1), txt_xxs, txt_xs);
    }

    // 25 Channel Strips
    for (int s = 0; s < 25; ++s) {
      SDL_SetRenderDrawColor(ren, 34, 37, 44, 255);
      SDL_RenderFillRect(ren, &strip_rects[s]);
      SDL_SetRenderDrawColor(ren, 56, 62, 72, 255);
      SDL_RenderDrawRect(ren, &strip_rects[s]);

      // Gate (amber) & Comp (red/orange) live dynamics LEDs
      const bool comp_on = (ss.strip_meter[s] & 0x80u) != 0;
      const bool gate_on = (ss.strip_meter[s] & 0x40u) != 0;
      SDL_SetRenderDrawColor(ren, comp_on ? 245 : 44, comp_on ? 105 : 48,
                             comp_on ? 45 : 56, 255);
      draw_filled_circle(ren, comp_led_pts[s].x, comp_led_pts[s].y, 3);
      SDL_SetRenderDrawColor(ren, gate_on ? 245 : 44, gate_on ? 195 : 48,
                             gate_on ? 45 : 56, 255);
      draw_filled_circle(ren, gate_led_pts[s].x, gate_led_pts[s].y, 3);

      draw_scribble_box(ren, scribble_rects[s], ss.scribble[s],
                        (s == 24 ? "Main" : ("Ch" + std::to_string(s + 1))),
                        txt_xxs, txt_bold);

      draw_meter_bar(ren, strip_meter_rects[s], ss.strip_meter[s] & 0x3Fu, 6, false);

      const bool hov = point_in_rect(mouse_x, mouse_y, faders[s].rect);
      draw_fader_widget(ren, faders[s], s == 24, hov, active_fader == s);
    }

    // All LED buttons
    for (const auto& b : buttons) {
      const bool hov = point_in_rect(mouse_x, mouse_y, b.rect);
      draw_button_widget(ren, b, hov, txt_xxs);
    }

    // Main L / R / Solo 24-segment meters
    draw_meter_bar(ren, main_l_rect, ss.main_l_bits, 24, false);
    draw_meter_bar(ren, main_r_rect, ss.main_r_bits, 24, false);
    draw_meter_bar(ren, solo_bar_rect, ss.solo_bits, 24, false);
    txt_xxs.draw("L", main_l_rect.x + main_l_rect.w / 2, 258, {188, 195, 208, 255});
    txt_xxs.draw("R", main_r_rect.x + main_r_rect.w / 2, 258, {188, 195, 208, 255});
    txt_xxs.draw("SOLO", solo_bar_rect.x + solo_bar_rect.w / 2, 258, {245, 200, 65, 255});
    txt_xxs.draw("CLIP", 1604, 272, {235, 80, 80, 255});
    txt_xxs.draw("0 dB", 1604, 342, {235, 195, 70, 255});
    txt_xxs.draw("-18", 1604, 422, {155, 162, 175, 255});
    txt_xxs.draw("-60", 1604, 520, {155, 162, 175, 255});

    SDL_RenderPresent(ren);
    if (!has_vsync) SDL_Delay(16);
  }

  vnc.stop();
  surf.stop();
  if (status_tex) SDL_DestroyTexture(status_tex);
  SDL_DestroyTexture(vnc_tex);
  txt_xxs.clear();
  txt_xs.clear();
  txt_bold.clear();
  txt_sm.clear();
  if (font_xxs) TTF_CloseFont(font_xxs);
  if (font_xs) TTF_CloseFont(font_xs);
  if (font_xs_bold) TTF_CloseFont(font_xs_bold);
  if (font_sm) TTF_CloseFont(font_sm);
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  TTF_Quit();
  SDL_Quit();
  return 0;
}
