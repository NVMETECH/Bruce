#include "BW16FlashMenu.h"
#include <core/configPins.h>
#include <core/display.h>
#include <core/settings.h>
#include <core/mykeyboard.h>
#include <core/sd_functions.h>
#include <core/utils.h>
#include <modules/bw16flash/BW16Flash.h>

// Menu untuk fitur BW16 Flasher (port dari proyek bw16-programmer).
// File .bin dipilih lewat file-picker Bruce (SD atau LittleFS, sama seperti
// menu lain). Untuk upload file lewat WiFi, pakai Web UI bawaan Bruce
// (Connect > Web UI) untuk taruh file .bin ke SD/LittleFS, baru pilih di
// sini.

static String fwPath;
static size_t fwSize = 0;

void BW16FlashMenu::drawIcon(float scale) {
    clearIconArea();
    int x = iconCenterX;
    int y = iconCenterY;
    tft.setTextSize(scale * 1.6);
    tft.setTextColor(bruceConfig.priColor);
    tft.drawCentreString("FLASH", x, y - (8 * scale), 1);
    tft.setTextSize(max(1.0f, scale * 0.9f));
    tft.drawCentreString("BW16", x, y + (10 * scale), 1);
}

void BW16FlashMenu::toggleBoot() {
    withBoot = !withBoot;
    optionsMenu();
}
void BW16FlashMenu::toggleVerify() {
    withVerify = !withVerify;
    optionsMenu();
}

void BW16FlashMenu::chooseBaud() {
    std::vector<Option> opts = {
        {"115200",  [&]() { baud = 115200; }},
        {"460800",  [&]() { baud = 460800; }},
        {"921600",  [&]() { baud = 921600; }},
        {"1500000", [&]() { baud = 1500000;}},
    };
    loopOptions(opts, MENU_TYPE_SUBMENU, "Baud Flash");
    optionsMenu();
}

void BW16FlashMenu::chooseAddr() {
    String s = hex_keyboard(String(addr, HEX), 8, "Alamat tulis (hex, mis. 6000):");
    if (s.length()) addr = strtoul(s.c_str(), nullptr, 16);
    optionsMenu();
}

// Pilih satu nomor GPIO dari daftar (-1 = tidak dipakai). Mengembalikan pilihan, atau nilai lama kalau dibatalkan.
int BW16FlashMenu::pickPin(const String &title, int current) {
    int sel = current;
    std::vector<Option> opts;
    for (int i = -1; i <= (int)GPIO_NUM_MAX; i++) {
        opts.push_back({String(i), [i, &sel]() { sel = i; }});
    }
    loopOptions(opts, MENU_TYPE_SUBMENU, title.c_str(), current + 1, false);
    return sel;
}

// Atur pin RST + DL(PA7) sendiri; disimpan ke file config pin Bruce (bruce pins config).
void BW16FlashMenu::pinsMenu() {
    int rst = bruceConfigPins.bw16flash_bus.rst;
    int dl = bruceConfigPins.bw16flash_bus.dl;
    bool done = false;
    while (!done) {
        std::vector<Option> opts = {
            {"RST = " + String(rst), [&]() { rst = pickPin("Pin RST (ke RST/EN BW16)", rst); }},
            {"DL  = " + String(dl),  [&]() { dl = pickPin("Pin DL (ke PA7 BW16)", dl); }      },
            {"Simpan",
             [&]() {
                 if (rst >= 0 && rst == dl) {
                     displayError("RST dan DL tidak boleh sama", true);
                     return;
                 }
                 bruceConfigPins.setBW16FlashPins(BruceConfigPins::BW16FlashPins(rst, dl));
                 displaySuccess("Pin tersimpan", true);
                 done = true;
             }                                                                                },
            {"Kembali",              [&]() { done = true; }                                   },
        };
        loopOptions(opts, MENU_TYPE_SUBMENU, "Pin RST/DL");
    }
    optionsMenu();
}

void BW16FlashMenu::runDiag() {
    drawMainBorderWithTitle("Tes koneksi BW16");
    tft.setTextSize(FM);
    tft.drawCentreString("Menguji...", tftWidth / 2, tftHeight / 2 - 10, 1);
    bw16flash.begin([&](const String &s) { log_i("%s", s.c_str()); });
    if (!bw16flash.isReady()) {
        displayError(bw16flash.err.isEmpty() ? "Pin belum di-set" : bw16flash.err, true);
        bw16flash.end();
        return;
    }
    String r = bw16flash.diagnose();
    bw16flash.resetBoard();
    bw16flash.end();
    displaySuccess(r, true);
}

void BW16FlashMenu::runFlash() {
    FS *fs = nullptr;
    if (!getFsStorage(fs) || fs == nullptr) return;

    fwPath = loopSD(*fs, true, "bin", "/");
    if (fwPath.isEmpty()) return;

    File f = fs->open(fwPath, "r");
    if (!f) {
        displayError("Gagal buka file");
        return;
    }
    fwSize = f.size();
    f.close();

    drawMainBorderWithTitle("BW16 Flasher");
    tft.setTextSize(FM);
    tft.drawCentreString("Menyiapkan...", tftWidth / 2, tftHeight / 2 - 10, 1);

    bw16flash.begin([&](const String &s) { log_i("%s", s.c_str()); });
    if (!bw16flash.isReady()) {
        displayError(bw16flash.err.isEmpty() ? "Pin belum di-set" : bw16flash.err, true);
        bw16flash.end();
        return;
    }

    BW16FlashSrc src;
    src.fs = fs;
    src.path = fwPath;
    src.len = fwSize;

    size_t total = ((fwSize + 4095) / 4096) * 4096 + fwSize * (withVerify ? 2 : 1);
    if (withBoot) total += (4500 + 4456) * (withVerify ? 3 : 2); // perkiraan kasar utk progress bar
    size_t done = 0;

    bool ok = bw16flash.flashAll(baud, withBoot, withVerify, addr, src, [&](size_t n) {
        done += n;
        progressHandler((int)min<size_t>(100, done * 100 / total), 100, "Flashing BW16...");
    });

    bw16flash.resetBoard();
    bw16flash.end();

    if (ok) displaySuccess("Selesai! Board di-reset.", true);
    else displayError("Gagal: " + bw16flash.err, true);
}

void BW16FlashMenu::optionsMenu() {
    options.clear();
    options = {
        {"Pilih & Flash .bin", [this]() { runFlash(); }                                   },
        {"Tes koneksi",        [this]() { runDiag(); }                                    },
        {String(withBoot ? "[x]" : "[ ]") + " Sertakan bootloader", [this]() { toggleBoot(); }},
        {String(withVerify ? "[x]" : "[ ]") + " Verifikasi",        [this]() { toggleVerify(); }},
        {"Baud: " + String(baud),                                   [this]() { chooseBaud(); }},
        {"Alamat: 0x" + String(addr, HEX),                          [this]() { chooseAddr(); }},
        {"Pin RST/DL (" + String(bruceConfigPins.bw16flash_bus.rst) + "/" +
             String(bruceConfigPins.bw16flash_bus.dl) + ")",
         [this]() { pinsMenu(); }                                                                },
        {"Pin UART TX/RX", [this]() {
             setUARTPinsMenu(bruceConfigPins.uart_bus);
             optionsMenu();
         }                                                                                       },
    };
    addOptionToMainMenu();
    loopOptions(options, MENU_TYPE_SUBMENU, "BW16 Flasher");
}
