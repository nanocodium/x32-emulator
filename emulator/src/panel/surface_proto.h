#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace x32 {

// Encode a 0xFE-framed UART2 surface protocol packet matching dcpapp.elf.
std::vector<std::uint8_t> encode_uart2_frame(
    std::uint8_t board_id, std::uint8_t cmd, std::uint8_t subcmd,
    const std::uint8_t* payload = nullptr, std::size_t len = 0);

struct Uart2Frame {
  std::uint8_t board_id = 0;
  std::uint8_t cmd = 0;
  std::uint8_t subcmd = 0;
  std::vector<std::uint8_t> payload;
};

// Streaming parser for ARM -> Surface 0xFE-framed UART2 packets.
class Uart2FrameParser {
 public:
  std::vector<Uart2Frame> feed(const std::uint8_t* data, std::size_t len);

 private:
  bool in_frame_ = false;
  bool esc_ = false;
  std::uint8_t last_board_id_ = 0xFFu;
  std::vector<std::uint8_t> buf_;
};

struct ScribbleStrip {
  std::uint8_t color = 7;  // X32 color index (0..7; >=8 inverted)
  std::string top_text;    // e.g. "Ch01"
  std::string sub_text;    // secondary label if present
  std::string name_text;   // user scribble name e.g. "KICK"
};

struct SurfaceSnapshot {
  static constexpr int kNumStrips = 25;  // 0..7 L, 8..15 M, 16..23 R, 24 Main
  std::uint16_t fader[kNumStrips]{};     // 0..4095
  std::uint32_t fader_seq[kNumStrips]{}; // bumped on every console 'F' update
  bool sel_led[kNumStrips]{};
  bool solo_led[kNumStrips]{};
  bool mute_led[kNumStrips]{};
  std::uint8_t strip_meter[kNumStrips]{};  // bits 0..5 bar, bit 6 gate, bit 7 comp
  ScribbleStrip scribble[kNumStrips]{};
  ScribbleStrip assign_scribble[4]{};    // Board 0 Assign scribble LCDs 0..3

  bool led_map[16][128]{};  // raw per-board LED states from 'L' frames
  std::uint16_t enc_ring[2][32]{};       // Board 0/1 encoder 13-LED rings ('R')

  // Board 1 Main / Channel / Solo meters ('M' subcmd=0, 14 bytes).
  std::uint8_t ch_in_meter = 0;
  std::uint8_t ch_gr_meter = 0;
  std::uint32_t main_l_bits = 0;
  std::uint32_t main_r_bits = 0;
  std::uint32_t solo_bits = 0;

  std::uint8_t brightness = 0x24;
  std::uint8_t contrast = 0x24;

  std::uint64_t rx_frames = 0;
  std::uint64_t rx_bytes = 0;
  std::uint64_t rx_F = 0;
  std::uint64_t rx_L = 0;
  std::uint64_t rx_M = 0;
  std::uint64_t rx_D = 0;
  std::uint64_t rx_C = 0;
  std::uint64_t rx_R = 0;
  std::uint64_t tx_frames = 0;
  bool connected = false;
};

// Strip <-> (board_id, slot) helpers for physical surface boards 4, 5, 8.
inline bool strip_to_board_slot(int strip, std::uint8_t& board_id, std::uint8_t& slot) {
  if (strip < 0 || strip >= SurfaceSnapshot::kNumStrips) return false;
  if (strip < 8) {
    board_id = 4;
    slot = static_cast<std::uint8_t>(strip);
  } else if (strip < 16) {
    board_id = 5;
    slot = static_cast<std::uint8_t>(strip - 8);
  } else {
    board_id = 8;
    slot = static_cast<std::uint8_t>(strip - 16);  // 0..7 ch, 8 Main LR
  }
  return true;
}

inline int board_slot_to_strip(std::uint8_t board_id, std::uint8_t slot) {
  if (board_id == 4 && slot < 8) return slot;
  if (board_id == 5 && slot < 8) return 8 + slot;
  if (board_id == 8 && slot < 9) return 16 + slot;
  return -1;
}

class SurfaceClient {
 public:
  explicit SurfaceClient(std::string sock_path);
  ~SurfaceClient();

  void start();
  void stop();

  SurfaceSnapshot snapshot() const;

  bool send_raw_frame(std::uint8_t board_id, std::uint8_t cmd,
                      std::uint8_t subcmd,
                      const std::uint8_t* payload = nullptr,
                      std::size_t len = 0);
  bool send_fader(int strip, std::uint16_t adc12);
  bool send_fader_touch(int strip, bool touched);
  bool send_button(std::uint8_t board_id, std::uint8_t code, bool pressed);
  bool send_strip_button(int strip, std::uint8_t row_base, bool pressed);
  bool send_encoder(std::uint8_t board_id, std::uint8_t subcmd, std::int8_t delta);

 private:
  void run_loop();
  void apply_frame_locked(const Uart2Frame& f);

  std::string sock_path_;
  std::atomic<bool> stop_{false};
  std::thread th_;

  mutable std::mutex fd_mu_;
  std::mutex tx_mu_;
  std::intptr_t fd_ = -1;

  mutable std::mutex state_mu_;
  SurfaceSnapshot state_;
};

}  // namespace x32
