#import <Cocoa/Cocoa.h>
#include <algorithm>
#include "launcher/launcher_core.h"

using namespace x32::launcher;

@interface LauncherDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate> {
    Config cfg_;
    fs::path exe_dir_;
    EmulatorStack stack_;
    NSTimer* timer_;
    NSWindow* window_;

    NSTextField* tfEmu_;
    NSTextField* tfPanel_;
    NSTextField* tfQemu_;
    NSTextField* tfFw_;
    NSTextField* tfSd_;
    NSTextField* tfElf_;
    NSPopUpButton* popIn_;
    NSPopUpButton* popOut_;
    NSPopUpButton* popTap_;
    NSTextField* tfInDev_;
    NSTextField* tfOutDev_;
    NSTextField* tfInCh_;
    NSTextField* tfToneCh_;
    NSTextField* tfToneFreq_;
    NSTextField* tfWavIn_;
    NSTextField* tfWavOut_;
    NSTextField* tfVnc_;
    NSTextField* tfOsc_;
    NSPopUpButton* popCard_;
    NSButton* chkPanel_;
    NSButton* chkXusb_;
    NSButton* chkSnap_;
    NSButton* btnLaunch_;
    NSButton* btnStop_;
    NSTextField* lblStatus_;
    NSTextView* tvLog_;
}
@end

