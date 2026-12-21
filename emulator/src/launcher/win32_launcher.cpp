#include "launcher/launcher_core.h"

#include <algorithm>
#include <cstdlib>
#include <string>

using namespace x32::launcher;

namespace {

enum ControlId {
    ID_EMU = 101, ID_PANEL, ID_QEMU, ID_FW, ID_SD, ID_ELF,
    ID_B_EMU, ID_B_PANEL, ID_B_QEMU, ID_B_FW, ID_B_SD, ID_B_ELF,
    ID_IN_BE, ID_OUT_BE, ID_TAP, ID_IN_DEV, ID_OUT_DEV, ID_IN_CH,
    ID_TONE_CH, ID_TONE_FREQ, ID_WAV_IN, ID_WAV_OUT, ID_B_WAVIN, ID_B_WAVOUT,
    ID_VNC, ID_OSC, ID_CHK_PANEL, ID_CHK_XUSB, ID_CHK_SNAP, ID_CARD,
    ID_VERIFY, ID_MK_SD, ID_MK_ELF, ID_PREP_BOTH,
    ID_SCAN, ID_DOWNLOAD, ID_DETECT, ID_SAVE, ID_LAUNCH, ID_STOP,
    ID_STATUS, ID_LOG
};

struct App {
    Config cfg;
    fs::path exe_dir;
    EmulatorStack stack;
    HWND hwnd = nullptr;
};

App g_app;

std::string get_text(int id) {
    HWND h = GetDlgItem(g_app.hwnd, id);
    if (!h) return "";
    int len = GetWindowTextLengthA(h);
    std::string s(static_cast<std::size_t>(len), '\0');
    GetWindowTextA(h, s.data(), len + 1);
    return s;
}

void set_text(int id, const std::string& s) {
    SetDlgItemTextA(g_app.hwnd, id, s.c_str());
}

void sync_from_ui() {
    g_app.cfg.x32emu_path = get_text(ID_EMU);
    g_app.cfg.x32panel_path = get_text(ID_PANEL);
    g_app.cfg.qemu_path = get_text(ID_QEMU);
    g_app.cfg.firmware_path = get_text(ID_FW);
    g_app.cfg.sd_path = get_text(ID_SD);
    g_app.cfg.elf_path = get_text(ID_ELF);
    g_app.cfg.audio_in = get_text(ID_IN_BE);
    g_app.cfg.audio_out = get_text(ID_OUT_BE);
    g_app.cfg.out_tap = get_text(ID_TAP);
    g_app.cfg.audio_in_dev = get_text(ID_IN_DEV);
    g_app.cfg.audio_out_dev = get_text(ID_OUT_DEV);
    g_app.cfg.audio_in_ch = std::clamp(std::atoi(get_text(ID_IN_CH).c_str()), 1, 32);
    g_app.cfg.tone_ch = std::clamp(std::atoi(get_text(ID_TONE_CH).c_str()), 0, 40);
    g_app.cfg.tone_freq = std::clamp(std::atof(get_text(ID_TONE_FREQ).c_str()), 20.0, 20000.0);
    g_app.cfg.wav_in = get_text(ID_WAV_IN);
    g_app.cfg.wav_out = get_text(ID_WAV_OUT);
    g_app.cfg.vnc = get_text(ID_VNC);
    g_app.cfg.osc_port = std::clamp(std::atoi(get_text(ID_OSC).c_str()), 1, 65535);
    g_app.cfg.launch_panel = (IsDlgButtonChecked(g_app.hwnd, ID_CHK_PANEL) == BST_CHECKED);
    g_app.cfg.xusb = (IsDlgButtonChecked(g_app.hwnd, ID_CHK_XUSB) == BST_CHECKED);
    g_app.cfg.snapshot = (IsDlgButtonChecked(g_app.hwnd, ID_CHK_SNAP) == BST_CHECKED);
    LRESULT ci = SendDlgItemMessageA(g_app.hwnd, ID_CARD, CB_GETCURSEL, 0, 0);
    if (ci >= 0 && static_cast<std::size_t>(ci) < kExpansionCardCount) {
        g_app.cfg.card_id = kExpansionCards[ci].id;
    }
}

void sync_to_ui() {
    set_text(ID_EMU, g_app.cfg.x32emu_path);
    set_text(ID_PANEL, g_app.cfg.x32panel_path);
    set_text(ID_QEMU, g_app.cfg.qemu_path);
    set_text(ID_FW, g_app.cfg.firmware_path);
    set_text(ID_SD, g_app.cfg.sd_path);
    set_text(ID_ELF, g_app.cfg.elf_path);
}

void add_ctrl(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExA(0, cls, text, style | WS_CHILD | WS_VISIBLE,
                             x, y, w, h, g_app.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleA(nullptr), nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
}

void build_ui(HWND hwnd) {
    g_app.hwnd = hwnd;
    int y = 14;
    add_ctrl("STATIC", "X32 Emulator Launcher (Windows) — No firmware bundled", 0, 14, y, 540, 20, 0);
    add_ctrl("BUTTON", "Download Firmware", BS_PUSHBUTTON, 610, y - 4, 170, 26, ID_DOWNLOAD);
    y += 30;

    auto row = [&](const char* lbl, int id, const std::string& val, int bid, const char* btxt) {
        add_ctrl("STATIC", lbl, 0, 14, y + 3, 130, 20, 0);
        add_ctrl("EDIT", val.c_str(), ES_AUTOHSCROLL | WS_BORDER, 150, y, 530, 24, id);
        add_ctrl("BUTTON", btxt, BS_PUSHBUTTON, 690, y, 90, 24, bid);
        y += 30;
    };

    row("x32emu.exe", ID_EMU, g_app.cfg.x32emu_path, ID_B_EMU, "Browse");
    row("x32panel.exe", ID_PANEL, g_app.cfg.x32panel_path, ID_B_PANEL, "Browse");
    row("qemu-system-arm.exe", ID_QEMU, g_app.cfg.qemu_path, ID_B_QEMU, "Browse");
    row("Firmware (.update)", ID_FW, g_app.cfg.firmware_path, ID_B_FW, "Browse");
    row("SD Image (.img)", ID_SD, g_app.cfg.sd_path, ID_B_SD, "Browse");
    row("ARM ELF", ID_ELF, g_app.cfg.elf_path, ID_B_ELF, "Browse");

    add_ctrl("BUTTON", "Verify .update", BS_PUSHBUTTON, 14, y, 120, 26, ID_VERIFY);
    add_ctrl("BUTTON", "Make SD", BS_PUSHBUTTON, 142, y, 100, 26, ID_MK_SD);
    add_ctrl("BUTTON", "Make ELF", BS_PUSHBUTTON, 250, y, 100, 26, ID_MK_ELF);
    add_ctrl("BUTTON", "Prepare SD + ELF", BS_PUSHBUTTON, 358, y, 150, 26, ID_PREP_BOTH);
    add_ctrl("BUTTON", "Auto-Detect", BS_PUSHBUTTON, 516, y, 110, 26, ID_DETECT);
    add_ctrl("BUTTON", "Scan Devices", BS_PUSHBUTTON, 634, y, 146, 26, ID_SCAN);
    y += 36;

    add_ctrl("STATIC", "In Backend", 0, 14, y + 3, 75, 20, 0);
    add_ctrl("EDIT", g_app.cfg.audio_in.c_str(), WS_BORDER, 92, y, 80, 24, ID_IN_BE);
    add_ctrl("STATIC", "Out", 0, 184, y + 3, 30, 20, 0);
    add_ctrl("EDIT", g_app.cfg.audio_out.c_str(), WS_BORDER, 218, y, 80, 24, ID_OUT_BE);
    add_ctrl("STATIC", "Tap", 0, 312, y + 3, 30, 20, 0);
    add_ctrl("EDIT", g_app.cfg.out_tap.c_str(), WS_BORDER, 346, y, 80, 24, ID_TAP);
    add_ctrl("STATIC", "In Ch (1-32)", 0, 440, y + 3, 80, 20, 0);
    add_ctrl("EDIT", std::to_string(g_app.cfg.audio_in_ch).c_str(), WS_BORDER, 524, y, 50, 24, ID_IN_CH);
    add_ctrl("STATIC", "Tone Ch/Hz", 0, 588, y + 3, 70, 20, 0);
    add_ctrl("EDIT", std::to_string(g_app.cfg.tone_ch).c_str(), WS_BORDER, 662, y, 42, 24, ID_TONE_CH);
    add_ctrl("EDIT", std::to_string(static_cast<int>(g_app.cfg.tone_freq)).c_str(), WS_BORDER, 710, y, 70, 24, ID_TONE_FREQ);
    y += 30;

    add_ctrl("STATIC", "Input Device", 0, 14, y + 3, 95, 20, 0);
    add_ctrl("EDIT", g_app.cfg.audio_in_dev.c_str(), ES_AUTOHSCROLL | WS_BORDER, 114, y, 270, 24, ID_IN_DEV);
    add_ctrl("STATIC", "Output Device", 0, 396, y + 3, 95, 20, 0);
    add_ctrl("EDIT", g_app.cfg.audio_out_dev.c_str(), ES_AUTOHSCROLL | WS_BORDER, 496, y, 284, 24, ID_OUT_DEV);
    y += 30;

    add_ctrl("STATIC", "WAV In", 0, 14, y + 3, 55, 20, 0);
    add_ctrl("EDIT", g_app.cfg.wav_in.c_str(), ES_AUTOHSCROLL | WS_BORDER, 72, y, 224, 24, ID_WAV_IN);
    add_ctrl("BUTTON", "Browse", BS_PUSHBUTTON, 302, y, 74, 24, ID_B_WAVIN);
    add_ctrl("STATIC", "WAV Out", 0, 392, y + 3, 58, 20, 0);
    add_ctrl("EDIT", g_app.cfg.wav_out.c_str(), ES_AUTOHSCROLL | WS_BORDER, 454, y, 246, 24, ID_WAV_OUT);
    add_ctrl("BUTTON", "Browse", BS_PUSHBUTTON, 706, y, 74, 24, ID_B_WAVOUT);
    y += 30;

    add_ctrl("STATIC", "VNC", 0, 14, y + 3, 35, 20, 0);
    add_ctrl("EDIT", g_app.cfg.vnc.c_str(), WS_BORDER, 52, y, 130, 24, ID_VNC);
    add_ctrl("STATIC", "OSC Port", 0, 196, y + 3, 60, 20, 0);
    add_ctrl("EDIT", std::to_string(g_app.cfg.osc_port).c_str(), WS_BORDER, 260, y, 70, 24, ID_OSC);
    add_ctrl("BUTTON", "Launch x32panel", BS_AUTOCHECKBOX, 352, y + 2, 130, 22, ID_CHK_PANEL);
    add_ctrl("BUTTON", "Host USB Audio", BS_AUTOCHECKBOX, 488, y + 2, 130, 22, ID_CHK_XUSB);
    add_ctrl("BUTTON", "Snapshot SD", BS_AUTOCHECKBOX, 624, y + 2, 120, 22, ID_CHK_SNAP);
    CheckDlgButton(hwnd, ID_CHK_PANEL, g_app.cfg.launch_panel ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, ID_CHK_XUSB, g_app.cfg.xusb ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, ID_CHK_SNAP, g_app.cfg.snapshot ? BST_CHECKED : BST_UNCHECKED);
    y += 30;
    add_ctrl("STATIC", "Expansion Card", 0, 14, y + 3, 100, 20, 0);
    HWND cbCard = add_ctrl("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL, 120, y, 280, 240, ID_CARD);
    int cardSel = 0;
    const std::string curCard = g_app.cfg.card_id.empty() ? std::string(kExpansionCards[0].id) : g_app.cfg.card_id;
    for (std::size_t i = 0; i < kExpansionCardCount; ++i) {
        SendMessageA(cbCard, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kExpansionCards[i].label));
        if (curCard == kExpansionCards[i].id) cardSel = static_cast<int>(i);
    }
    SendMessageA(cbCard, CB_SETCURSEL, static_cast<WPARAM>(cardSel), 0);
    y += 32;

    add_ctrl("BUTTON", "Launch X32 Emulator", BS_DEFPUSHBUTTON, 14, y, 190, 34, ID_LAUNCH);
    add_ctrl("BUTTON", "Stop", BS_PUSHBUTTON, 214, y, 90, 34, ID_STOP);
    add_ctrl("BUTTON", "Save Settings", BS_PUSHBUTTON, 314, y, 120, 34, ID_SAVE);
    add_ctrl("STATIC", "Ready.", 0, 448, y + 9, 330, 20, ID_STATUS);
    EnableWindow(GetDlgItem(hwnd, ID_STOP), FALSE);
    y += 44;

    add_ctrl("EDIT", "Ready.", ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL | WS_BORDER,
             14, y, 766, 200, ID_LOG);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            build_ui(hwnd);
            SetTimer(hwnd, 1, 1000, nullptr);
            return 0;
        case WM_TIMER: {
            bool r = g_app.stack.is_running();
            EnableWindow(GetDlgItem(hwnd, ID_LAUNCH), !r);
            EnableWindow(GetDlgItem(hwnd, ID_STOP), r);
            if (r) set_text(ID_LOG, read_tail(g_app.stack.log_path(), 8192));
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            std::string err, out;
            auto browse = [&](int eid, const char* flt) {
                std::string chosen = open_file_dialog(flt, get_text(eid), err);
                if (!chosen.empty()) { set_text(eid, chosen); sync_from_ui(); save_config(g_app.cfg); }
            };
            switch (id) {
                case ID_B_EMU: browse(ID_EMU, "exe"); break;
                case ID_B_PANEL: browse(ID_PANEL, "exe"); break;
                case ID_B_QEMU: browse(ID_QEMU, "exe"); break;
                case ID_B_FW: {
                    std::string chosen = open_file_dialog("update", get_text(ID_FW), err);
                    if (!chosen.empty()) {
                        if (chosen != g_app.cfg.firmware_path) {
                            fs::path fw_p(chosen);
                            fs::path out_dir = fw_p.parent_path() / "x32-data";
                            std::string stem = fw_p.stem().string();
                            set_text(ID_SD, (out_dir / (stem + "_sd.img")).string());
                            set_text(ID_ELF, (out_dir / (stem + "_dcpapp.elf")).string());
                        }
                        set_text(ID_FW, chosen);
                        sync_from_ui();
                        save_config(g_app.cfg);
                    }
                    break;
                }
                case ID_B_SD: browse(ID_SD, "img"); break;
                case ID_B_ELF: browse(ID_ELF, "elf"); break;
                case ID_B_WAVIN: browse(ID_WAV_IN, "wav"); break;
                case ID_B_WAVOUT: browse(ID_WAV_OUT, "wav"); break;
                case ID_DOWNLOAD: open_url(kBehringerFirmwareUrl); break;
                case ID_DETECT: auto_detect(g_app.cfg, g_app.exe_dir); sync_to_ui(); save_config(g_app.cfg); break;
                case ID_SAVE: sync_from_ui(); save_config(g_app.cfg); set_text(ID_STATUS, "Saved."); break;
                case ID_VERIFY: case ID_MK_SD: case ID_MK_ELF: case ID_PREP_BOTH: {
                    sync_from_ui();
                    const char* mode = (id == ID_VERIFY) ? "verify" : (id == ID_MK_SD) ? "sd" : (id == ID_MK_ELF) ? "elf" : "both";
                    bool ok = prepare_firmware(mode, g_app.cfg, out, err);
                    sync_to_ui();
                    set_text(ID_LOG, out.empty() ? err : out);
                    set_text(ID_STATUS, ok ? "Done." : err);
                    break;
                }
                case ID_SCAN: {
                    sync_from_ui();
                    AudioDevices d = scan_audio_devices(g_app.cfg.x32emu_path);
                    set_text(ID_LOG, d.raw);
                    set_text(ID_STATUS, "Found " + std::to_string(d.inputs.size()) + " in / " + std::to_string(d.outputs.size()) + " out.");
                    break;
                }
                case ID_LAUNCH:
                    sync_from_ui();
                    save_config(g_app.cfg);
                    if (g_app.stack.start(g_app.cfg, err)) {
                        sync_to_ui();
                        set_text(ID_STATUS, "Running.");
                        EnableWindow(GetDlgItem(hwnd, ID_LAUNCH), FALSE);
                        EnableWindow(GetDlgItem(hwnd, ID_STOP), TRUE);
                    } else {
                        set_text(ID_STATUS, err);
                        set_text(ID_LOG, err);
                    }
                    break;
                case ID_STOP:
                    g_app.stack.stop();
                    set_text(ID_STATUS, "Stopped.");
                    EnableWindow(GetDlgItem(hwnd, ID_LAUNCH), TRUE);
                    EnableWindow(GetDlgItem(hwnd, ID_STOP), FALSE);
                    break;
            }
            return 0;
        }
        case WM_DESTROY:
            g_app.stack.stop();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int show) {
    g_app.exe_dir = get_exe_dir(nullptr);
    load_config(g_app.cfg);
    auto_detect(g_app.cfg, g_app.exe_dir);
    save_config(g_app.cfg);

    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "X32LauncherWnd";
    RegisterClassA(&wc);

    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "X32 Emulator Launcher",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 810, 680,
                                nullptr, nullptr, hInst, nullptr);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return 0;
}
