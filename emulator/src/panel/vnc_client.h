#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace x32 {

struct VncSnapshot {
  int width = 0;
  int height = 0;
  std::uint64_t frame_count = 0;
  std::size_t non_black_pixels = 0;
  bool connected = false;
  std::vector<std::uint8_t> rgba;  // width * height * 4 (RGBA8888)
};

// Lightweight RFB 3.8 Raw TCP VNC client for QEMU's 800x480 TFT framebuffer.
class VncClient {
 public:
  VncClient(std::string host, int port);
  ~VncClient();

  void start();
  void stop();

  // Copy latest RGBA framebuffer and metadata. If skip_pixels is true, rgba is
  // left empty (fast check for frame_count / non_black_pixels).
  VncSnapshot snapshot(bool skip_pixels = false) const;

  std::uint64_t frame_count() const {
    return frame_seq_.load(std::memory_order_acquire);
  }
  void set_count_non_black(bool on) {
    count_non_black_.store(on, std::memory_order_release);
  }

  void send_pointer_event(std::uint8_t button_mask, std::uint16_t x,
                          std::uint16_t y);
  void send_key_event(bool down, std::uint32_t keysym);

 private:
  void run_loop();

  std::string host_;
  int port_ = 5932;
  std::atomic<bool> stop_{false};
  std::atomic<bool> count_non_black_{false};
  std::atomic<std::uint64_t> frame_seq_{0};
  std::thread th_;

  mutable std::mutex fd_mu_;
  std::intptr_t fd_ = -1;

  mutable std::mutex fb_mu_;
  VncSnapshot fb_;
};

}  // namespace x32
