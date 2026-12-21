#include "panel/surface_proto.h"
#include "panel/vnc_client.h"

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct CliOptions {
  std::string surface_sock;
  std::string vnc_host = "127.0.0.1";
  int vnc_port = 5932;
  bool self_test = false;
  double timeout_sec = 45.0;
  std::string title = "Behringer X32 — Virtual Console Surface";
};

bool parse_vnc_arg(const std::string& arg, std::string& host, int& port) {
  auto pos = arg.rfind(':');
  if (pos == std::string::npos) {
    char* end = nullptr;
    long p = std::strtol(arg.c_str(), &end, 10);
    if (end && *end == '\0' && p > 0 && p <= 65535) {
      port = (p < 100) ? static_cast<int>(5900 + p) : static_cast<int>(p);
      return true;
    }
    return false;
  }
  host = arg.substr(0, pos);
  if (host.empty()) host = "127.0.0.1";
  char* end = nullptr;
  long p = std::strtol(arg.substr(pos + 1).c_str(), &end, 10);
  if (!end || *end != '\0' || p < 0 || p > 65535) return false;
  port = (p < 100) ? static_cast<int>(5900 + p) : static_cast<int>(p);
  return true;
}

bool parse_args(int argc, char** argv, CliOptions& opts) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if ((a == "--surface" || a == "--sock") && i + 1 < argc) {
      opts.surface_sock = argv[++i];
    } else if (a == "--vnc" && i + 1 < argc) {
      if (!parse_vnc_arg(argv[++i], opts.vnc_host, opts.vnc_port)) {
        std::fprintf(stderr, "Invalid --vnc value\n");
        return false;
      }
    } else if (a == "--self-test") {
      opts.self_test = true;
    } else if (a == "--timeout" && i + 1 < argc) {
      opts.timeout_sec = std::strtod(argv[++i], nullptr);
    } else if (a == "--title" && i + 1 < argc) {
      opts.title = argv[++i];
    } else if (a == "-h" || a == "--help") {
      std::printf(
          "Usage: x32panel --surface <sock> [--vnc <host:port>] [--self-test] "
          "[--timeout <sec>] [--title <str>]\n");
      std::exit(0);
    }
  }
  if (opts.surface_sock.empty()) {
    if (const char* env = std::getenv("X32_SURFACE_SOCK")) {
      opts.surface_sock = env;
    }
  }
  if (opts.surface_sock.empty()) {
    opts.surface_sock = "/tmp/x32-console/surface.sock";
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
      start_tp +
      std::chrono::milliseconds(static_cast<int>(opts.timeout_sec * 1000.0));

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
                 "rx_M=%llu rx_D=%llu rx_C=%llu rx_R=%llu rx_frames=%llu connected=%d/%d)\n",
                 vs.width, vs.height,
                 static_cast<unsigned long long>(vs.frame_count),
                 vs.non_black_pixels,
                 static_cast<unsigned long long>(ss.rx_F),
                 static_cast<unsigned long long>(ss.rx_L),
                 static_cast<unsigned long long>(ss.rx_M),
                 static_cast<unsigned long long>(ss.rx_D),
                 static_cast<unsigned long long>(ss.rx_C),
                 static_cast<unsigned long long>(ss.rx_R),
                 static_cast<unsigned long long>(ss.rx_frames),
                 vs.connected ? 1 : 0, ss.connected ? 1 : 0);
    surf.stop();
    vnc.stop();
    return 1;
  }

  const bool ch1_mute_before = ss.mute_led[0];
  std::string ch1_scribble = ss.scribble[0].top_text + "/" + ss.scribble[0].name_text;

  // Send authentic physical surface actions: CH1 fader ~50%, CH1 Mute press+release, encoder 1 tick.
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

NSColor* scribble_bg_color(std::uint8_t color) {
  const std::uint8_t base = color & 0x07u;
  const bool inv = (color & 0x08u) != 0;
  if (inv) return [NSColor colorWithSRGBRed:0.10 green:0.11 blue:0.13 alpha:1.0];
  switch (base) {
    case 0: return [NSColor colorWithSRGBRed:0.12 green:0.12 blue:0.14 alpha:1.0];
    case 1: return [NSColor colorWithSRGBRed:0.86 green:0.20 blue:0.20 alpha:1.0];
    case 2: return [NSColor colorWithSRGBRed:0.22 green:0.78 blue:0.30 alpha:1.0];
    case 3: return [NSColor colorWithSRGBRed:0.94 green:0.82 blue:0.18 alpha:1.0];
    case 4: return [NSColor colorWithSRGBRed:0.22 green:0.52 blue:0.95 alpha:1.0];
    case 5: return [NSColor colorWithSRGBRed:0.85 green:0.30 blue:0.82 alpha:1.0];
    case 6: return [NSColor colorWithSRGBRed:0.20 green:0.82 blue:0.88 alpha:1.0];
    default: return [NSColor colorWithSRGBRed:0.88 green:0.90 blue:0.92 alpha:1.0];
  }
}

