#pragma once

#include <string>

#include "dcp/container.h"

namespace x32::model {

// Build a full 128 MB MBR SD image and provision partition 2 (corefs) from
// the update package contents (binary/, libs/, logo/, prefs/, styles/).
//
// The corefs layout and the rolling-cipher file encryption are the ones
// reversed from dcpapp (see BRINGUP_NOTES.md):
//   sector 0: label + N/M counts + dirents; 0x70 = MD5 of the dirent sectors
//   dirent:   name, start sector, size, MD5 of the first 512 plaintext bytes
//   data:     padded to 512 B, encrypted (key = MD5(label || name || suffix),
//             one key step per 8-byte block, seed = start sector)
bool build_sd_image(const x32::dcp::Container& container,
                    const std::string& out_path,
                    const std::string& label,
                    std::string* error = nullptr);

} // namespace x32::model
