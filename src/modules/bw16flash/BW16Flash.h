#pragma once
// BW16Flash — flasher BW16 (RTL8720DN) lewat protokol ROM AmebaD (set baud 0x05,
// XMODEM 0x07, erase 0x17, read/verify 0x20, read-reg 0x31).
//
// Port dari proyek pribadi bw16-programmer (ESP32-S3, repo
// silentproject2025/bw16-programmer), yang aslinya jalan sebagai sketch
// mandiri + web UI + LittleFS. Di sini logikanya sama, tapi sumber file
// dibikin generik (FS *) supaya bisa baca dari SD ATAU LittleFS lewat
// file-picker Bruce (loopSD / getFsStorage), bukan cuma LittleFS.
//
// Wiring (3.3V semua, GND disambung):
//   ESP32 TX  -> BW16 PA8 (LOG_RX)
//   ESP32 RX  <- BW16 PA7 (LOG_TX)
//   ESP32 DL  -> BW16 PA7 (sama kabel dengan LOG_TX; penentu mode boot)
//   ESP32 RST -> BW16 RST/EN
// TX/RX pakai bruceConfigPins.uart_bus (sama seperti modul "BW16 5G" yang
// sudah ada). RST/DL pakai BW16_FLASH_RST_PIN / BW16_FLASH_DL_PIN (set di
// board .ini, default pin Cap-Bus "ADV 3" dan "ADV 4").

#include <Arduino.h>
#include <FS.h>
#include <functional>

// Sumber data: dari memori PROGMEM (bootloader bawaan) atau dari file FS (SD/LittleFS).
struct BW16FlashSrc {
    const uint8_t *mem = nullptr;
    FS *fs = nullptr;
    String path;
    size_t len = 0;
    size_t pos = 0;
    File fh;

    bool open();
    void rewind();
    size_t read(uint8_t *dst, size_t n);
    void close();
};

class BW16Flash {
public:
    using Prog = std::function<void(size_t)>;
    using Log = std::function<void(const String &)>;

    void begin(Log log);
    void end();

    String diagnose();    // tes koneksi: RX saat boot normal + ACK saat download mode
    void enterDownload(); // reset + segera tahan PA7 LOW = download mode
    void resetBoard();    // reset dengan PA7 HIGH = boot normal

    bool floader(uint32_t baud);       // kirim SRAM loader bawaan, siap erase/write/verify
    bool erase(uint32_t addr, size_t size, Prog p);
    bool write(uint32_t addr, BW16FlashSrc &src, Prog p);
    bool verify(uint32_t addr, BW16FlashSrc &src, Prog p);

    // Flash lengkap: opsional sertakan bootloader km0/km4 bawaan, lalu file user di addr.
    // Mengurus sendiri: floader -> (opsional erase+write+verify bootloader) -> erase+write(+verify) file.
    bool flashAll(
        uint32_t baud, bool withBoot, bool withVerify, uint32_t addr, BW16FlashSrc &userFile, Prog p
    );

    bool isReady() const { return rst_ >= 0 && dl_ >= 0; }
    String err;

private:
    HardwareSerial s_{1}; // UART1 khusus flasher (terpisah dari bw16Serial milik modul "BW16 5G")
    int rx_ = -1, tx_ = -1, rst_ = -1, dl_ = -1;
    uint32_t cur_ = 115200;
    bool i2cPaused_ = false; // true = sys_i2c dijeda karena pin UART flasher sama dengan SDA/SCL
    Log log_;

    void flushRx();
    bool waitByte(uint8_t c, uint32_t to);
    bool readN(uint8_t *b, size_t n, uint32_t to);
    bool cmd(const uint8_t *p, size_t n, uint8_t ack, uint32_t to);
    bool rdReg(uint32_t a, uint8_t out[4]);
    bool xmd(BW16FlashSrc &src, uint32_t off, Prog prog);
    bool setBaud(uint32_t b);
};

extern BW16Flash bw16flash;
