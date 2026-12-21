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

Selection select_x32_model(const dcp::Container& c, ConsoleModel model,
                           const std::string& hw_rev) {
    Selection sel;
    sel.hw_rev = hw_rev;

    std::vector<Role> roles = {
        {"binary/dcpapp.bin", "main ARM application", "cpu", true},
        {"binary/mixdsp_image_48k_2", "mix SHARC DSP image", "dsp", true},
        {"binary/fxdsp_image_48k_2", "FX SHARC DSP image", "dsp", true},
        {"binary/fpga_image_48k_xilinx", "FPGA bitstream (Xilinx Spartan-3A)", "fpga", false},
        {"binary/fpga_image_48k_lattice", "FPGA bitstream (Lattice ECP5)", "fpga", false},
        {"binary/core_A.bin", "core board MCU", "mcu", true},
        {"styles/ablesque.rsrc.z", "GUI resource bundle", "resource", true},
    };

    switch (model) {
    case ConsoleModel::X32Full:
        sel.model = "X32 full-size";
        roles.push_back({"binary/userctrl_A.bin", "user control board MCU", "mcu", true});
        roles.push_back({"binary/mcu_ui_A.bin", "UI MCU", "mcu", true});
        roles.push_back({"binary/chedit_A.bin", "channel-edit MCU A", "mcu", false});
        roles.push_back({"binary/chedit_C.bin", "channel-edit MCU C", "mcu", false});
        roles.push_back({"binary/fader_l_" + hw_rev + ".bin", "left fader MCU", "mcu", true});
        roles.push_back({"binary/fader_m_" + hw_rev + ".bin", "middle fader MCU", "mcu", true});
        roles.push_back({"binary/fader_r_" + hw_rev + ".bin", "right fader MCU", "mcu", true});
        roles.push_back({"prefs/X32.init", "full-size X32 preferences", "prefs", true});
        roles.push_back({"logo/X32.bmp", "full-size X32 boot logo", "logo", false});
        break;
    case ConsoleModel::X32Compact:
        sel.model = "X32 Compact";
        roles.push_back({"binary/userctrl_A.bin", "user control board MCU", "mcu", false});
        roles.push_back({"binary/mcu_ui_A.bin", "UI MCU", "mcu", true});
        roles.push_back({"binary/cheditC_C.bin", "Compact channel-edit MCU", "mcu", false});
        roles.push_back({"binary/faderC_l_C.bin", "Compact left fader MCU", "mcu", true});
        roles.push_back({"binary/faderC_r_C.bin", "Compact right fader MCU", "mcu", true});
        roles.push_back({"prefs/X32C.init", "X32 Compact preferences", "prefs", true});
        roles.push_back({"logo/X32C.bmp", "X32 Compact boot logo", "logo", false});
        break;
    case ConsoleModel::X32Producer:
        sel.model = "X32 Producer";
        roles.push_back({"binary/mcu_ui_A.bin", "UI MCU", "mcu", true});
        roles.push_back({"binary/cheditP_P.bin", "Producer channel-edit MCU", "mcu", false});
        roles.push_back({"binary/faderP_l_P.bin", "Producer left fader MCU", "mcu", true});
        roles.push_back({"binary/faderP_r_P.bin", "Producer right fader MCU", "mcu", true});
        roles.push_back({"prefs/X32P.init", "X32 Producer preferences", "prefs", true});
        roles.push_back({"logo/X32P.bmp", "X32 Producer boot logo", "logo", false});
        break;
    case ConsoleModel::X32Rack:
        sel.model = "X32 Rack";
        roles.push_back({"binary/rack_A.bin", "X32 Rack front-panel MCU", "mcu", true});
        roles.push_back({"prefs/X32RACK.init", "X32 Rack preferences", "prefs", true});
        roles.push_back({"logo/X32RACK.bmp", "X32 Rack boot logo", "logo", false});
        break;
    case ConsoleModel::X32Core:
        sel.model = "X32 Core";
        roles.push_back({"prefs/X32.init", "X32 Core base preferences", "prefs", false});
        break;
    case ConsoleModel::M32:
        sel.model = "Midas M32";
        roles.push_back({"binary/userctrl_A.bin", "user control board MCU", "mcu", true});
        roles.push_back({"binary/mcu_ui_A.bin", "UI MCU", "mcu", true});
        roles.push_back({"binary/chedit_A.bin", "channel-edit MCU A", "mcu", false});
        roles.push_back({"binary/fader_l_" + hw_rev + ".bin", "left fader MCU", "mcu", true});
        roles.push_back({"binary/fader_m_" + hw_rev + ".bin", "middle fader MCU", "mcu", true});
        roles.push_back({"binary/fader_r_" + hw_rev + ".bin", "right fader MCU", "mcu", true});
        roles.push_back({"prefs/M32.init", "M32 preferences", "prefs", false});
        roles.push_back({"logo/M32.bmp", "M32 boot logo", "logo", false});
        break;
    case ConsoleModel::M32R:
        sel.model = "Midas M32R";
        roles.push_back({"binary/cheditR_R.bin", "M32R channel-edit MCU", "mcu", false});
        roles.push_back({"binary/faderC_l_C.bin", "M32R left fader MCU", "mcu", false});
        roles.push_back({"binary/faderC_r_C.bin", "M32R right fader MCU", "mcu", false});
        roles.push_back({"prefs/M32R.init", "M32R preferences", "prefs", false});
        roles.push_back({"logo/M32R.bmp", "M32R boot logo", "logo", false});
        break;
    case ConsoleModel::M32C:
        sel.model = "Midas M32C";
        roles.push_back({"binary/m32c_A.bin", "M32C front-panel MCU", "mcu", false});
        break;
    }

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

Selection select_full_size_x32(const dcp::Container& c, const std::string& hw_rev) {
    return select_x32_model(c, ConsoleModel::X32Full, hw_rev);
}

} // namespace x32::model