NSColor* scribble_fg_color(std::uint8_t color) {
  const std::uint8_t base = color & 0x07u;
  const bool inv = (color & 0x08u) != 0;
  if (inv) {
    switch (base) {
      case 1: return [NSColor colorWithSRGBRed:0.98 green:0.35 blue:0.35 alpha:1.0];
      case 2: return [NSColor colorWithSRGBRed:0.35 green:0.95 blue:0.45 alpha:1.0];
      case 3: return [NSColor colorWithSRGBRed:0.98 green:0.88 blue:0.28 alpha:1.0];
      case 4: return [NSColor colorWithSRGBRed:0.42 green:0.72 blue:1.00 alpha:1.0];
      case 5: return [NSColor colorWithSRGBRed:0.95 green:0.48 blue:0.92 alpha:1.0];
      case 6: return [NSColor colorWithSRGBRed:0.35 green:0.92 blue:0.96 alpha:1.0];
      default: return [NSColor whiteColor];
    }
  }
  return (base == 0 || base == 4) ? [NSColor whiteColor] : [NSColor blackColor];
}

}  // namespace

@interface X32VncScreenView : NSView
@property(nonatomic, assign) x32::VncClient* vncClient;
@end

@implementation X32VncScreenView {
  std::vector<std::uint8_t> _rgbaCopy;
  CGImageRef _cachedImg;
  std::uint64_t _cachedFrame;
}

- (void)dealloc {
  if (_cachedImg) {
    CGImageRelease(_cachedImg);
    _cachedImg = nullptr;
  }
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  [[NSColor blackColor] setFill];
  NSRectFill(b);

  if (!self.vncClient) return;
  const std::uint64_t curFrame = self.vncClient->frame_count();
  if (!_cachedImg || curFrame != _cachedFrame) {
    x32::VncSnapshot snap = self.vncClient->snapshot(false);
    if (snap.width > 0 && snap.height > 0 &&
        snap.rgba.size() >= static_cast<std::size_t>(snap.width) * snap.height * 4u) {
      _rgbaCopy = std::move(snap.rgba);
      CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
      CGContextRef ctx = CGBitmapContextCreate(
          _rgbaCopy.data(), static_cast<size_t>(snap.width),
          static_cast<size_t>(snap.height), 8, static_cast<size_t>(snap.width) * 4u, cs,
          static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipLast) |
              static_cast<CGBitmapInfo>(kCGBitmapByteOrder32Big));
      if (ctx) {
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        if (img) {
          if (_cachedImg) CGImageRelease(_cachedImg);
          _cachedImg = img;
          _cachedFrame = snap.frame_count;
        }
        CGContextRelease(ctx);
      }
      CGColorSpaceRelease(cs);
    } else if (!_cachedImg) {
      x32::VncSnapshot meta = snap;
      NSDictionary* attrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:13 weight:NSFontWeightMedium],
        NSForegroundColorAttributeName: [NSColor colorWithWhite:0.75 alpha:1.0]
      };
      NSString* msg = meta.connected ? @"Waiting for X32 LCD frame..." : @"Connecting to QEMU VNC...";
      [msg drawAtPoint:NSMakePoint(20, b.size.height / 2.0 - 8) withAttributes:attrs];
      return;
    }
  }

  if (_cachedImg) {
    CGContextRef drawCtx = [[NSGraphicsContext currentContext] CGContext];
    CGContextSetInterpolationQuality(drawCtx, kCGInterpolationLow);
    CGContextDrawImage(drawCtx, NSRectToCGRect(b), _cachedImg);
  }
}

- (BOOL)acceptsFirstResponder { return YES; }

- (void)sendMouse:(NSEvent*)event mask:(std::uint8_t)mask {
  if (!self.vncClient) return;
  NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
  NSRect b = [self bounds];
  if (b.size.width <= 0 || b.size.height <= 0) return;
  int vx = static_cast<int>(std::lround((pt.x / b.size.width) * 800.0));
  int vy = static_cast<int>(std::lround(((b.size.height - pt.y) / b.size.height) * 480.0));
  vx = std::max(0, std::min(799, vx));
  vy = std::max(0, std::min(479, vy));
  self.vncClient->send_pointer_event(mask, static_cast<std::uint16_t>(vx),
                                     static_cast<std::uint16_t>(vy));
}

- (void)mouseDown:(NSEvent*)event { [[self window] makeFirstResponder:self]; [self sendMouse:event mask:1]; }
- (void)mouseDragged:(NSEvent*)event { [self sendMouse:event mask:1]; }
- (void)mouseUp:(NSEvent*)event { [self sendMouse:event mask:0]; }
- (void)rightMouseDown:(NSEvent*)event { [[self window] makeFirstResponder:self]; [self sendMouse:event mask:4]; }
- (void)rightMouseDragged:(NSEvent*)event { [self sendMouse:event mask:4]; }
- (void)rightMouseUp:(NSEvent*)event { [self sendMouse:event mask:0]; }

- (void)keyDown:(NSEvent*)event {
  if (!self.vncClient) return;
  NSString* chars = [event characters];
  if ([chars length] > 0) {
    unichar ch = [chars characterAtIndex:0];
    std::uint32_t sym = 0;
    if (ch == '\r' || ch == '\n') sym = 0xFF0D;
    else if (ch == 0x7F || ch == NSBackspaceCharacter) sym = 0xFF08;
    else if (ch == '\t') sym = 0xFF09;
    else if (ch == 0x1B) sym = 0xFF1B;
    else if (ch == NSLeftArrowFunctionKey) sym = 0xFF51;
    else if (ch == NSUpArrowFunctionKey) sym = 0xFF52;
    else if (ch == NSRightArrowFunctionKey) sym = 0xFF53;
    else if (ch == NSDownArrowFunctionKey) sym = 0xFF54;
    else if (ch == NSDeleteFunctionKey) sym = 0xFFFF;
    else if (ch >= 0x20 && ch <= 0x7E) sym = static_cast<std::uint32_t>(ch);
    if (sym) {
      self.vncClient->send_key_event(true, sym);
      self.vncClient->send_key_event(false, sym);
    }
  }
}
@end

