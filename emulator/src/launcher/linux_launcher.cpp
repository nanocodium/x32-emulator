#include "launcher/launcher_core.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace {

using namespace x32::launcher;

constexpr int kWinW = 980;
constexpr int kWinH = 740;

TTF_Font* open_font(int pt, bool bold) {
    const char* reg[] = {
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        nullptr
    };
    const char* bld[] = {
        "/usr/share/fonts/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Bold.ttf",
        nullptr
    };
    const char** list = bold ? bld : reg;
    for (int i = 0; list[i]; ++i) {
        if (TTF_Font* f = TTF_OpenFont(list[i], pt)) return f;
    }
    if (bold) {
        for (int i = 0; reg[i]; ++i) {
            if (TTF_Font* f = TTF_OpenFont(reg[i], pt)) return f;
        }
    }
    return nullptr;
}

void fill_rect(SDL_Renderer* ren, SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(ren, &r);
}

void draw_rect(SDL_Renderer* ren, SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a);
    SDL_RenderDrawRect(ren, &r);
}

void draw_text(SDL_Renderer* ren, TTF_Font* font, const std::string& text,
               int x, int y, SDL_Color col, int max_w = 0) {
    if (!font || text.empty()) return;
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, text.c_str(), col);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(ren, surf);
    if (tex) {
        SDL_Rect dst{x, y, surf->w, surf->h};
        SDL_Rect src{0, 0, surf->w, surf->h};
        if (max_w > 0 && surf->w > max_w) {
            src.w = max_w;
            dst.w = max_w;
        }
        SDL_RenderCopy(ren, tex, &src, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_FreeSurface(surf);
}

std::string tail_fit_text(TTF_Font* font, const std::string& s, int max_w) {
    if (!font || s.empty() || max_w <= 16) return s;
    int w = 0, h = 0;
    TTF_SizeUTF8(font, s.c_str(), &w, &h);
    if (w <= max_w) return s;
    std::string out = s;
    while (out.size() > 4) {
        out.erase(out.begin());
        std::string cand = "..." + out;
        TTF_SizeUTF8(font, cand.c_str(), &w, &h);
        if (w <= max_w) return cand;
    }
    return out;
}

std::string basename_only(const std::string& p) {
    if (p.empty()) return "";
    return fs::path(p).filename().string();
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool hit(SDL_Rect r, int mx, int my) {
    return mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h;
}

struct Button {
    SDL_Rect rect;
    std::string label;
    enum Kind { Normal, Primary, Secondary, Danger } kind = Normal;
    bool enabled = true;
    std::function<void()> on_click;
};

struct TextField {
    SDL_Rect rect;
    std::string label;
    std::string* value = nullptr;
    bool check_file = false;
    bool optional = false;
};

struct Toggle {
    SDL_Rect rect;
    std::string label;
    bool* value = nullptr;
};

const SDL_Color kBg{15, 18, 23, 255};
const SDL_Color kPanel{23, 28, 36, 255};
const SDL_Color kCard2{28, 34, 44, 255};
const SDL_Color kFieldBg{18, 22, 29, 255};
const SDL_Color kBorder{42, 51, 66, 255};
const SDL_Color kText{232, 237, 245, 255};
const SDL_Color kMuted{146, 160, 181, 255};
const SDL_Color kAmber{245, 158, 11, 255};
const SDL_Color kAmberText{17, 17, 17, 255};
const SDL_Color kGreen{34, 197, 94, 255};
const SDL_Color kRed{239, 68, 68, 255};
const SDL_Color kBlueBg{30, 58, 102, 255};
const SDL_Color kBlueBd{59, 130, 246, 255};
const SDL_Color kRedBg{72, 26, 30, 255};
const SDL_Color kBtnBg{36, 44, 58, 255};
const SDL_Color kBtnHover{50, 62, 82, 255};

std::string format_ch_pair(int ch) {
    ch = std::clamp(ch, 1, 32);
    return ch < 32 ? ("Ch " + std::to_string(ch) + "-" + std::to_string(ch + 1))
                   : "Ch 32";
}

std::string friendly_dev_name(const std::string& raw, const std::string& fallback) {
    if (raw.empty()) return fallback;
    if (raw.size() > 34) return raw.substr(0, 31) + "...";
    return raw;
}

void cycle_string(std::string& dst, const std::vector<std::string>& opts) {
    if (opts.empty()) return;
    auto it = std::find(opts.begin(), opts.end(), dst);
    if (it == opts.end() || ++it == opts.end()) dst = opts.front();
    else dst = *it;
}

} // namespace

int main(int argc, char** argv) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    if (TTF_Init() != 0) {
        std::fprintf(stderr, "TTF_Init failed: %s\n", TTF_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_Window* win = SDL_CreateWindow(
        "X32 Emulator Launcher",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        kWinW, kWinH, SDL_WINDOW_SHOWN);
    if (!win) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        TTF_Quit();
        SDL_Quit();
        return 1;
    }
    SDL_Renderer* ren = SDL_CreateRenderer(
        win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);

    TTF_Font* f_title = open_font(20, true);
    TTF_Font* f_big = open_font(16, true);
    TTF_Font* f_h2 = open_font(12, true);
    TTF_Font* f_ui = open_font(13, false);
    TTF_Font* f_bold = open_font(13, true);
    TTF_Font* f_sm = open_font(12, false);

    Config cfg;
    fs::path exe_dir = get_exe_dir(argc > 0 ? argv[0] : nullptr);
    load_config(cfg);
    auto_detect(cfg, exe_dir);
    save_config(cfg);

    EmulatorStack stack;
    AudioDevices devs = scan_audio_devices(cfg.x32emu_path);
    std::string status_msg = "Follow Steps 1, 2, 3 below — everything else is automatic!";
    SDL_Color status_col = kMuted;
    std::string log_text = "Tip: Click 'START X32 EMULATOR' when ready. First-time setup happens automatically.";
    int active_field = -1;
    int tab = 0; // 0 = Easy Start, 1 = Audio & Routing, 2 = Advanced Setup

    auto set_msg = [&](const std::string& m, SDL_Color c) {
        status_msg = m;
        status_col = c;
    };

    auto run_prep = [&](const std::string& mode, const std::string& label) {
        save_config(cfg);
        std::string out, err;
        bool ok = prepare_firmware(mode, cfg, out, err);
        log_text = out.empty() ? err : out;
        if (ok) set_msg(label + " done!", kGreen);
        else set_msg(err.empty() ? (label + " failed.") : err, kRed);
    };

    std::string tone_ch_s = std::to_string(cfg.tone_ch);
    std::string tone_freq_s = std::to_string(static_cast<int>(cfg.tone_freq));
    std::string osc_port_s = std::to_string(cfg.osc_port);

    auto sync_cfg_from_strings = [&]() {
        cfg.tone_ch = std::clamp(std::atoi(tone_ch_s.c_str()), 0, 40);
        cfg.tone_freq = std::clamp(std::atof(tone_freq_s.c_str()), 20.0, 20000.0);
        cfg.osc_port = std::clamp(std::atoi(osc_port_s.c_str()), 1, 65535);
    };

    auto do_start = [&]() {
        sync_cfg_from_strings();
        save_config(cfg);
        if (!is_file(cfg.sd_path) || !is_file(cfg.elf_path)) {
            if (!is_file(cfg.firmware_path)) {
                set_msg("First pick your X32 firmware (.update) file in Step 1!", kRed);
                return;
            }
            if (ends_with_ci(cfg.firmware_path, ".zip")) {
                set_msg("Please unzip that .zip file first and pick the .update file inside.", kRed);
                return;
            }
            set_msg("Setting up your X32 for the first time (please wait)...", kAmber);
            std::string pout, perr;
            if (!prepare_firmware("both", cfg, pout, perr)) {
                set_msg(perr.empty() ? "Setup failed — check your firmware file." : perr, kRed);
                log_text = pout.empty() ? perr : pout;
                return;
            }
        }
        std::string err;
        if (stack.start(cfg, err)) {
            set_msg("X32 is running! Have fun mixing.", kGreen);
            log_text = read_tail(stack.log_path());
        } else {
            set_msg(err, kRed);
            log_text = err;
        }
    };

    auto browse_into = [&](std::string* target, const std::string& filter, bool is_fw = false) {
        std::string err;
        std::string chosen = open_file_dialog(filter, *target, err);
        if (!err.empty()) set_msg(err, kRed);
        else if (!chosen.empty()) {
            if (is_fw && ends_with_ci(chosen, ".zip")) {
                set_msg("That's a .zip file — please unzip it first, then pick the .update file inside!", kAmber);
                log_text = "Selected ZIP: " + chosen + "\nUnzip it and pick X32_Firmware_4.13.update inside.";
                return;
            }
            if (is_fw && *target != chosen) {
                // Switching firmware: point SD & ELF to fresh per-firmware paths so we never
                // accidentally boot an older version or a config-less ELF left on disk.
                fs::path fw_p(chosen);
                fs::path out_dir = fw_p.parent_path() / "x32-data";
                std::string stem = fw_p.stem().string();
                cfg.sd_path = (out_dir / (stem + "_sd.img")).string();
                cfg.elf_path = (out_dir / (stem + "_dcpapp.elf")).string();
            }
            *target = chosen;
            save_config(cfg);
            if (is_fw) set_msg("Firmware chosen! Click START X32 EMULATOR (builds its SD & ELF automatically).", kGreen);
            else set_msg("Selected: " + basename_only(chosen), kGreen);
        }
    };

    // Tab 1 fields (Audio & Routing)
    std::vector<TextField> fields_tab1 = {
        {{190, 186, 560, 30}, "Input Device", &cfg.audio_in_dev, false, true},
        {{190, 224, 560, 30}, "Output Device", &cfg.audio_out_dev, false, true},
        {{190, 306, 650, 30}, "WAV Input File", &cfg.wav_in, true, true},
        {{190, 344, 650, 30}, "WAV Output File", &cfg.wav_out, false, true},
        {{190, 382, 120, 30}, "Tone Ch (0-40)", &tone_ch_s, false, true},
        {{450, 382, 120, 30}, "Tone Hz", &tone_freq_s, false, true},
        {{710, 382, 120, 30}, "Tone Amp", &cfg.tone_amp, false, true},
        {{190, 424, 190, 30}, "PCM Bridge", &cfg.pcm_bridge, false, true},
        {{492, 424, 165, 30}, "AES50-A", &cfg.aes50a_listen, false, true},
        {{769, 424, 165, 30}, "AES50-B", &cfg.aes50b_listen, false, true},
    };

    // Tab 2 fields (Advanced Setup)
    std::vector<TextField> fields_tab2 = {
        {{190, 146, 650, 30}, "x32emu binary", &cfg.x32emu_path, true, false},
        {{190, 184, 650, 30}, "x32panel binary", &cfg.x32panel_path, true, true},
        {{190, 222, 650, 30}, "qemu-system-arm", &cfg.qemu_path, true, false},
        {{190, 286, 560, 30}, "Firmware (.update)", &cfg.firmware_path, true, true},
        {{190, 324, 560, 30}, "SD Image (.img)", &cfg.sd_path, true, false},
        {{190, 362, 560, 30}, "ARM ELF (dcpapp.elf)", &cfg.elf_path, true, false},
        {{190, 408, 220, 30}, "VNC Display", &cfg.vnc, false, true},
        {{540, 408, 120, 30}, "OSC Port", &osc_port_s, false, true},
    };

    std::vector<Toggle> toggles_tab2 = {
        {{36, 448, 250, 24}, "Launch x32panel window", &cfg.launch_panel},
        {{300, 448, 250, 24}, "Enable X-USB 32x32 card", &cfg.xusb},
        {{564, 448, 270, 24}, "Snapshot SD (don't save)", &cfg.snapshot},
    };

    std::vector<Button> top_btns = {
        {{24, 68, 155, 32}, "Easy Start", Button::Secondary, true, [&]() { tab = 0; active_field = -1; }},
        {{188, 68, 175, 32}, "Audio & Routing", Button::Normal, true, [&]() { tab = 1; active_field = -1; }},
        {{372, 68, 165, 32}, "Advanced Setup", Button::Normal, true, [&]() { tab = 2; active_field = -1; }},
    };

    std::vector<Button> btns_easy = {
        {{44, 176, 280, 42}, "1. Download from Behringer", Button::Secondary, true, [&]() {
            open_url(kBehringerFirmwareUrl);
            set_msg("Opened Behringer Support. Search for X32, open Firmware, download & unzip!", kMuted);
        }},
        {{342, 176, 290, 42}, "2. Pick Firmware File (.update)", Button::Normal, true, [&]() {
            browse_into(&cfg.firmware_path, "all", true);
        }},
        {{44, 308, 300, 38}, "Speakers: Default", Button::Normal, true, [&]() {
            if (devs.outputs.empty()) devs = scan_audio_devices(cfg.x32emu_path);
            std::vector<std::string> opts = {""};
            for (const auto& d : devs.outputs) opts.push_back(d);
            cycle_string(cfg.audio_out_dev, opts);
            save_config(cfg);
            set_msg(cfg.audio_out_dev.empty() ? "Speakers set to system default." : ("Speakers: " + cfg.audio_out_dev), kGreen);
        }},
        {{360, 308, 300, 38}, "Mic / Input: Default", Button::Normal, true, [&]() {
            if (devs.inputs.empty()) devs = scan_audio_devices(cfg.x32emu_path);
            std::vector<std::string> opts = {""};
            for (const auto& d : devs.inputs) opts.push_back(d);
            cycle_string(cfg.audio_in_dev, opts);
            save_config(cfg);
            set_msg(cfg.audio_in_dev.empty() ? "Mic/Input set to system default." : ("Mic/Input: " + cfg.audio_in_dev), kGreen);
        }},
        {{676, 308, 42, 38}, "-", Button::Normal, true, [&]() {
            cfg.audio_in_ch = std::max(1, cfg.audio_in_ch - 1);
            save_config(cfg);
        }},
        {{876, 308, 42, 38}, "+", Button::Normal, true, [&]() {
            cfg.audio_in_ch = std::min(32, cfg.audio_in_ch + 1);
            save_config(cfg);
        }},
        {{44, 412, 310, 48}, "START X32 EMULATOR", Button::Primary, true, do_start},
        {{368, 412, 130, 48}, "Stop", Button::Danger, false, [&]() {
            stack.stop();
            set_msg("Stopped.", kMuted);
        }},
        {{512, 412, 190, 48}, "More Audio Options", Button::Normal, true, [&]() { tab = 1; active_field = -1; }},
    };

    std::vector<Button> btns_tab1 = {
        {{190, 140, 130, 30}, "In: " + cfg.audio_in, Button::Normal, true, [&]() {
            cycle_string(cfg.audio_in, {"auto", "none", "pulse"});
            save_config(cfg);
        }},
        {{330, 140, 140, 30}, "Out: " + cfg.audio_out, Button::Normal, true, [&]() {
            cycle_string(cfg.audio_out, {"auto", "none", "pulse"});
            save_config(cfg);
        }},
        {{480, 140, 190, 30}, "Tap: " + cfg.out_tap, Button::Normal, true, [&]() {
            cycle_string(cfg.out_tap, {"main", "monitor"});
            save_config(cfg);
        }},
        {{760, 140, 182, 30}, "Scan Devices", Button::Secondary, true, [&]() {
            devs = scan_audio_devices(cfg.x32emu_path);
            log_text = devs.raw.empty() ? "No devices returned." : devs.raw;
            set_msg("Found " + std::to_string(devs.inputs.size()) + " input(s), " +
                    std::to_string(devs.outputs.size()) + " output(s).", kGreen);
        }},
        {{760, 186, 182, 30}, "Next Input Dev", Button::Normal, true, [&]() {
            if (devs.inputs.empty()) devs = scan_audio_devices(cfg.x32emu_path);
            if (!devs.inputs.empty()) {
                cycle_string(cfg.audio_in_dev, devs.inputs);
                save_config(cfg);
                set_msg("Input device: " + cfg.audio_in_dev, kGreen);
            } else set_msg("No input devices found.", kMuted);
        }},
        {{760, 224, 182, 30}, "Next Output Dev", Button::Normal, true, [&]() {
            if (devs.outputs.empty()) devs = scan_audio_devices(cfg.x32emu_path);
            if (!devs.outputs.empty()) {
                cycle_string(cfg.audio_out_dev, devs.outputs);
                save_config(cfg);
                set_msg("Output device: " + cfg.audio_out_dev, kGreen);
            } else set_msg("No output devices found.", kMuted);
        }},
        {{190, 264, 38, 30}, "-", Button::Normal, true, [&]() {
            cfg.audio_in_ch = std::max(1, cfg.audio_in_ch - 1);
            save_config(cfg);
        }},
        {{350, 264, 38, 30}, "+", Button::Normal, true, [&]() {
            cfg.audio_in_ch = std::min(32, cfg.audio_in_ch + 1);
            save_config(cfg);
        }},
        {{850, 306, 92, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.wav_in, "wav"); }},
        {{850, 344, 92, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.wav_out, "wav"); }},
    };

    std::vector<Button> btns_tab2 = {
        {{850, 146, 92, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.x32emu_path, "exe"); }},
        {{850, 184, 92, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.x32panel_path, "exe"); }},
        {{850, 222, 92, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.qemu_path, "exe"); }},
        {{832, 114, 110, 24}, "Auto-Detect", Button::Normal, true, [&]() {
            auto_detect(cfg, exe_dir);
            save_config(cfg);
            set_msg("Auto-detected available paths.", kGreen);
        }},
        {{760, 286, 82, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.firmware_path, "update", true); }},
        {{850, 286, 92, 30}, "Verify", Button::Normal, true, [&]() { run_prep("verify", "Firmware verify"); }},
        {{760, 324, 82, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.sd_path, "img"); }},
        {{850, 324, 92, 30}, "Make SD", Button::Normal, true, [&]() { run_prep("sd", "Generate SD image"); }},
        {{760, 362, 82, 30}, "Browse", Button::Normal, true, [&]() { browse_into(&cfg.elf_path, "elf"); }},
        {{850, 362, 92, 30}, "Make ELF", Button::Normal, true, [&]() { run_prep("elf", "Generate dcpapp.elf"); }},
        {{720, 408, 222, 34}, "Prepare SD + ELF", Button::Secondary, true, [&]() { run_prep("both", "Prepare SD + ELF"); }},
        {{36, 476, 170, 28}, "Model: " + cfg.model, Button::Normal, true, [&]() {
            cycle_string(cfg.model, {"X32", "X32Compact", "X32Producer", "X32Rack", "X32Core", "M32", "M32R", "M32C"});
            save_config(cfg);
            set_msg("Model set to " + cfg.model + " (re-run Make ELF to apply).", kGreen);
        }},
        {{216, 476, 200, 28}, "Attach USB Drive (.img)", Button::Normal, true, [&]() {
            browse_into(&cfg.usb_disk_path, "img");
        }},
        {{426, 476, 110, 28}, "Eject USB", Button::Normal, true, [&]() {
            cfg.usb_disk_path.clear();
            save_config(cfg);
            set_msg("Virtual USB drive detached.", kMuted);
        }},
        {{546, 476, 260, 28}, "Card: " + std::string(find_expansion_card(cfg.card_id).label), Button::Normal, true, [&]() {
            std::vector<std::string> ids;
            ids.reserve(kExpansionCardCount);
            for (std::size_t i = 0; i < kExpansionCardCount; ++i) ids.push_back(kExpansionCards[i].id);
            if (cfg.card_id.empty()) cfg.card_id = kExpansionCards[0].id;
            cycle_string(cfg.card_id, ids);
            const auto& info = find_expansion_card(cfg.card_id);
            cfg.xusb = info.has_usb_audio;
            save_config(cfg);
            if (stack.is_running()) {
                set_msg(std::string("Card -> ") + info.label + " (Stop & Start to swap card).", kGreen);
            } else {
                set_msg(std::string("Expansion card: ") + info.label, kGreen);
            }
        }},
        {{816, 476, 126, 28}, "Prev Card", Button::Normal, true, [&]() {
            std::size_t idx = 0;
            const std::string cur = cfg.card_id.empty() ? std::string(kExpansionCards[0].id) : cfg.card_id;
            for (std::size_t i = 0; i < kExpansionCardCount; ++i) {
                if (cur == kExpansionCards[i].id) { idx = i; break; }
            }
            idx = (idx + kExpansionCardCount - 1) % kExpansionCardCount;
            cfg.card_id = kExpansionCards[idx].id;
            cfg.xusb = kExpansionCards[idx].has_usb_audio;
            save_config(cfg);
            if (stack.is_running()) {
                set_msg(std::string("Card -> ") + kExpansionCards[idx].label + " (Stop & Start to swap card).", kGreen);
            } else {
                set_msg(std::string("Expansion card: ") + kExpansionCards[idx].label, kGreen);
            }
        }},
    };

    std::vector<Button> action_btns = {
        {{24, 514, 220, 40}, "START X32 EMULATOR", Button::Primary, true, do_start},
        {{256, 514, 110, 40}, "Stop", Button::Danger, false, [&]() {
            stack.stop();
            set_msg("Stopped.", kMuted);
        }},
        {{378, 514, 130, 40}, "Save Settings", Button::Normal, true, [&]() {
            sync_cfg_from_strings();
            save_config(cfg);
            set_msg("Settings saved!", kGreen);
        }},
    };

    SDL_StartTextInput();
    bool quit = false;
    int mx = 0, my = 0;
    Uint32 last_poll = 0;

    while (!quit) {
        bool running = stack.is_running();
        bool emu_ok = is_file(cfg.x32emu_path) && is_file(cfg.qemu_path);
        bool fw_ok = is_file(cfg.firmware_path) && !ends_with_ci(cfg.firmware_path, ".zip");
        bool data_ok = is_file(cfg.sd_path) && is_file(cfg.elf_path);
        bool ready = emu_ok && (fw_ok || data_ok);

        top_btns[0].kind = (tab == 0) ? Button::Secondary : Button::Normal;
        top_btns[1].kind = (tab == 1) ? Button::Secondary : Button::Normal;
        top_btns[2].kind = (tab == 2) ? Button::Secondary : Button::Normal;

        btns_easy[2].label = "Speakers: " + friendly_dev_name(cfg.audio_out_dev, "Default");
        btns_easy[3].label = "Mic / Input: " + friendly_dev_name(cfg.audio_in_dev, "Default");
        btns_easy[6].enabled = !running;
        btns_easy[7].enabled = running;

        btns_tab1[0].label = "In: " + cfg.audio_in;
        btns_tab1[1].label = "Out: " + cfg.audio_out;
        btns_tab1[2].label = "Tap: " + cfg.out_tap;
        btns_tab2[11].label = "Model: " + cfg.model;
        btns_tab2[12].label = cfg.usb_disk_path.empty() ? "Attach USB Drive (.img)" : "USB: " + fs::path(cfg.usb_disk_path).filename().string();
        btns_tab2[14].label = "Card: " + std::string(find_expansion_card(cfg.card_id).label);
        action_btns[0].enabled = !running;
        action_btns[1].enabled = running;

        Uint32 now = SDL_GetTicks();
        if (running && now - last_poll > 750) {
            last_poll = now;
            std::string t = read_tail(stack.log_path(), 4096);
            if (!t.empty()) log_text = t;
        }

        std::vector<TextField> empty_fields;
        auto& active_fields = (tab == 1) ? fields_tab1 : (tab == 2 ? fields_tab2 : empty_fields);
        auto& active_btns = (tab == 0) ? btns_easy : (tab == 1 ? btns_tab1 : btns_tab2);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                quit = true;
            } else if (ev.type == SDL_MOUSEMOTION) {
                mx = ev.motion.x;
                my = ev.motion.y;
            } else if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                mx = ev.button.x;
                my = ev.button.y;
                bool clicked_field = false;
                for (std::size_t i = 0; i < active_fields.size(); ++i) {
                    if (hit(active_fields[i].rect, mx, my)) {
                        active_field = static_cast<int>(i);
                        clicked_field = true;
                        break;
                    }
                }
                if (!clicked_field) active_field = -1;

                auto try_btns = [&](std::vector<Button>& list) {
                    for (auto& b : list) {
                        if (b.enabled && hit(b.rect, mx, my) && b.on_click) {
                            b.on_click();
                            return true;
                        }
                    }
                    return false;
                };
                if (!try_btns(top_btns) && !try_btns(active_btns)) {
                    if (tab != 0) try_btns(action_btns);
                }
                if (tab == 2) {
                    for (auto& t : toggles_tab2) {
                        if (hit(t.rect, mx, my)) {
                            *t.value = !(*t.value);
                            save_config(cfg);
                        }
                    }
                }
            } else if (ev.type == SDL_TEXTINPUT && active_field >= 0 &&
                       static_cast<std::size_t>(active_field) < active_fields.size()) {
                *active_fields[active_field].value += ev.text.text;
            } else if (ev.type == SDL_KEYDOWN && active_field >= 0 &&
                       static_cast<std::size_t>(active_field) < active_fields.size()) {
                std::string& dst = *active_fields[active_field].value;
                if (ev.key.keysym.sym == SDLK_BACKSPACE && !dst.empty()) {
                    while (!dst.empty() && (static_cast<unsigned char>(dst.back()) & 0xC0u) == 0x80u) {
                        dst.pop_back();
                    }
                    if (!dst.empty()) dst.pop_back();
                } else if (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_ESCAPE) {
                    sync_cfg_from_strings();
                    save_config(cfg);
                    active_field = -1;
                } else if (ev.key.keysym.sym == SDLK_v && (SDL_GetModState() & KMOD_CTRL)) {
                    if (char* clip = SDL_GetClipboardText()) {
                        for (const char* p = clip; *p; ++p) {
                            if (*p != '\r' && *p != '\n') dst.push_back(*p);
                        }
                        SDL_free(clip);
                    }
                }
            }
        }

        // Render
        fill_rect(ren, {0, 0, kWinW, kWinH}, kBg);

        // Header
        fill_rect(ren, {0, 0, kWinW, 56}, kPanel);
        SDL_SetRenderDrawColor(ren, kBorder.r, kBorder.g, kBorder.b, 255);
        SDL_RenderDrawLine(ren, 0, 56, kWinW, 56);
        fill_rect(ren, {22, 10, 36, 36}, kAmber);
        draw_text(ren, f_bold, "X32", 28, 20, kAmberText);
        draw_text(ren, f_title, "X32 Emulator Launcher", 70, 10, kText);
        draw_text(ren, f_sm, "Simple 3-Step Launcher  •  Native " + platform_name() + " App", 71, 34, kMuted);

        SDL_Rect pill{kWinW - 144, 14, 120, 28};
        fill_rect(ren, pill, kFieldBg);
        draw_rect(ren, pill, running ? kGreen : kBorder);
        fill_rect(ren, {pill.x + 12, pill.y + 9, 10, 10}, running ? kGreen : kMuted);
        draw_text(ren, f_bold, running ? "Running" : "Stopped", pill.x + 30, pill.y + 6, kText);

        auto draw_button = [&](const Button& b) {
            bool h = b.enabled && hit(b.rect, mx, my);
            SDL_Color bg = kBtnBg, bd = kBorder, fg = kText;
            if (b.kind == Button::Primary) {
                bg = h ? SDL_Color{251, 191, 36, 255} : kAmber;
                bd = kAmber;
                fg = kAmberText;
            } else if (b.kind == Button::Secondary) {
                bg = h ? SDL_Color{40, 74, 128, 255} : kBlueBg;
                bd = kBlueBd;
                fg = SDL_Color{191, 219, 254, 255};
            } else if (b.kind == Button::Danger) {
                bg = h ? SDL_Color{102, 34, 38, 255} : kRedBg;
                bd = kRed;
                fg = SDL_Color{252, 165, 165, 255};
            } else if (h) {
                bg = kBtnHover;
            }
            if (!b.enabled) {
                bg = SDL_Color{25, 30, 38, 255};
                bd = SDL_Color{35, 42, 54, 255};
                fg = SDL_Color{90, 100, 116, 255};
            }
            fill_rect(ren, b.rect, bg);
            draw_rect(ren, b.rect, bd);
            std::string shown_lbl = tail_fit_text(f_bold, b.label, b.rect.w - 14);
            int tw = 0, th = 0;
            if (f_bold) TTF_SizeUTF8(f_bold, shown_lbl.c_str(), &tw, &th);
            draw_text(ren, f_bold, shown_lbl, b.rect.x + (b.rect.w - tw) / 2,
                      b.rect.y + (b.rect.h - th) / 2, fg, b.rect.w - 10);
        };

        for (auto& b : top_btns) draw_button(b);

        if (tab == 0) {
            // STEP 1 card
            SDL_Rect c1{24, 114, kWinW - 48, 124};
            fill_rect(ren, c1, kPanel);
            draw_rect(ren, c1, fw_ok || data_ok ? kGreen : kAmber);
            draw_text(ren, f_big, "Step 1  —  Get the X32 Firmware (Free from Behringer)", 44, 128, kText);
            draw_text(ren, f_sm, "Click Download, search for X32 -> Firmware, unzip it, then pick X32_Firmware_4.13.update.", 44, 152, kMuted);
            if (fw_ok) {
                draw_text(ren, f_bold, "OK  Selected: " + basename_only(cfg.firmware_path), 654, 188, kGreen, 286);
            } else if (data_ok) {
                draw_text(ren, f_bold, "OK  Already set up & ready!", 654, 188, kGreen, 286);
            } else {
                draw_text(ren, f_sm, "No file picked yet", 654, 189, kAmber, 286);
            }

            // STEP 2 card
            SDL_Rect c2{24, 252, kWinW - 48, 112};
            fill_rect(ren, c2, kPanel);
            draw_rect(ren, c2, kBorder);
            draw_text(ren, f_big, "Step 2  —  Pick Your Audio (Optional — defaults work great!)", 44, 266, kText);
            draw_text(ren, f_sm, "Click Speakers or Mic to switch devices. Use - / + to pick which X32 channels your mic goes into.", 44, 288, kMuted);
            SDL_Rect ch_box{726, 308, 142, 38};
            fill_rect(ren, ch_box, kCard2);
            draw_rect(ren, ch_box, kAmber);
            std::string ch_txt = format_ch_pair(cfg.audio_in_ch);
            int cw = 0, chh = 0;
            if (f_bold) TTF_SizeUTF8(f_bold, ch_txt.c_str(), &cw, &chh);
            draw_text(ren, f_bold, ch_txt, ch_box.x + (ch_box.w - cw) / 2,
                      ch_box.y + (ch_box.h - chh) / 2, kAmber);

            // STEP 3 card
            SDL_Rect c3{24, 378, kWinW - 48, 116};
            fill_rect(ren, c3, kPanel);
            draw_rect(ren, c3, ready ? kGreen : kBorder);
            draw_text(ren, f_big, "Step 3  —  Start the X32!", 44, 390, kText);
            // Tiny checklist pills on the right of Step 3
            fill_rect(ren, {724, 412, 10, 10}, emu_ok ? kGreen : kRed);
            draw_text(ren, f_sm, emu_ok ? "Emulator installed" : "Emulator missing (check Advanced)", 742, 409, emu_ok ? kText : kRed);
            fill_rect(ren, {724, 434, 10, 10}, (fw_ok || data_ok) ? kGreen : kAmber);
            draw_text(ren, f_sm, (fw_ok || data_ok) ? "Firmware ready" : "Pick firmware in Step 1", 742, 431, (fw_ok || data_ok) ? kText : kAmber);
            fill_rect(ren, {724, 456, 10, 10}, kGreen);
            draw_text(ren, f_sm, "First-time setup is automatic!", 742, 453, kMuted);

            for (auto& b : btns_easy) draw_button(b);
            draw_text(ren, f_ui, tail_fit_text(f_ui, status_msg, kWinW - 56), 28, 514, status_col, kWinW - 56);
        } else {
            SDL_Rect card{24, 108, kWinW - 48, 390};
            fill_rect(ren, card, kPanel);
            draw_rect(ren, card, kBorder);

            if (tab == 1) {
                draw_text(ren, f_h2, "HOST AUDIO & INPUT CHANNEL ROUTING", 36, 118, kMuted);
                draw_text(ren, f_ui, "Route Input To:", 36, 270, kText);
                SDL_Rect badge{236, 264, 106, 30};
                fill_rect(ren, badge, kFieldBg);
                draw_rect(ren, badge, kAmber);
                draw_text(ren, f_bold, format_ch_pair(cfg.audio_in_ch), badge.x + 20, badge.y + 7, kAmber);
                draw_text(ren, f_sm, "Host L/R (and WAV input) starts at this X32 channel.", 402, 271, kMuted);
                draw_text(ren, f_sm, "Use the X32 console Routing screen for internal bus, output, and AES50 patching.", 36, 468, kMuted);
            } else {
                draw_text(ren, f_h2, "EMULATOR EXECUTABLES (ADVANCED)", 36, 120, kMuted);
                draw_text(ren, f_h2, "FIRMWARE, SD IMAGE & ARM ELF FILES", 36, 262, kAmber);
                for (auto& t : toggles_tab2) {
                    SDL_Rect box{t.rect.x, t.rect.y + 3, 18, 18};
                    fill_rect(ren, box, *t.value ? kAmber : kFieldBg);
                    draw_rect(ren, box, *t.value ? kAmber : kBorder);
                    if (*t.value) draw_text(ren, f_bold, "X", box.x + 4, box.y + 1, kAmberText);
                    draw_text(ren, f_ui, t.label, t.rect.x + 26, t.rect.y + 3, kText);
                }
            }

            for (std::size_t i = 0; i < active_fields.size(); ++i) {
                const auto& f = active_fields[i];
                int lx = (f.rect.x == 190) ? 36 : (f.rect.x - 108);
                if (f.check_file) {
                    bool ok = is_file(*f.value);
                    SDL_Color dot = ok ? kGreen : (f.optional ? kMuted : kRed);
                    fill_rect(ren, {lx, f.rect.y + 11, 8, 8}, dot);
                    lx += 14;
                }
                draw_text(ren, f_ui, f.label, lx, f.rect.y + 7, kText);
                bool focused = (static_cast<int>(i) == active_field);
                fill_rect(ren, f.rect, kFieldBg);
                draw_rect(ren, f.rect, focused ? kAmber : kBorder);
                std::string shown = tail_fit_text(f_ui, *f.value, f.rect.w - 16);
                draw_text(ren, f_ui, shown, f.rect.x + 8, f.rect.y + 7, kText, f.rect.w - 16);
            }

            for (auto& b : active_btns) draw_button(b);
            for (auto& b : action_btns) draw_button(b);
            draw_text(ren, f_sm, tail_fit_text(f_sm, status_msg, kWinW - 554), 524, 526, status_col, kWinW - 554);
        }

        // Log box (clean dark console at bottom)
        SDL_Rect log_box{24, 562, kWinW - 48, kWinH - 578};
        fill_rect(ren, log_box, {10, 13, 17, 255});
        draw_rect(ren, log_box, kBorder);
        std::vector<std::string> lines;
        std::size_t pos = 0;
        while (pos < log_text.size()) {
            std::size_t nl = log_text.find('\n', pos);
            if (nl == std::string::npos) { lines.push_back(log_text.substr(pos)); break; }
            lines.push_back(log_text.substr(pos, nl - pos));
            pos = nl + 1;
        }
        std::size_t start_line = lines.size() > 8 ? lines.size() - 8 : 0;
        int ly = log_box.y + 9;
        for (std::size_t i = start_line; i < lines.size() && ly + 15 < log_box.y + log_box.h; ++i) {
            draw_text(ren, f_sm, lines[i], log_box.x + 10, ly, {184, 196, 214, 255}, log_box.w - 20);
            ly += 16;
        }

        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }

    stack.stop();
    SDL_StopTextInput();
    if (f_title) TTF_CloseFont(f_title);
    if (f_big) TTF_CloseFont(f_big);
    if (f_h2) TTF_CloseFont(f_h2);
    if (f_ui) TTF_CloseFont(f_ui);
    if (f_bold) TTF_CloseFont(f_bold);
    if (f_sm) TTF_CloseFont(f_sm);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