static NSString* ns(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

@implementation LauncherDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)note {
    (void)note;
    exe_dir_ = get_exe_dir(nullptr);
    load_config(cfg_);
    auto_detect(cfg_, exe_dir_);
    save_config(cfg_);

    NSRect frame = NSMakeRect(0, 0, 820, 700);
    window_ = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    [window_ setTitle:@"X32 Emulator Launcher"];
    [window_ setDelegate:self];
    [window_ center];

    NSView* cv = [window_ contentView];
    CGFloat y = 656;

    auto addLabel = ^(NSString* text, CGFloat x, CGFloat yy, CGFloat w, BOOL bold) {
        NSTextField* l = [[NSTextField alloc] initWithFrame:NSMakeRect(x, yy, w, 20)];
        [l setStringValue:text];
        [l setBezeled:NO];
        [l setDrawsBackground:NO];
        [l setEditable:NO];
        [l setSelectable:NO];
        [l setFont:bold ? [NSFont boldSystemFontOfSize:13] : [NSFont systemFontOfSize:12]];
        [cv addSubview:l];
        return l;
    };

    auto addField = ^(CGFloat x, CGFloat yy, CGFloat w, const std::string& val) {
        NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(x, yy, w, 22)];
        [f setStringValue:ns(val)];
        [cv addSubview:f];
        return f;
    };

    auto addBtn = ^(NSString* title, CGFloat x, CGFloat yy, CGFloat w, SEL action, NSInteger tag) {
        NSButton* b = [[NSButton alloc] initWithFrame:NSMakeRect(x, yy, w, 26)];
        [b setTitle:title];
        [b setBezelStyle:NSBezelStyleRounded];
        [b setTarget:self];
        [b setAction:action];
        [b setTag:tag];
        [cv addSubview:b];
        return b;
    };

    addLabel(@"X32 Emulator Launcher (macOS)", 20, y, 360, YES);
    addBtn(@"Download Firmware", 630, y - 4, 170, @selector(onDownload:), 0);
    y -= 36;

    addLabel(@"x32emu", 20, y, 130, NO);
    tfEmu_ = addField(155, y, 540, cfg_.x32emu_path);
    addBtn(@"Browse", 705, y - 3, 95, @selector(onBrowse:), 1);
    y -= 30;

    addLabel(@"x32panel", 20, y, 130, NO);
    tfPanel_ = addField(155, y, 540, cfg_.x32panel_path);
    addBtn(@"Browse", 705, y - 3, 95, @selector(onBrowse:), 2);
    y -= 30;

    addLabel(@"qemu-system-arm", 20, y, 130, NO);
    tfQemu_ = addField(155, y, 540, cfg_.qemu_path);
    addBtn(@"Browse", 705, y - 3, 95, @selector(onBrowse:), 3);
    y -= 36;

    addLabel(@"Firmware (.update)", 20, y, 130, NO);
    tfFw_ = addField(155, y, 445, cfg_.firmware_path);
    addBtn(@"Browse", 608, y - 3, 90, @selector(onBrowse:), 4);
    addBtn(@"Verify", 705, y - 3, 95, @selector(onVerify:), 0);
    y -= 30;

    addLabel(@"SD Image (.img)", 20, y, 130, NO);
    tfSd_ = addField(155, y, 445, cfg_.sd_path);
    addBtn(@"Browse", 608, y - 3, 90, @selector(onBrowse:), 5);
    addBtn(@"Make SD", 705, y - 3, 95, @selector(onMakeSd:), 0);
    y -= 30;

    addLabel(@"ARM ELF", 20, y, 130, NO);
    tfElf_ = addField(155, y, 445, cfg_.elf_path);
    addBtn(@"Browse", 608, y - 3, 90, @selector(onBrowse:), 6);
    addBtn(@"Make ELF", 705, y - 3, 95, @selector(onMakeElf:), 0);
    y -= 36;

    addLabel(@"Input Backend", 20, y, 100, NO);
    popIn_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(120, y - 3, 120, 26) pullsDown:NO];
    [popIn_ addItemsWithTitles:@[@"auto", @"none", @"coreaudio", @"pulse"]];
    [popIn_ selectItemWithTitle:ns(cfg_.audio_in)];
    [cv addSubview:popIn_];

    addLabel(@"Output", 255, y, 55, NO);
    popOut_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(310, y - 3, 120, 26) pullsDown:NO];
    [popOut_ addItemsWithTitles:@[@"auto", @"none", @"coreaudio", @"pulse"]];
    [popOut_ selectItemWithTitle:ns(cfg_.audio_out)];
    [cv addSubview:popOut_];

    addLabel(@"Tap", 445, y, 35, NO);
    popTap_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(480, y - 3, 110, 26) pullsDown:NO];
    [popTap_ addItemsWithTitles:@[@"main", @"monitor"]];
    [popTap_ selectItemWithTitle:ns(cfg_.out_tap)];
    [cv addSubview:popTap_];

    addBtn(@"Prepare SD + ELF", 610, y - 3, 190, @selector(onPrepareBoth:), 0);
    y -= 34;

    addLabel(@"Input Device", 20, y, 130, NO);
    tfInDev_ = addField(155, y, 240, cfg_.audio_in_dev);
    addLabel(@"Output Device", 410, y, 95, NO);
    tfOutDev_ = addField(510, y, 290, cfg_.audio_out_dev);
    y -= 30;

    addLabel(@"Route In Ch (1-32)", 20, y, 130, NO);
    tfInCh_ = addField(155, y, 60, std::to_string(cfg_.audio_in_ch));
    addLabel(@"Tone Ch (0-40)", 230, y, 95, NO);
    tfToneCh_ = addField(330, y, 60, std::to_string(cfg_.tone_ch));
    addLabel(@"Tone Hz", 405, y, 55, NO);
    tfToneFreq_ = addField(465, y, 80, std::to_string(static_cast<int>(cfg_.tone_freq)));
    addBtn(@"Scan Devices", 610, y - 3, 190, @selector(onScanAudio:), 0);
    y -= 30;

    addLabel(@"WAV Input", 20, y, 130, NO);
    tfWavIn_ = addField(155, y, 540, cfg_.wav_in);
    addBtn(@"Browse", 705, y - 3, 95, @selector(onBrowse:), 7);
    y -= 30;

    addLabel(@"WAV Output", 20, y, 130, NO);
    tfWavOut_ = addField(155, y, 540, cfg_.wav_out);
    addBtn(@"Browse", 705, y - 3, 95, @selector(onBrowse:), 8);
    y -= 30;

    addLabel(@"VNC", 20, y, 40, NO);
    tfVnc_ = addField(65, y, 130, cfg_.vnc);
    addLabel(@"OSC Port", 210, y, 65, NO);
    tfOsc_ = addField(280, y, 75, std::to_string(cfg_.osc_port));

    chkPanel_ = [[NSButton alloc] initWithFrame:NSMakeRect(370, y, 130, 22)];
    [chkPanel_ setButtonType:NSButtonTypeSwitch];
    [chkPanel_ setTitle:@"Launch x32panel"];
    [chkPanel_ setState:cfg_.launch_panel ? NSControlStateValueOn : NSControlStateValueOff];
    [cv addSubview:chkPanel_];

    chkXusb_ = [[NSButton alloc] initWithFrame:NSMakeRect(505, y, 145, 22)];
    [chkXusb_ setButtonType:NSButtonTypeSwitch];
    [chkXusb_ setTitle:@"Host USB Audio"];
    [chkXusb_ setState:cfg_.xusb ? NSControlStateValueOn : NSControlStateValueOff];
    [cv addSubview:chkXusb_];

    chkSnap_ = [[NSButton alloc] initWithFrame:NSMakeRect(655, y, 145, 22)];
    [chkSnap_ setButtonType:NSButtonTypeSwitch];
    [chkSnap_ setTitle:@"Snapshot SD"];
    [chkSnap_ setState:cfg_.snapshot ? NSControlStateValueOn : NSControlStateValueOff];
    [cv addSubview:chkSnap_];
    y -= 30;

    addLabel(@"Expansion Card", 20, y, 130, NO);
    popCard_ = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(155, y - 3, 290, 26) pullsDown:NO];
    NSInteger cardIdx = 0;
    const std::string curCard = cfg_.card_id.empty() ? std::string(kExpansionCards[0].id) : cfg_.card_id;
    for (std::size_t i = 0; i < kExpansionCardCount; ++i) {
        [popCard_ addItemWithTitle:ns(kExpansionCards[i].label)];
        if (curCard == kExpansionCards[i].id) cardIdx = static_cast<NSInteger>(i);
    }
    [popCard_ selectItemAtIndex:cardIdx];
    [cv addSubview:popCard_];
    y -= 36;

    btnLaunch_ = addBtn(@"Launch X32 Emulator", 20, y, 200, @selector(onLaunch:), 0);
    btnStop_ = addBtn(@"Stop", 230, y, 100, @selector(onStop:), 0);
    [btnStop_ setEnabled:NO];
    addBtn(@"Auto-Detect", 340, y, 120, @selector(onDetect:), 0);
    addBtn(@"Save Settings", 470, y, 120, @selector(onSave:), 0);
    y -= 28;

    lblStatus_ = addLabel(@"Ready. No firmware is bundled — select X32_Firmware_4.13.update.", 20, y, 780, NO);
    CGFloat logH = std::max<CGFloat>(100, y - 28);

    NSScrollView* sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(20, 20, 780, logH)];
    [sv setHasVerticalScroller:YES];
    tvLog_ = [[NSTextView alloc] initWithFrame:[[sv contentView] bounds]];
    [tvLog_ setEditable:NO];
    [tvLog_ setFont:[NSFont userFixedPitchFontOfSize:11]];
    [sv setDocumentView:tvLog_];
    [cv addSubview:sv];

    timer_ = [NSTimer scheduledTimerWithTimeInterval:1.0 target:self selector:@selector(onTick:) userInfo:nil repeats:YES];
    [window_ makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)syncFromUi {
    cfg_.x32emu_path = [[tfEmu_ stringValue] UTF8String] ?: "";
    cfg_.x32panel_path = [[tfPanel_ stringValue] UTF8String] ?: "";
    cfg_.qemu_path = [[tfQemu_ stringValue] UTF8String] ?: "";
    cfg_.firmware_path = [[tfFw_ stringValue] UTF8String] ?: "";
    cfg_.sd_path = [[tfSd_ stringValue] UTF8String] ?: "";
    cfg_.elf_path = [[tfElf_ stringValue] UTF8String] ?: "";
    cfg_.audio_in = [popIn_ titleOfSelectedItem] ? [[popIn_ titleOfSelectedItem] UTF8String] : "auto";
    cfg_.audio_out = [popOut_ titleOfSelectedItem] ? [[popOut_ titleOfSelectedItem] UTF8String] : "auto";
    cfg_.out_tap = [popTap_ titleOfSelectedItem] ? [[popTap_ titleOfSelectedItem] UTF8String] : "main";
    cfg_.audio_in_dev = [[tfInDev_ stringValue] UTF8String] ?: "";
    cfg_.audio_out_dev = [[tfOutDev_ stringValue] UTF8String] ?: "";
    cfg_.audio_in_ch = std::clamp([tfInCh_ intValue], 1, 32);
    cfg_.tone_ch = std::clamp([tfToneCh_ intValue], 0, 40);
    cfg_.tone_freq = std::clamp([tfToneFreq_ doubleValue], 20.0, 20000.0);
    cfg_.wav_in = [[tfWavIn_ stringValue] UTF8String] ?: "";
    cfg_.wav_out = [[tfWavOut_ stringValue] UTF8String] ?: "";
    cfg_.vnc = [[tfVnc_ stringValue] UTF8String] ?: "127.0.0.1:32";
    cfg_.osc_port = std::clamp([tfOsc_ intValue], 1, 65535);
    cfg_.launch_panel = [chkPanel_ state] == NSControlStateValueOn;
    cfg_.xusb = [chkXusb_ state] == NSControlStateValueOn;
    cfg_.snapshot = [chkSnap_ state] == NSControlStateValueOn;
    NSInteger ci = [popCard_ indexOfSelectedItem];
    if (ci >= 0 && static_cast<std::size_t>(ci) < kExpansionCardCount) {
        cfg_.card_id = kExpansionCards[ci].id;
    }
}