@interface X32LedButton : NSView
@property(nonatomic, assign) x32::SurfaceClient* surfClient;
@property(nonatomic, assign) std::uint8_t boardId;
@property(nonatomic, assign) std::uint8_t code;
@property(nonatomic, assign) bool lit;
@property(nonatomic, copy) NSString* label;
@property(nonatomic, strong) NSColor* activeColor;
@end

@implementation X32LedButton {
  bool _pressed;
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = NSInsetRect([self bounds], 1, 1);
  NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:b xRadius:4 yRadius:4];
  NSColor* offCol = [NSColor colorWithSRGBRed:0.20 green:0.21 blue:0.24 alpha:1.0];
  NSColor* onCol = self.activeColor ? self.activeColor : [NSColor systemOrangeColor];
  NSColor* fill = self.lit ? onCol : (_pressed ? [NSColor colorWithWhite:0.32 alpha:1.0] : offCol);
  [fill setFill];
  [path fill];
  [[NSColor colorWithWhite:0.38 alpha:1.0] setStroke];
  [path setLineWidth:1.0];
  [path stroke];

  NSMutableParagraphStyle* ps = [[NSMutableParagraphStyle alloc] init];
  ps.alignment = NSTextAlignmentCenter;
  NSDictionary* attrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:9.5 weight:NSFontWeightBold],
    NSForegroundColorAttributeName: self.lit ? [NSColor blackColor] : [NSColor colorWithWhite:0.88 alpha:1.0],
    NSParagraphStyleAttributeName: ps
  };
  NSRect tr = NSMakeRect(b.origin.x, b.origin.y + (b.size.height - 12.0) * 0.5,
                         b.size.width, 13.0);
  [self.label drawInRect:tr withAttributes:attrs];
}

- (void)mouseDown:(NSEvent*)event {
  (void)event;
  _pressed = true;
  if (self.surfClient) self.surfClient->send_button(self.boardId, self.code, true);
  [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  _pressed = false;
  if (self.surfClient) self.surfClient->send_button(self.boardId, self.code, false);
  [self setNeedsDisplay:YES];
}
@end

@interface X32EncoderControl : NSView
@property(nonatomic, assign) x32::SurfaceClient* surfClient;
@property(nonatomic, assign) std::uint8_t boardId;
@property(nonatomic, assign) std::uint8_t encSubcmd;
@property(nonatomic, assign) std::uint8_t pushCode;
@property(nonatomic, assign) std::uint16_t ringBits;
@property(nonatomic, assign) double angle;
@property(nonatomic, copy) NSString* label;
@end

@implementation X32EncoderControl {
  NSPoint _lastPt;
  double _accum;
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  CGFloat r = MIN(b.size.width, b.size.height - 14.0) * 0.40;
  NSPoint c = NSMakePoint(b.size.width * 0.5, 16.0 + r);
  // 13-LED encoder ring from UART2 'R' frames
  for (int i = 0; i < 13; ++i) {
    double a = (-2.356 + (4.712 * i) / 12.0);
    CGFloat lx = c.x + (r + 4.5) * std::sin(a);
    CGFloat ly = c.y + (r + 4.5) * std::cos(a);
    bool on = ((self.ringBits >> i) & 1u) != 0;
    NSColor* lc = on ? [NSColor colorWithSRGBRed:1.0 green:0.72 blue:0.15 alpha:1.0]
                     : [NSColor colorWithWhite:0.20 alpha:1.0];
    [lc setFill];
    [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(lx - 1.6, ly - 1.6, 3.2, 3.2)] fill];
  }
  NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:
      NSMakeRect(c.x - r, c.y - r, r * 2.0, r * 2.0)];
  [[NSColor colorWithSRGBRed:0.22 green:0.24 blue:0.28 alpha:1.0] setFill];
  [ring fill];
  [[NSColor colorWithSRGBRed:0.95 green:0.65 blue:0.15 alpha:0.9] setStroke];
  [ring setLineWidth:1.5];
  [ring stroke];

  NSBezierPath* tick = [NSBezierPath bezierPath];
  [tick moveToPoint:c];
  [tick lineToPoint:NSMakePoint(c.x + (r - 3.0) * std::sin(self.angle),
                                c.y + (r - 3.0) * std::cos(self.angle))];
  [[NSColor whiteColor] setStroke];
  [tick setLineWidth:2.0];
  [tick stroke];

  NSMutableParagraphStyle* ps = [[NSMutableParagraphStyle alloc] init];
  ps.alignment = NSTextAlignmentCenter;
  NSDictionary* attrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:9.0 weight:NSFontWeightMedium],
    NSForegroundColorAttributeName: [NSColor colorWithWhite:0.78 alpha:1.0],
    NSParagraphStyleAttributeName: ps
  };
  [self.label drawInRect:NSMakeRect(0, 1, b.size.width, 12) withAttributes:attrs];
}

