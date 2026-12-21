#pragma once
#include <string>
#include <vector>

#include "dcp/container.h"

namespace x32::model {

struct Role {
    std::string path;
    std::string role;
    std::string subsystem; // cpu, dsp, fpga, mcu, lib, resource, prefs, logo
    bool required = true;
};

struct Selection {
    std::string model;      // "X32 full-size"
    std::string hw_rev;     // fader board revision, e.g. "A"
    std::vector<std::pair<Role, bool>> present; // role -> found?
    std::string main_arm;   // path of main ARM image if found
    bool has_mix_dsp = false;
    bool has_fx_dsp = false;
    bool has_fpga_xilinx = false;
    bool has_fpga_lattice = false;
    std::vector<std::string> surface_mcus;
    std::vector<std::string> missing_required;
};

enum class ConsoleModel {
    X32Full,
    X32Compact,
    X32Producer,
    X32Rack,
    X32Core,
    M32,
    M32R,
    M32C,
};

// Selection logic for any X32 / M32 hardware model, using the same member roles
// the stock update carries. The firmware package is shared across models;
// per-model prefs/logo/MCU members select the behaviour at runtime.
Selection select_x32_model(const dcp::Container& c, ConsoleModel model,
                           const std::string& hw_rev = "A");
Selection select_full_size_x32(const dcp::Container& c, const std::string& hw_rev = "A");

} // namespace x32::model