- (void)syncToUi {
    [tfEmu_ setStringValue:ns(cfg_.x32emu_path)];
    [tfPanel_ setStringValue:ns(cfg_.x32panel_path)];
    [tfQemu_ setStringValue:ns(cfg_.qemu_path)];
    [tfFw_ setStringValue:ns(cfg_.firmware_path)];
    [tfSd_ setStringValue:ns(cfg_.sd_path)];
    [tfElf_ setStringValue:ns(cfg_.elf_path)];
}

- (void)onBrowse:(id)sender {
    NSOpenPanel* p = [NSOpenPanel openPanel];
    [p setCanChooseFiles:YES];
    [p setCanChooseDirectories:NO];
    if ([p runModal] == NSModalResponseOK) {
        NSString* path = [[p URL] path];
        switch ([sender tag]) {
            case 1: [tfEmu_ setStringValue:path]; break;
            case 2: [tfPanel_ setStringValue:path]; break;
            case 3: [tfQemu_ setStringValue:path]; break;
            case 4: {
                std::string chosen = [path UTF8String] ?: "";
                if (!chosen.empty() && chosen != cfg_.firmware_path) {
                    fs::path fw_p(chosen);
                    fs::path out_dir = fw_p.parent_path() / "x32-data";
                    std::string stem = fw_p.stem().string();
                    [tfSd_ setStringValue:ns((out_dir / (stem + "_sd.img")).string())];
                    [tfElf_ setStringValue:ns((out_dir / (stem + "_dcpapp.elf")).string())];
                }
                [tfFw_ setStringValue:path];
                break;
            }
            case 5: [tfSd_ setStringValue:path]; break;
            case 6: [tfElf_ setStringValue:path]; break;
            case 7: [tfWavIn_ setStringValue:path]; break;
            case 8: [tfWavOut_ setStringValue:path]; break;
        }
        [self syncFromUi];
        save_config(cfg_);
    }
}