- (void)mouseDown:(NSEvent*)event {
  _lastPt = [self convertPoint:[event locationInWindow] fromView:nil];
  _accum = 0.0;
  if ([event clickCount] >= 2 && self.surfClient) {
    self.surfClient->send_button(self.boardId, self.pushCode, true);
    self.surfClient->send_button(self.boardId, self.pushCode, false);
  }
}

- (void)mouseDragged:(NSEvent*)event {
  NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
  double dy = (pt.y - _lastPt.y) + (pt.x - _lastPt.x);
  _lastPt = pt;
  _accum += dy / 6.0;
  int steps = static_cast<int>(_accum);
  if (steps != 0 && self.surfClient) {
    _accum -= steps;
    int clamped = std::max(-8, std::min(8, steps));
    self.surfClient->send_encoder(self.boardId, self.encSubcmd,
                                  static_cast<std::int8_t>(clamped));
    self.angle += clamped * 0.25;
    [self setNeedsDisplay:YES];
  }
}

- (void)scrollWheel:(NSEvent*)event {
  double d = [event scrollingDeltaY];
  if (std::fabs(d) < 0.1) return;
  int step = (d > 0) ? 1 : -1;
  if (self.surfClient) {
    self.surfClient->send_encoder(self.boardId, self.encSubcmd,
                                  static_cast<std::int8_t>(step));
  }
  self.angle += step * 0.25;
  [self setNeedsDisplay:YES];
}
@end

@interface X32FaderTrack : NSView
@property(nonatomic, assign) x32::SurfaceClient* surfClient;
@property(nonatomic, assign) int stripIndex;
@property(nonatomic, assign) std::uint16_t adcValue;  // 0..4095
@end

@implementation X32FaderTrack {
  bool _dragging;
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  CGFloat slotX = b.size.width * 0.5;
  NSRect slot = NSMakeRect(slotX - 2.0, 10.0, 4.0, b.size.height - 20.0);
  [[NSColor colorWithWhite:0.08 alpha:1.0] setFill];
  NSRectFill(slot);

  // dB scale tick marks
  [[NSColor colorWithWhite:0.40 alpha:1.0] setStroke];
  for (int i = 0; i <= 4; ++i) {
    CGFloat y = 12.0 + (b.size.height - 24.0) * (i / 4.0);
    [NSBezierPath strokeLineFromPoint:NSMakePoint(slotX - 10, y)
                              toPoint:NSMakePoint(slotX - 4, y)];
    [NSBezierPath strokeLineFromPoint:NSMakePoint(slotX + 4, y)
                              toPoint:NSMakePoint(slotX + 10, y)];
  }

  CGFloat norm = std::min(1.0, std::max(0.0, self.adcValue / 4095.0));
  CGFloat knobY = 12.0 + norm * (b.size.height - 24.0);
  NSRect knob = NSMakeRect(slotX - 13.0, knobY - 9.0, 26.0, 18.0);
  NSBezierPath* kp = [NSBezierPath bezierPathWithRoundedRect:knob xRadius:2 yRadius:2];
  NSColor* kcol = (self.stripIndex == 24)
                      ? [NSColor colorWithSRGBRed:0.86 green:0.22 blue:0.20 alpha:1.0]
                      : [NSColor colorWithWhite:0.78 alpha:1.0];
  [kcol setFill];
  [kp fill];
  [[NSColor blackColor] setStroke];
  [NSBezierPath strokeLineFromPoint:NSMakePoint(knob.origin.x + 2, knobY)
                            toPoint:NSMakePoint(knob.origin.x + knob.size.width - 2, knobY)];
}

- (void)updateFromEvent:(NSEvent*)event {
  NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
  NSRect b = [self bounds];
  CGFloat norm = (pt.y - 12.0) / std::max<CGFloat>(1.0, b.size.height - 24.0);
  norm = std::min<CGFloat>(1.0, std::max<CGFloat>(0.0, norm));
  self.adcValue = static_cast<std::uint16_t>(std::lround(norm * 4095.0));
  if (self.surfClient) {
    self.surfClient->send_fader(self.stripIndex, self.adcValue);
  }
  [self setNeedsDisplay:YES];
}

- (BOOL)isDragging { return _dragging; }

- (void)mouseDown:(NSEvent*)event {
  if ([event clickCount] == 2) {
    self.adcValue = 3072; // 0 dB unity
    if (self.surfClient) {
      self.surfClient->send_fader_touch(self.stripIndex, true);
      self.surfClient->send_fader(self.stripIndex, self.adcValue);
      self.surfClient->send_fader_touch(self.stripIndex, false);
    }
    [self setNeedsDisplay:YES];
    return;
  }
  _dragging = true;
  if (self.surfClient) self.surfClient->send_fader_touch(self.stripIndex, true);
  [self updateFromEvent:event];
}

- (void)mouseDragged:(NSEvent*)event {
  if (_dragging) [self updateFromEvent:event];
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  if (_dragging && self.surfClient) {
    self.surfClient->send_fader_touch(self.stripIndex, false);
  }
  _dragging = false;
}

