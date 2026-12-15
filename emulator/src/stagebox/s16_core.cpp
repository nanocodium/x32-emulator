#include "stagebox/s16_core.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace x32::stagebox {

namespace {
void copy16(float* dst, const float* src) {
    std::memcpy(dst, src, 16 * sizeof(float));
}
void copy8(float* dst, const float* src) {
    std::memcpy(dst, src, 8 * sizeof(float));
}
} // namespace

S16Core::S16Core() {
    reset();
}

void S16Core::reset() {
    mode_ = Mode::Standard;
    for (unsigned ch = 0; ch < kXlrInputs; ++ch) {
        gain_db_[ch] = 0.0;
        gain_target_[ch] = 1.0f;
        gain_current_[ch] = 1.0f;
        phantom_[ch] = false;
        phantom_ramp_[ch] = 0.0f;
    }
    ha_locked_ = false;
    monitor_ = Monitor{};
    sample_index_ = 0;
}

float S16Core::db_to_linear(double db) {
    return static_cast<float>(std::pow(10.0, db / 20.0));
}

void S16Core::set_mode(Mode mode) {
    mode_ = mode;
}

unsigned S16Core::sample_rate() const {
    return mode_ == Mode::Master44 ? 44100u : 48000u;
}

void S16Core::set_gain_db(unsigned ch, double db) {
    if (ch >= kXlrInputs) return;
    db = std::clamp(db, -2.5, 45.0);
    db = std::round(db * 2.0) / 2.0;
    gain_db_[ch] = db;
    gain_target_[ch] = db_to_linear(db);
}

double S16Core::gain_db(unsigned ch) const {
    return ch < kXlrInputs ? gain_db_[ch] : 0.0;
}

void S16Core::set_phantom(unsigned ch, bool on) {
    if (ch >= kXlrInputs) return;
    phantom_[ch] = on;
}

bool S16Core::phantom(unsigned ch) const {
    return ch < kXlrInputs && phantom_[ch];
}

bool S16Core::phantom_active(unsigned ch) const {
    return ch < kXlrInputs && phantom_ramp_[ch] > 0.5f;
}

void S16Core::set_monitor(Monitor::Source source, unsigned channel, bool stereo) {
    monitor_.source = source;
    monitor_.channel = channel;
    monitor_.stereo = stereo;
}

void S16Core::set_monitor_level(float level) {
    monitor_.level = std::clamp(level, 0.0f, 1.0f);
}

void S16Core::route_standard_like(const std::array<float, kXlrInputs>& local,
                                  const float* a_in,
                                  const float* b_in,
                                  Outputs& out) const {
    // Published firmware 3.x matrix for Standard/OUT+8/OUT+16/Master:
    // A 1-16 <- local XLR, A 17-32 <- B 1-16, A 33-48 <- B 17-32;
    // B 1-48 <- A 1-48.
    copy16(out.aes_a.data(), local.data());
    copy16(out.aes_a.data() + 16, b_in);
    copy16(out.aes_a.data() + 32, b_in + 16);
    copy16(out.aes_b.data(), a_in);
    copy16(out.aes_b.data() + 16, a_in + 16);
    copy16(out.aes_b.data() + 32, a_in + 32);

    unsigned off = 0;
    if (mode_ == Mode::OutPlus8) off = 8;
    else if (mode_ == Mode::OutPlus16) off = 16;
    copy8(out.xlr.data(), a_in + off);
    copy16(out.adat.data(), a_in + 16);
    copy16(out.p16.data(), a_in + 32);
}