- (void)runPrep:(const std::string&)mode {
    [self syncFromUi];
    std::string out, err;
    BOOL ok = prepare_firmware(mode, cfg_, out, err);
    [self syncToUi];
    [tvLog_ setString:ns(out.empty() ? err : out)];
    [lblStatus_ setStringValue:ns(ok ? "Done." : err)];
}

- (void)onVerify:(id)sender { (void)sender; [self runPrep:"verify"]; }
- (void)onMakeSd:(id)sender { (void)sender; [self runPrep:"sd"]; }
- (void)onMakeElf:(id)sender { (void)sender; [self runPrep:"elf"]; }
- (void)onPrepareBoth:(id)sender { (void)sender; [self runPrep:"both"]; }

- (void)onScanAudio:(id)sender {
    (void)sender;
    [self syncFromUi];
    AudioDevices d = scan_audio_devices(cfg_.x32emu_path);
    [tvLog_ setString:ns(d.raw)];
    [lblStatus_ setStringValue:ns("Found " + std::to_string(d.inputs.size()) + " inputs, " + std::to_string(d.outputs.size()) + " outputs.")];
}

- (void)onDownload:(id)sender { (void)sender; open_url(kBehringerFirmwareUrl); }
- (void)onDetect:(id)sender { (void)sender; auto_detect(cfg_, exe_dir_); [self syncToUi]; save_config(cfg_); }
- (void)onSave:(id)sender { (void)sender; [self syncFromUi]; save_config(cfg_); [lblStatus_ setStringValue:@"Settings saved."]; }

- (void)onLaunch:(id)sender {
    (void)sender;
    [self syncFromUi];
    save_config(cfg_);
    std::string err;
    if (stack_.start(cfg_, err)) {
        [self syncToUi];
        [lblStatus_ setStringValue:@"Running."];
        [btnLaunch_ setEnabled:NO];
        [btnStop_ setEnabled:YES];
    } else {
        [lblStatus_ setStringValue:ns(err)];
        [tvLog_ setString:ns(err)];
    }
}

- (void)onStop:(id)sender {
    (void)sender;
    stack_.stop();
    [lblStatus_ setStringValue:@"Stopped."];
    [btnLaunch_ setEnabled:YES];
    [btnStop_ setEnabled:NO];
}

- (void)onTick:(NSTimer*)t {
    (void)t;
    BOOL r = stack_.is_running();
    [btnLaunch_ setEnabled:!r];
    [btnStop_ setEnabled:r];
    if (r) {
        std::string tail = read_tail(stack_.log_path(), 8192);
        if (!tail.empty()) [tvLog_ setString:ns(tail)];
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app {
    (void)app;
    return YES;
}

- (void)applicationWillTerminate:(NSNotification*)note {
    (void)note;
    stack_.stop();
}

@end

int main(int argc, const char* argv[]) {
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        LauncherDelegate* del = [[LauncherDelegate alloc] init];
        [app setDelegate:del];
        [app run];
    }
    return 0;
}