- (void)scrollWheel:(NSEvent*)event {
  CGFloat dy = [event scrollingDeltaY];
  if (dy == 0) return;
  int step = ([event modifierFlags] & NSEventModifierFlagShift) ? 32 : 128;
  int next = static_cast<int>(self.adcValue) + (dy > 0 ? step : -step);
  self.adcValue = static_cast<std::uint16_t>(std::max(0, std::min(4095, next)));
  if (self.surfClient) {
    self.surfClient->send_fader_touch(self.stripIndex, true);
    self.surfClient->send_fader(self.stripIndex, self.adcValue);
    self.surfClient->send_fader_touch(self.stripIndex, false);
  }
  [self setNeedsDisplay:YES];
}
@end

@interface X32MeterBar : NSView
@property(nonatomic, assign) std::uint8_t meterBits;
@property(nonatomic, assign) std::uint32_t wideBits;
@property(nonatomic, assign) int numSegments;
@end

@implementation X32MeterBar
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  [[NSColor colorWithWhite:0.08 alpha:1.0] setFill];
  NSRectFill(b);
  int n = std::max(6, self.numSegments);
  const bool strip_mode = (n <= 8);
  const CGFloat top_pad = strip_mode ? 12.0 : 0.0;
  if (strip_mode) {
    // Gate (bit 6, amber) & Comp (bit 7, red) LEDs above strip bar
    const bool gate_on = (self.meterBits & 0x40u) != 0;
    const bool comp_on = (self.meterBits & 0x80u) != 0;
    [(comp_on ? [NSColor systemRedColor]
              : [NSColor colorWithSRGBRed:0.25 green:0.08 blue:0.08 alpha:1.0]) setFill];
    NSRectFill(NSMakeRect(1.0, b.size.height - 5.0, b.size.width - 2.0, 4.0));
    [(gate_on ? [NSColor systemOrangeColor]
              : [NSColor colorWithSRGBRed:0.24 green:0.18 blue:0.06 alpha:1.0]) setFill];
    NSRectFill(NSMakeRect(1.0, b.size.height - 10.5, b.size.width - 2.0, 4.0));
  }
  CGFloat segH = (b.size.height - 2.0 - top_pad) / n;
  std::uint32_t bits = (n > 8) ? self.wideBits : (self.meterBits & 0x3Fu);
  for (int i = 0; i < n; ++i) {
    bool lit = ((bits >> i) & 1u) != 0;
    NSRect sr = NSMakeRect(1.0, 1.0 + i * segH + 0.5, b.size.width - 2.0,
                           std::max<CGFloat>(1.5, segH - 1.2));
    NSColor* col;
    if (i == n - 1) {
      col = lit ? [NSColor systemRedColor] : [NSColor colorWithSRGBRed:0.25 green:0.08 blue:0.08 alpha:1.0];
    } else if (i >= (n * 2) / 3) {
      col = lit ? [NSColor systemYellowColor] : [NSColor colorWithSRGBRed:0.24 green:0.22 blue:0.06 alpha:1.0];
    } else {
      col = lit ? [NSColor systemGreenColor] : [NSColor colorWithSRGBRed:0.08 green:0.22 blue:0.10 alpha:1.0];
    }
    [col setFill];
    NSRectFill(sr);
  }
}
@end

@interface X32ScribbleView : NSView
@property(nonatomic, assign) std::uint8_t colorCode;
@property(nonatomic, copy) NSString* topText;
@property(nonatomic, copy) NSString* subText;
@property(nonatomic, copy) NSString* nameText;
@end

@implementation X32ScribbleView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = NSInsetRect([self bounds], 1, 1);
  NSBezierPath* p = [NSBezierPath bezierPathWithRoundedRect:b xRadius:3 yRadius:3];
  [scribble_bg_color(self.colorCode) setFill];
  [p fill];
  [[NSColor colorWithWhite:0.15 alpha:1.0] setStroke];
  [p stroke];

  NSColor* fg = scribble_fg_color(self.colorCode);
  NSMutableParagraphStyle* ps = [[NSMutableParagraphStyle alloc] init];
  ps.alignment = NSTextAlignmentCenter;
  NSDictionary* topA = @{
    NSFontAttributeName: [NSFont monospacedSystemFontOfSize:8.5 weight:NSFontWeightRegular],
    NSForegroundColorAttributeName: fg,
    NSParagraphStyleAttributeName: ps
  };
  NSDictionary* botA = @{
    NSFontAttributeName: [NSFont systemFontOfSize:10.0 weight:NSFontWeightBold],
    NSForegroundColorAttributeName: fg,
    NSParagraphStyleAttributeName: ps
  };
  NSString* topLine = (self.subText.length > 0)
      ? [NSString stringWithFormat:@"%@ %@", self.topText ?: @"", self.subText]
      : (self.topText ?: @"");
  [topLine drawInRect:NSMakeRect(b.origin.x + 1, b.origin.y + b.size.height - 13, b.size.width - 2, 12)
       withAttributes:topA];
  [(self.nameText ?: @"") drawInRect:NSMakeRect(b.origin.x + 1, b.origin.y + 3, b.size.width - 2, 13)
                     withAttributes:botA];
}
@end

@interface X32StripView : NSView
@property(nonatomic, strong) X32LedButton* selBtn;
@property(nonatomic, strong) X32ScribbleView* scribble;
@property(nonatomic, strong) X32LedButton* soloBtn;
@property(nonatomic, strong) X32LedButton* muteBtn;
@property(nonatomic, strong) X32MeterBar* meterBar;
@property(nonatomic, strong) X32FaderTrack* fader;
@end

@implementation X32StripView
@end