void S16Core::process_sample(const float* analog_in,
                             const float* a_in,
                             const float* b_in,
                             Outputs& out) {
    std::array<float, kAesChannels> z48{};
    if (!a_in) a_in = z48.data();
    if (!b_in) b_in = z48.data();

    std::array<float, kXlrInputs> local{};
    for (unsigned ch = 0; ch < kXlrInputs; ++ch) {
        // Relay gain switching settles over a few milliseconds on the analog
        // hardware.  A one-pole approximation avoids zipper noise while retaining
        // the visible stepped-gain behavior.
        constexpr float kGainCoeff = 0.003f; // roughly 3 ms time constant at 48 kHz
        gain_current_[ch] += (gain_target_[ch] - gain_current_[ch]) * kGainCoeff;

        // Firmware 3.1 delays and ramps phantom application after power-on or
        // switching.  The ramp is part of the exposed electrical state even though
        // an ideal audio path is independent of the DC rail.
        const float phantom_target = phantom_[ch] ? 1.0f : 0.0f;
        constexpr float kPhantomCoeff = 0.0002f; // roughly 100 ms settle
        phantom_ramp_[ch] += (phantom_target - phantom_ramp_[ch]) * kPhantomCoeff;
        if (std::fabs(phantom_ramp_[ch] - phantom_target) < 0.0005f) {
            phantom_ramp_[ch] = phantom_target;
        }

        const float dry = analog_in ? analog_in[ch] : 0.0f;
        local[ch] = dry * gain_current_[ch];
    }

    out = Outputs{};
    switch (mode_) {
    case Mode::Standard:
    case Mode::OutPlus8:
    case Mode::OutPlus16:
    case Mode::Master48:
    case Mode::Master44:
        route_standard_like(local, a_in, b_in, out);
        break;

    case Mode::Split1of3:
    case Mode::SplitMaster1of3:
    case Mode::SplitMaster1of2:
        copy16(out.aes_a.data(), local.data());
        copy16(out.aes_a.data() + 16, b_in);
        copy16(out.aes_a.data() + 32, b_in + 16);
        copy16(out.aes_b.data(), local.data());
        copy16(out.aes_b.data() + 16, a_in);       // table: B 17-32 <- A 1-16
        copy16(out.aes_b.data() + 32, a_in + 32);  // table: B 33-48 <- A 33-48
        copy8(out.xlr.data(), a_in);
        copy16(out.adat.data(), a_in + 16);
        copy16(out.p16.data(), a_in + 32);
        break;

    case Mode::Split2of3:
        copy16(out.aes_a.data(), local.data());
        copy16(out.aes_a.data() + 16, b_in);
        copy16(out.aes_a.data() + 32, b_in + 16);
        copy16(out.aes_b.data(), a_in);
        copy16(out.aes_b.data() + 16, local.data());
        copy16(out.aes_b.data() + 32, a_in + 32);
        copy8(out.xlr.data(), a_in + 24);          // table: XLR 1-8 <- A 25-32
        copy16(out.adat.data(), a_in + 32);
        copy16(out.p16.data(), a_in + 32);
        break;

    case Mode::Split3of3:
        copy16(out.aes_a.data(), local.data());
        copy16(out.aes_a.data() + 16, b_in);
        copy16(out.aes_a.data() + 32, b_in + 16);
        copy16(out.aes_b.data(), a_in);
        copy16(out.aes_b.data() + 16, a_in + 16);
        copy16(out.aes_b.data() + 32, local.data());
        copy8(out.xlr.data(), b_in);
        copy16(out.adat.data(), b_in + 16);
        copy16(out.p16.data(), b_in + 32);
        break;

    case Mode::Split2of2:
        copy16(out.aes_a.data(), local.data());
        copy16(out.aes_a.data() + 16, b_in);
        copy16(out.aes_a.data() + 32, b_in + 16);
        copy16(out.aes_b.data(), a_in);
        copy16(out.aes_b.data() + 16, local.data());
        copy16(out.aes_b.data() + 32, a_in + 32);
        copy8(out.xlr.data(), b_in);
        copy16(out.adat.data(), b_in + 16);
        copy16(out.p16.data(), b_in + 32);
        break;

    case Mode::Converter:
        copy16(out.aes_a.data(), local.data());
        copy16(out.aes_a.data() + 16, b_in);
        copy16(out.aes_a.data() + 32, b_in + 16);
        copy16(out.aes_b.data(), local.data());
        copy16(out.aes_b.data() + 16, a_in + 16);
        copy16(out.aes_b.data() + 32, a_in + 32);
        copy8(out.xlr.data(), a_in);
        copy16(out.adat.data(), local.data());
        copy16(out.p16.data(), local.data());
        break;
    }

    // Monitor/phones path: one analog or AES50 channel, or a stereo digital
    // pair in firmware 3.x.  The monitor source is pre-DAC and otherwise does
    // not affect the routing matrix.
    const float ml = monitor_.level;
    auto mon_sample = [&](unsigned ch, bool right) -> float {
        const unsigned idx = ch + (right && monitor_.stereo ? 1u : 0u);
        switch (monitor_.source) {
        case Monitor::Source::Analog:
            return idx < kXlrInputs ? local[idx] : 0.0f;
        case Monitor::Source::AesA:
            return idx < kAesChannels ? a_in[idx] : 0.0f;
        case Monitor::Source::AesB:
            return idx < kAesChannels ? b_in[idx] : 0.0f;
        case Monitor::Source::AdatReturn:
            return idx < kDigitalOutChannels ? out.adat[idx] : 0.0f;
        case Monitor::Source::Off:
        default:
            return 0.0f;
        }
    };
    if (monitor_.stereo) {
        out.phones[0] = mon_sample(monitor_.channel, false) * ml;
        out.phones[1] = mon_sample(monitor_.channel, true) * ml;
    } else {
        const float m = mon_sample(monitor_.channel, false) * ml;
        out.phones[0] = m;
        out.phones[1] = m;
    }
    ++sample_index_;
}

const char* S16Core::mode_name(Mode mode) {
    switch (mode) {
    case Mode::Standard: return "standard";
    case Mode::OutPlus8: return "out+8";
    case Mode::OutPlus16: return "out+16";
    case Mode::Split1of3: return "split1";
    case Mode::Split2of3: return "split2.3";
    case Mode::Split3of3: return "split3.3";
    case Mode::Split2of2: return "split2.2";
    case Mode::Master48: return "master48";
    case Mode::Master44: return "master44";
    case Mode::SplitMaster1of3: return "splitmaster1.3";
    case Mode::SplitMaster1of2: return "splitmaster1.2";
    case Mode::Converter: return "converter";
    }
    return "unknown";
}

bool S16Core::parse_mode(const std::string& text, Mode& mode) {
    for (unsigned i = 0; i <= static_cast<unsigned>(Mode::Converter); ++i) {
        const Mode m = static_cast<Mode>(i);
        if (text == mode_name(m)) {
            mode = m;
            return true;
        }
    }
    if (text == "out8") { mode = Mode::OutPlus8; return true; }
    if (text == "out16") { mode = Mode::OutPlus16; return true; }
    if (text == "split1.3") { mode = Mode::Split1of3; return true; }
    if (text == "split2") { mode = Mode::Split2of2; return true; }
    if (text == "conv") { mode = Mode::Converter; return true; }
    return false;
}

} // namespace x32::stagebox
