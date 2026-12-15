#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace x32::stagebox {

/**
 * Cycle-granular functional model of the S16 audio fabric.
 *
 * The real unit splits work between a small control MCU (preamp gain relays,
 * phantom switches, panel, update control) and an FPGA (AES50 TDM switching,
 * ADAT, Ultranet/P16).  This class models the externally observable routing
 * matrix and control state at one-sample granularity.  Firmware execution is
 * layered above it; the routing itself follows Behringer's published firmware
 * 3.x routing table exactly.
 */
class S16Core {
public:
    static constexpr unsigned kXlrInputs = 16;
    static constexpr unsigned kXlrOutputs = 8;
    static constexpr unsigned kAesChannels = 48;
    static constexpr unsigned kDigitalOutChannels = 16;

    enum class Mode : unsigned {
        Standard = 0,
        OutPlus8,
        OutPlus16,
        Split1of3,
        Split2of3,
        Split3of3,
        Split2of2,
        Master48,
        Master44,
        SplitMaster1of3,
        SplitMaster1of2,
        Converter,
    };

    struct Outputs {
        std::array<float, kAesChannels> aes_a{};
        std::array<float, kAesChannels> aes_b{};
        std::array<float, kXlrOutputs> xlr{};
        std::array<float, kDigitalOutChannels> adat{};
        std::array<float, kDigitalOutChannels> p16{};
        std::array<float, 2> phones{};
    };

    struct Monitor {
        enum class Source : unsigned { Off = 0, Analog, AesA, AesB, AdatReturn };
        Source source = Source::Off;
        unsigned channel = 0;      // zero-based primary channel
        bool stereo = false;       // firmware 3.x stereo-pair monitor mode
        float level = 0.8f;
    };

    S16Core();

    void reset();
    void set_mode(Mode mode);
    Mode mode() const { return mode_; }
    unsigned sample_rate() const;

    /** Gain is the real S16 headamp range, quantized to 0.5 dB steps. */
    void set_gain_db(unsigned ch, double db);
    double gain_db(unsigned ch) const;
    void set_phantom(unsigned ch, bool on);
    bool phantom(unsigned ch) const;
    bool phantom_active(unsigned ch) const;
    void set_ha_locked(bool locked) { ha_locked_ = locked; }
    bool ha_locked() const { return ha_locked_; }

    void set_monitor(Monitor::Source source, unsigned channel, bool stereo);
    void set_monitor_level(float level);
    const Monitor& monitor() const { return monitor_; }

    /**
     * Process one 48 kHz sample.  analog_in is the line/mic signal before the
     * headamp; a_in/b_in are the incoming AES50 TDM streams.  The output is the
     * complete FPGA-visible state for that sample.  Preamp relay smoothing is
     * intentionally part of the model because it is audible on real hardware.
     */
    void process_sample(const float* analog_in,
                        const float* a_in,
                        const float* b_in,
                        Outputs& out);

    static const char* mode_name(Mode mode);
    static bool parse_mode(const std::string& text, Mode& mode);

private:
    static float db_to_linear(double db) ;
    void route_standard_like(const std::array<float, kXlrInputs>& local,
                             const float* a_in,
                             const float* b_in,
                             Outputs& out) const;

    Mode mode_ = Mode::Standard;
    std::array<double, kXlrInputs> gain_db_{};
    std::array<float, kXlrInputs> gain_current_{};
    std::array<float, kXlrInputs> gain_target_{};
    std::array<bool, kXlrInputs> phantom_{};
    std::array<float, kXlrInputs> phantom_ramp_{};
    bool ha_locked_ = false;
    Monitor monitor_{};
    std::uint64_t sample_index_ = 0;
};

} // namespace x32::stagebox