@interface X32PanelDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, assign) x32::SurfaceClient* surfClient;
@property(nonatomic, assign) x32::VncClient* vncClient;
@property(nonatomic, copy) NSString* windowTitle;
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) X32VncScreenView* vncView;
@property(nonatomic, strong) NSTextField* statusLabel;
@property(nonatomic, strong) NSMutableArray<X32StripView*>* strips;
@property(nonatomic, strong) NSMutableArray<X32LedButton*>* extraBtns;
@property(nonatomic, strong) NSMutableArray<X32EncoderControl*>* encoders;
@property(nonatomic, strong) X32MeterBar* mainLBar;
@property(nonatomic, strong) X32MeterBar* mainRBar;
@property(nonatomic, strong) X32MeterBar* soloBar;
@property(nonatomic, strong) NSTimer* timer;
@end

@implementation X32PanelDelegate {
  std::uint64_t _lastVncFrame;
  bool _hasDrawnVnc;
  int _statusTick;
}

- (X32LedButton*)makeBtn:(NSRect)frame
                   board:(std::uint8_t)board
                    code:(std::uint8_t)code
                   label:(NSString*)label
                   color:(NSColor*)color {
  X32LedButton* b = [[X32LedButton alloc] initWithFrame:frame];
  b.surfClient = self.surfClient;
  b.boardId = board;
  b.code = code;
  b.label = label;
  b.activeColor = color;
  return b;
}

