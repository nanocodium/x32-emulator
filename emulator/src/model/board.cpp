#include "model/board.h"

namespace x32::model {

namespace {

bool has(const dcp::Container& c, const std::string& path) {
    for (const auto& m : c.members()) {
        if (m.path == path) return true;
    }
    return false;
}

} // namespace

Selection select_full_size_x32(const dcp::Container& c, const std::string& hw_rev) {
    Selection sel;
    sel.model = "X32 full-size";
    sel.hw_rev = hw_rev;

    const std::vector<Role> roles = {
        {"binary/dcpapp.bin", "main ARM application", "cpu", true},
        {"binary/mixdsp_image_48k_2", "mix SHARC DSP image", "dsp", true},
        {"binary/fxdsp_image_48k_2", "FX SHARC DSP image", "dsp", true},
        {"binary/fpga_image_48k_xilinx", "FPGA bitstream (Xilinx Spartan-3A)", "fpga", false},
        {"binary/fpga_image_48k_lattice", "FPGA bitstream (Lattice ECP5)", "fpga", false},
        {"binary/core_A.bin", "core board MCU", "mcu", true},
        {"binary/userctrl_A.bin", "user control board MCU", "mcu", true},
        {"binary/mcu_ui_A.bin", "UI MCU", "mcu", true},
        {"binary/chedit_A.bin", "channel-edit MCU A", "mcu", false},
        {"binary/chedit_C.bin", "channel-edit MCU C", "mcu", false},
        {"binary/fader_l_" + hw_rev + ".bin", "left fader MCU", "mcu", true},
        {"binary/fader_m_" + hw_rev + ".bin", "middle fader MCU", "mcu", true},
        {"binary/fader_r_" + hw_rev + ".bin", "right fader MCU", "mcu", true},
        {"prefs/X32.init", "full-size X32 preferences", "prefs", true},
        {"logo/X32.bmp", "full-size X32 boot logo", "logo", false},
        {"styles/ablesque.rsrc.z", "GUI resource bundle", "resource", true},
    };

    for (const auto& r : roles) {
        const bool found = has(c, r.path);
        sel.present.emplace_back(r, found);
        if (r.path == "binary/dcpapp.bin" && found) sel.main_arm = r.path;
        if (r.path == "binary/mixdsp_image_48k_2" && found) sel.has_mix_dsp = true;
        if (r.path == "binary/fxdsp_image_48k_2" && found) sel.has_fx_dsp = true;
        if (r.path == "binary/fpga_image_48k_xilinx" && found) sel.has_fpga_xilinx = true;
        if (r.path == "binary/fpga_image_48k_lattice" && found) sel.has_fpga_lattice = true;
        if (r.subsystem == "mcu" && found) sel.surface_mcus.push_back(r.path);
        if (r.required && !found) sel.missing_required.push_back(r.path);
    }
    return sel;
}

} // namespace x32::model