- (void)applicationDidFinishLaunching:(NSNotification*)note {
  (void)note;
  const CGFloat winW = 1360.0;
  const CGFloat winH = 840.0;
  NSRect frame = NSMakeRect(60, 60, winW, winH);
  self.window = [[NSWindow alloc]
      initWithContentRect:frame
                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                  backing:NSBackingStoreBuffered
                    defer:NO];
  self.window.title = self.windowTitle;
  self.window.delegate = self;
  self.window.backgroundColor =
      [NSColor colorWithSRGBRed:0.13 green:0.14 blue:0.16 alpha:1.0];

  NSView* root = self.window.contentView;
  self.strips = [NSMutableArray arrayWithCapacity:25];
  self.extraBtns = [NSMutableArray array];
  self.encoders = [NSMutableArray array];

  // Top Status Bar
  self.statusLabel = [[NSTextField alloc] initWithFrame:NSMakeRect(16, winH - 26, winW - 32, 18)];
  self.statusLabel.editable = NO;
  self.statusLabel.bordered = NO;
  self.statusLabel.drawsBackground = NO;
  self.statusLabel.textColor = [NSColor colorWithWhite:0.80 alpha:1.0];
  self.statusLabel.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightMedium];
  self.statusLabel.stringValue = @"Connecting to X32 QEMU Surface & VNC...";
  [root addSubview:self.statusLabel];

  // Top-Center 800x480 Live LCD Screen
  const CGFloat vncW = 640.0;
  const CGFloat vncH = 384.0;
  const CGFloat vncX = (winW - vncW) * 0.5;
  const CGFloat vncY = winH - 36.0 - vncH;
  self.vncView = [[X32VncScreenView alloc] initWithFrame:NSMakeRect(vncX, vncY, vncW, vncH)];
  self.vncView.vncClient = self.vncClient;
  [root addSubview:self.vncView];

  // 6 Screen Encoders directly beneath LCD (board 1, subcmds 0x0d..0x12)
  const CGFloat encY = vncY - 58.0;
  for (int i = 0; i < 6; ++i) {
    CGFloat ex = vncX + 32.0 + i * 102.0;
    X32EncoderControl* enc =
        [[X32EncoderControl alloc] initWithFrame:NSMakeRect(ex, encY, 64, 54)];
    enc.surfClient = self.surfClient;
    enc.boardId = 1;
    enc.encSubcmd = static_cast<std::uint8_t>(0x0D + i);
    enc.pushCode = static_cast<std::uint8_t>(0x17 + i);
    enc.label = [NSString stringWithFormat:@"ENC %d", i + 1];
    [self.encoders addObject:enc];
    [root addSubview:enc];
  }

  // Right of LCD: Screen Nav Buttons (board 1) + Main L/R/Solo Meters
  struct NavDef { std::uint8_t code; const char* label; };
  const NavDef navs[] = {
      {0x22, "HOME"},    {0x23, "METERS"},   {0x24, "ROUTING"}, {0x25, "SETUP"},
      {0x26, "LIBRARY"}, {0x27, "EFFECTS"},  {0x28, "MUTE GRP"},{0x29, "UTILITY"},
      {0x1e, "LEFT"},    {0x1f, "RIGHT"},    {0x1d, "UP"},      {0x20, "DOWN"},
  };
  const CGFloat navX = vncX + vncW + 18.0;
  for (int i = 0; i < 12; ++i) {
    int col = i % 2;
    int row = i / 2;
    X32LedButton* b = [self makeBtn:NSMakeRect(navX + col * 86, winH - 72 - row * 34, 80, 28)
                              board:1
                               code:navs[i].code
                              label:[NSString stringWithUTF8String:navs[i].label]
                              color:[NSColor systemOrangeColor]];
    [self.extraBtns addObject:b];
    [root addSubview:b];
  }

  // Main L / R / Solo meters to the right of Nav buttons
  CGFloat mX = navX + 184.0;
  self.mainLBar = [[X32MeterBar alloc] initWithFrame:NSMakeRect(mX, encY + 10, 14, 380)];
  self.mainRBar = [[X32MeterBar alloc] initWithFrame:NSMakeRect(mX + 18, encY + 10, 14, 380)];
  self.soloBar = [[X32MeterBar alloc] initWithFrame:NSMakeRect(mX + 42, encY + 10, 14, 380)];
  self.mainLBar.numSegments = 24;
  self.mainRBar.numSegments = 24;
  self.soloBar.numSegments = 24;
  [root addSubview:self.mainLBar];
  [root addSubview:self.mainRBar];
  [root addSubview:self.soloBar];

  // Left of LCD: Left Bank Layer Switches (board 4) & Bus/DCA Layer Switches (board 8)
  const NavDef leftBanks[] = {
      {0x00, "DAW"}, {0x01, "CH 1-16"}, {0x02, "CH 17-32"},
      {0x03, "AUX/FX"}, {0x04, "BUS MSTR"},
  };
  for (int i = 0; i < 5; ++i) {
    X32LedButton* b = [self makeBtn:NSMakeRect(20, winH - 90 - i * 38, 108, 30)
                              board:4
                               code:leftBanks[i].code
                              label:[NSString stringWithUTF8String:leftBanks[i].label]
                              color:[NSColor systemGreenColor]];
    [self.extraBtns addObject:b];
    [root addSubview:b];
  }

  const NavDef rightBanks[] = {
      {0x00, "SENDS"}, {0x01, "DCA 1-8"}, {0x02, "BUS 1-8"},
      {0x03, "BUS 9-16"}, {0x04, "MTX / MC"},
  };
  for (int i = 0; i < 5; ++i) {
    NSColor* col = (i == 0) ? [NSColor systemOrangeColor] : [NSColor systemCyanColor];
    X32LedButton* b = [self makeBtn:NSMakeRect(140, winH - 90 - i * 38, 108, 30)
                              board:8
                               code:rightBanks[i].code
                              label:[NSString stringWithUTF8String:rightBanks[i].label]
                              color:col];
    [self.extraBtns addObject:b];
    [root addSubview:b];
  }

  // Bottom Row: 25 Motorized Channel Strips (0..7 L, 8..15 M, 16..23 R, 24 Main LR)
  const CGFloat stripW = 50.0;
  const CGFloat stripH = 340.0;
  const CGFloat baseY = 12.0;
  for (int s = 0; s < 25; ++s) {
    CGFloat gap = (s >= 8 ? 10.0 : 0.0) + (s >= 16 ? 10.0 : 0.0) + (s == 24 ? 14.0 : 0.0);
    CGFloat sx = 18.0 + s * (stripW + 1.5) + gap;
    std::uint8_t brd = 4, slot = static_cast<std::uint8_t>(s);
    x32::strip_to_board_slot(s, brd, slot);

    X32StripView* sv = [[X32StripView alloc] initWithFrame:NSMakeRect(sx, baseY, stripW, stripH)];
    sv.selBtn = [self makeBtn:NSMakeRect(5, stripH - 24, stripW - 10, 20)
                        board:brd
                         code:static_cast<std::uint8_t>(0x20 + slot)
                        label:(s == 24 ? @"MAIN" : @"SEL")
                        color:[NSColor systemYellowColor]];
    sv.scribble = [[X32ScribbleView alloc] initWithFrame:NSMakeRect(2, stripH - 64, stripW - 4, 34)];
    sv.scribble.topText = (s == 24) ? @"Main" : [NSString stringWithFormat:@"Ch%02d", s + 1];
    sv.soloBtn = [self makeBtn:NSMakeRect(5, stripH - 90, stripW - 10, 20)
                         board:brd
                          code:static_cast<std::uint8_t>(0x30 + slot)
                         label:@"SOLO"
                         color:[NSColor systemYellowColor]];
    sv.muteBtn = [self makeBtn:NSMakeRect(5, stripH - 114, stripW - 10, 20)
                         board:brd
                          code:static_cast<std::uint8_t>(0x40 + slot)
                         label:@"MUTE"
                         color:[NSColor systemRedColor]];
    sv.meterBar = [[X32MeterBar alloc] initWithFrame:NSMakeRect(3, 12, 8, stripH - 134)];
    sv.meterBar.numSegments = 6;
    sv.fader = [[X32FaderTrack alloc] initWithFrame:NSMakeRect(13, 6, stripW - 15, stripH - 124)];
    sv.fader.surfClient = self.surfClient;
    sv.fader.stripIndex = s;

    [sv addSubview:sv.selBtn];
    [sv addSubview:sv.scribble];
    [sv addSubview:sv.soloBtn];
    [sv addSubview:sv.muteBtn];
    [sv addSubview:sv.meterBar];
    [sv addSubview:sv.fader];
    [self.strips addObject:sv];
    [root addSubview:sv];
  }

  [self.window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];

  self.timer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 30.0)
                                                target:self
                                              selector:@selector(onTick:)
                                              userInfo:nil
                                               repeats:YES];
  [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSRunLoopCommonModes];
}

- (void)onTick:(NSTimer*)t {
  (void)t;
  const std::uint64_t fc = self.vncClient->frame_count();
  if (!_hasDrawnVnc || fc != _lastVncFrame) {
    _hasDrawnVnc = true;
    _lastVncFrame = fc;
    [self.vncView setNeedsDisplay:YES];
  }

  x32::SurfaceSnapshot ss = self.surfClient->snapshot();
  if (_statusTick == 0 || ++_statusTick >= 8) {
    _statusTick = 1;
    x32::VncSnapshot vs = self.vncClient->snapshot(true);
    self.statusLabel.stringValue = [NSString
        stringWithFormat:@"VNC: %s (%dx%d frames=%llu)   Surface UART2: %s   RX=%llu (F=%llu L=%llu M=%llu D=%llu)   TX=%llu",
                         vs.connected ? "ONLINE" : "CONNECTING", vs.width, vs.height,
                         static_cast<unsigned long long>(vs.frame_count),
                         ss.connected ? "ONLINE" : "CONNECTING",
                         static_cast<unsigned long long>(ss.rx_frames),
                         static_cast<unsigned long long>(ss.rx_F),
                         static_cast<unsigned long long>(ss.rx_L),
                         static_cast<unsigned long long>(ss.rx_M),
                         static_cast<unsigned long long>(ss.rx_D),
                         static_cast<unsigned long long>(ss.tx_frames)];
  }

  for (X32LedButton* b in self.extraBtns) {
    bool lit = (b.boardId < 16 && b.code < 128) ? ss.led_map[b.boardId][b.code] : false;
    if (b.lit != lit) {
      b.lit = lit;
      [b setNeedsDisplay:YES];
    }
  }
  for (X32EncoderControl* enc in self.encoders) {
    if (enc.boardId < 2 && enc.encSubcmd < 32) {
      std::uint16_t rb = ss.enc_ring[enc.boardId][enc.encSubcmd];
      if (enc.ringBits != rb) {
        enc.ringBits = rb;
        [enc setNeedsDisplay:YES];
      }
    }
  }

  if (self.mainLBar.wideBits != ss.main_l_bits) {
    self.mainLBar.wideBits = ss.main_l_bits;
    [self.mainLBar setNeedsDisplay:YES];
  }
  if (self.mainRBar.wideBits != ss.main_r_bits) {
    self.mainRBar.wideBits = ss.main_r_bits;
    [self.mainRBar setNeedsDisplay:YES];
  }
  if (self.soloBar.wideBits != ss.solo_bits) {
    self.soloBar.wideBits = ss.solo_bits;
    [self.soloBar setNeedsDisplay:YES];
  }

  for (int s = 0; s < 25 && s < static_cast<int>(self.strips.count); ++s) {
    X32StripView* sv = self.strips[static_cast<NSUInteger>(s)];
    if (sv.selBtn.lit != ss.sel_led[s]) {
      sv.selBtn.lit = ss.sel_led[s];
      [sv.selBtn setNeedsDisplay:YES];
    }
    if (sv.soloBtn.lit != ss.solo_led[s]) {
      sv.soloBtn.lit = ss.solo_led[s];
      [sv.soloBtn setNeedsDisplay:YES];
    }
    if (sv.muteBtn.lit != ss.mute_led[s]) {
      sv.muteBtn.lit = ss.mute_led[s];
      [sv.muteBtn setNeedsDisplay:YES];
    }
    if (sv.meterBar.meterBits != ss.strip_meter[s]) {
      sv.meterBar.meterBits = ss.strip_meter[s];
      [sv.meterBar setNeedsDisplay:YES];
    }
    if (![sv.fader isDragging] && sv.fader.adcValue != ss.fader[s]) {
      sv.fader.adcValue = ss.fader[s];
      [sv.fader setNeedsDisplay:YES];
    }
    NSString* top = [NSString stringWithUTF8String:ss.scribble[s].top_text.c_str()] ?: @"";
    NSString* sub = [NSString stringWithUTF8String:ss.scribble[s].sub_text.c_str()] ?: @"";
    NSString* name = [NSString stringWithUTF8String:ss.scribble[s].name_text.c_str()] ?: @"";
    if (sv.scribble.colorCode != ss.scribble[s].color ||
        ![(sv.scribble.topText ?: @"") isEqualToString:top] ||
        ![(sv.scribble.subText ?: @"") isEqualToString:sub] ||
        ![(sv.scribble.nameText ?: @"") isEqualToString:name]) {
      sv.scribble.colorCode = ss.scribble[s].color;
      sv.scribble.topText = top;
      sv.scribble.subText = sub;
      sv.scribble.nameText = name;
      [sv.scribble setNeedsDisplay:YES];
    }
  }
}

- (void)windowWillClose:(NSNotification*)note {
  (void)note;
  [self.timer invalidate];
  self.timer = nil;
  [NSApp terminate:nil];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app {
  (void)app;
  return YES;
}
@end

int main(int argc, char** argv) {
  CliOptions opts;
  if (!parse_args(argc, argv, opts)) return 2;

  if (opts.self_test) {
    return run_self_test(opts);
  }

  x32::SurfaceClient surf(opts.surface_sock);
  x32::VncClient vnc(opts.vnc_host, opts.vnc_port);
  surf.start();
  vnc.start();

  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    X32PanelDelegate* del = [[X32PanelDelegate alloc] init];
    del.surfClient = &surf;
    del.vncClient = &vnc;
    del.windowTitle = [NSString stringWithUTF8String:opts.title.c_str()];
    [NSApp setDelegate:del];
    [NSApp run];
  }

  surf.stop();
  vnc.stop();
  return 0;
}
