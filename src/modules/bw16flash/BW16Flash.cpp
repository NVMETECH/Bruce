#include "BW16Flash.h"
#include "bw16flash_bootdata.h"
#include <Wire.h>
#include <core/bus_HAL.h>
#include <core/configPins.h>
#include <globals.h>

// ---------------------------------------------------------------------------
// Port dari bw16-programmer/src/bw16.cpp. Protokol ROM AmebaD asli (bukan
// protokol "BRUCE:<CMD>" punya modul src/modules/bw16 yang lain).
// ---------------------------------------------------------------------------

#ifndef BW16_FLASH_RST_PIN
#define BW16_FLASH_RST_PIN -1
#endif
#ifndef BW16_FLASH_DL_PIN
#define BW16_FLASH_DL_PIN -1
#endif

static const uint8_t ACK = 0x06, NAK = 0x15;
static const uint32_t BAUDS[] = {115200, 128000,  153600,  230400,  380400,  460800,
                                  500000, 921600,  1000000, 1382400, 1444400, 1500000};
static const uint32_t T_RST_LOW = 50, T_DL_HOLD = 50, T_AFTER = 100;

BW16Flash bw16flash;

/* ---------- BW16FlashSrc ---------- */
bool BW16FlashSrc::open() {
    pos = 0;
    if (mem) return true;
    if (!fs) return false;
    fh = fs->open(path, "r");
    if (!fh) return false;
    len = fh.size();
    return true;
}
void BW16FlashSrc::rewind() {
    pos = 0;
    if (fh) fh.seek(0);
}
size_t BW16FlashSrc::read(uint8_t *dst, size_t n) {
    if (pos >= len) return 0;
    if (n > len - pos) n = len - pos;
    if (mem) memcpy_P(dst, mem + pos, n);
    else n = fh.read(dst, n);
    pos += n;
    return n;
}
void BW16FlashSrc::close() {
    if (fh) fh.close();
}

/* ---------- low level ---------- */
void BW16Flash::begin(Log log) {
    log_ = log;
    err = "";
    rst_ = bruceConfigPins.bw16flash_bus.rst; // diatur dari menu BW16 Flasher > Pin RST/DL
    dl_ = bruceConfigPins.bw16flash_bus.dl;
    rx_ = bruceConfigPins.uart_bus.rx;
    tx_ = bruceConfigPins.uart_bus.tx;

    if (rst_ < 0 || dl_ < 0) {
        err = "Pin RST/DL belum di-set (menu BW16 Flasher > Pin RST/DL)";
        return;
    }
    if (rx_ < 0 || tx_ < 0) {
        err = "Pin UART belum di-set (menu Config > Pins > UART)";
        return;
    }

    // Pin UART bentrok dengan I2C sistem (mis. Smoochiee: SDA 47 / SCL 48 ke PMIC)? Jeda polling
    // baterai dan lepas Wire dulu, supaya UART ke BW16 tidak bertabrakan dengan trafik I2C.
    {
        const auto &si = bruceConfigPins.sys_i2c;
        bool clash = (rx_ == si.sda || rx_ == si.scl || tx_ == si.sda || tx_ == si.scl);
        if (clash) {
            sysI2CPollingPaused = true;
            delay(20); // beri waktu transaksi I2C yang sedang jalan selesai
            getSysI2CBus()->end();
            i2cPaused_ = true;
        }
    }

    pinMode(dl_, INPUT); // high-Z: PA7 juga LOG_TX BW16, jangan di-drive saat UART jalan
    pinMode(rst_, OUTPUT);
    digitalWrite(rst_, HIGH);
    s_.setRxBufferSize(4096);
    s_.begin(115200, SERIAL_8N1, rx_, tx_);
    cur_ = 115200;
}

void BW16Flash::end() {
    s_.end();
    if (i2cPaused_) {
        // kembalikan I2C sistem ke SDA/SCL-nya dan lanjutkan polling baterai
        getSysI2CBus()->begin(bruceConfigPins.sys_i2c.sda, bruceConfigPins.sys_i2c.scl);
        sysI2CPollingPaused = false;
        i2cPaused_ = false;
    }
    if (rst_ >= 0) pinMode(rst_, INPUT);
    if (dl_ >= 0) pinMode(dl_, INPUT);
}

void BW16Flash::flushRx() {
    while (s_.available()) s_.read();
}

bool BW16Flash::waitByte(uint8_t c, uint32_t to) {
    uint32_t t = millis();
    for (;;) {
        while (s_.available())
            if ((uint8_t)s_.read() == c) return true;
        if (millis() - t > to) return false;
        delay(1);
    }
}
bool BW16Flash::readN(uint8_t *b, size_t n, uint32_t to) {
    uint32_t t = millis();
    size_t got = 0;
    while (got < n) {
        if (s_.available()) {
            b[got++] = s_.read();
            continue;
        }
        if (millis() - t > to) return false;
        delay(1);
    }
    return true;
}
bool BW16Flash::cmd(const uint8_t *p, size_t n, uint8_t ack, uint32_t to) {
    flushRx();
    s_.write(p, n);
    s_.flush();
    return waitByte(ack, to);
}

/* ---------- reset / download mode ---------- */
void BW16Flash::enterDownload() {
    pinMode(dl_, OUTPUT);
    digitalWrite(dl_, HIGH);
    digitalWrite(rst_, LOW);
    delay(T_RST_LOW);
    digitalWrite(dl_, LOW);
    digitalWrite(rst_, HIGH);
    delay(T_DL_HOLD);
    digitalWrite(dl_, HIGH);
    pinMode(dl_, INPUT); // lepas PA7 supaya LOG_TX BW16 bebas kirim data
    delay(T_AFTER);
    flushRx();
}
void BW16Flash::resetBoard() {
    pinMode(dl_, OUTPUT);
    digitalWrite(dl_, HIGH); // PA7 HIGH saat reset = boot normal
    digitalWrite(rst_, LOW);
    delay(100);
    digitalWrite(rst_, HIGH);
    delay(50);
    pinMode(dl_, INPUT);
}

String BW16Flash::diagnose() {
    auto countRx = [&](uint32_t ms) {
        size_t n = 0;
        uint32_t t = millis();
        while (millis() - t < ms) {
            while (s_.available()) {
                s_.read();
                n++;
            }
            delay(5);
        }
        return n;
    };
    // 1) boot normal (PA7 HIGH): BW16 harus mengirim log boot ke RX kita
    flushRx();
    resetBoard();
    size_t nNormal = countRx(1500);
    // 2) download mode, lalu kirim CMD_XMD (0x07) dan tunggu ACK
    enterDownload();
    size_t nDl = countRx(200);
    uint8_t one = 7;
    bool ack = cmd(&one, 1, ACK, 2000);
    String r = "RX boot normal: " + String((unsigned)nNormal) + "B\n";
    r += "RX di DL mode: " + String((unsigned)nDl) + "B\n";
    r += String("ACK XMD: ") + (ack ? "YA" : "TIDAK") + "\n";
    r += "RST=" + String(rst_) + " DL=" + String(dl_) + " RX=" + String(rx_) + " TX=" + String(tx_);
    return r;
}

/* ---------- protokol AmebaD ---------- */
bool BW16Flash::setBaud(uint32_t b) {
    if (cur_ == b) return true;
    uint8_t x = 0x0D;
    for (uint32_t e : BAUDS) {
        if (e >= b) {
            b = e;
            break;
        }
        x++;
    }
    uint8_t c[2] = {5, x};
    if (!cmd(c, 2, ACK, 2000)) {
        err = "set baud tidak di-ACK";
        return false;
    }
    s_.end();
    s_.setRxBufferSize(4096);
    s_.begin(b, SERIAL_8N1, rx_, tx_);
    cur_ = b;
    delay(50);
    flushRx();
    return true;
}

bool BW16Flash::rdReg(uint32_t a, uint8_t out[4]) {
    uint8_t c[5] = {0x31, (uint8_t)a, (uint8_t)(a >> 8), (uint8_t)(a >> 16), (uint8_t)(a >> 24)};
    flushRx();
    s_.write(c, 5);
    s_.flush();
    if (!waitByte(0x31, 1500)) return false;
    uint8_t d[5];
    if (!readN(d, 5, 500)) return false;
    if (d[4] != NAK) return false;
    memcpy(out, d, 4);
    return true;
}

bool BW16Flash::xmd(BW16FlashSrc &src, uint32_t off, Prog prog) {
    uint8_t one = 7;
    if (!cmd(&one, 1, ACK, 2000)) {
        err = "CMD_XMD tidak dijawab. Board belum di download mode?";
        return false;
    }
    static uint8_t p[8 + 1024];
    uint8_t seq = 1;
    size_t pos = 0, total = src.len;
    src.rewind();
    while (pos < total) {
        size_t rem = total - pos;
        size_t ps = rem <= 128 ? 128 : 1024;
        size_t n = rem < ps ? rem : ps;
        p[0] = ps == 128 ? 1 : 2;
        p[1] = seq;
        p[2] = 255 - seq;
        p[3] = off;
        p[4] = off >> 8;
        p[5] = off >> 16;
        p[6] = off >> 24;
        memset(p + 7, 0xFF, ps);
        if (src.read(p + 7, n) != n) {
            err = "gagal baca data sumber";
            return false;
        }
        uint32_t sum = 0;
        for (size_t i = 3; i < 7 + ps; i++) sum += p[i];
        p[7 + ps] = sum & 255;
        bool ok = false;
        for (int t = 0; t < 4 && !ok; t++) ok = cmd(p, 8 + ps, ACK, 3000);
        if (!ok) {
            err = "Paket XMODEM gagal di 0x" + String(off, HEX);
            return false;
        }
        seq++;
        off += ps;
        pos += n;
        if (prog) prog(n);
    }
    uint8_t eot = 4;
    if (!cmd(&eot, 1, ACK, 2000)) {
        err = "EOT tidak di-ACK";
        return false;
    }
    return true;
}

bool BW16Flash::floader(uint32_t baud) {
    if (!setBaud(baud)) {
        if (err.isEmpty()) err = "Set baud gagal";
        return false;
    }
    uint8_t r[4];
    bool have = rdReg(0x82000, r) && r[0] == 33 && r[1] == 32 && r[2] == 8 && r[3] == 0;
    if (have) {
        if (log_) log_("Loader sudah ada di RAM.");
        return true;
    }
    if (log_) log_("Mengirim loader ke SRAM 0x82000...");
    BW16FlashSrc loader;
    loader.mem = BOOT_LOADER;
    loader.len = BOOT_LOADER_LEN;
    if (!xmd(loader, 0x82000, nullptr)) return false;
    delay(300);
    flushRx();
    if (!setBaud(baud)) {
        err = "Set baud setelah loader gagal";
        return false;
    }
    return true;
}

bool BW16Flash::erase(uint32_t addr, size_t size, Prog prog) {
    uint32_t o0 = addr & 0xfff000;
    size_t n = (size + 4095) / 4096;
    if (log_) log_("Erase " + String((unsigned)n) + " sektor dari 0x" + String(o0, HEX));
    for (size_t i = 0; i < n; i++) {
        uint32_t o = o0 + i * 4096;
        uint8_t c[6] = {0x17, (uint8_t)o, (uint8_t)(o >> 8), (uint8_t)(o >> 16), 1, 0};
        if (!cmd(c, 6, ACK, 5000)) {
            err = "Erase gagal di 0x" + String(o, HEX);
            return false;
        }
        if (prog) prog(4096);
    }
    return true;
}

bool BW16Flash::write(uint32_t addr, BW16FlashSrc &src, Prog prog) {
    return xmd(src, ((addr & 0xffffff) | 0x08000000), prog);
}

bool BW16Flash::verify(uint32_t addr, BW16FlashSrc &src, Prog prog) {
    uint32_t off = addr & 0xffffff;
    size_t size = src.len, count = (size + 4095) / 4096;
    uint8_t c[6] = {0x20,
                     (uint8_t)off,
                     (uint8_t)(off >> 8),
                     (uint8_t)(off >> 16),
                     (uint8_t)count,
                     (uint8_t)(count >> 8)};
    flushRx();
    s_.write(c, 6);
    s_.flush();
    src.rewind();
    static uint8_t d[1025], ref[1024];
    size_t pos = 0;
    for (size_t i = 0; i < count * 4; i++) {
        if (!waitByte(2, 3000)) {
            err = "Header blok baca tidak datang";
            return false;
        }
        uint8_t h[2];
        if (!readN(h, 2, 1000) || h[0] != ((i + 1) & 255) || (uint8_t)(h[0] ^ 255) != h[1]) {
            err = "Header blok salah";
            return false;
        }
        if (!readN(d, 1025, 3000)) {
            err = "Data blok tidak lengkap";
            return false;
        }
        uint32_t s = 0;
        for (int k = 0; k < 1024; k++) s += d[k];
        if ((s & 255) != d[1024]) {
            uint8_t x = 0x18;
            s_.write(&x, 1);
            err = "Checksum blok salah di 0x" + String(off + pos, HEX);
            return false;
        }
        size_t left = size - pos;
        size_t m = left > 1024 ? 1024 : left;
        src.read(ref, m);
        if (memcmp(ref, d, m) != 0) {
            size_t k = 0;
            while (ref[k] == d[k]) k++;
            uint8_t x = 0x18;
            s_.write(&x, 1);
            err = "Verifikasi gagal di offset 0x" + String(addr + pos + k, HEX);
            return false;
        }
        if (left > 1024) {
            uint8_t a = ACK;
            s_.write(&a, 1);
            pos += 1024;
            if (prog) prog(1024);
        } else {
            uint8_t x = 0x18;
            s_.write(&x, 1);
            if (prog) prog(left);
            break;
        }
    }
    return true;
}

bool BW16Flash::flashAll(
    uint32_t baud, bool withBoot, bool withVerify, uint32_t addr, BW16FlashSrc &userFile, Prog prog
) {
    if (!isReady()) return false;

    if (log_) log_("Menghubungi ROM...");
    enterDownload();
    if (!floader(baud)) return false;

    if (withBoot) {
        BW16FlashSrc km0;
        km0.mem = BOOT_KM0;
        km0.len = BOOT_KM0_LEN;
        if (log_) log_("Tulis km0_boot_all.bin ke 0x0");
        if (!erase(0, km0.len, prog)) return false;
        if (!write(0, km0, prog)) return false;
        if (withVerify && !verify(0, km0, prog)) return false;

        BW16FlashSrc km4;
        km4.mem = BOOT_KM4;
        km4.len = BOOT_KM4_LEN;
        if (log_) log_("Tulis km4_boot_all.bin ke 0x4000");
        if (!erase(0x4000, km4.len, prog)) return false;
        if (!write(0x4000, km4, prog)) return false;
        if (withVerify && !verify(0x4000, km4, prog)) return false;
    }

    if (!userFile.open()) {
        err = "Gagal buka file firmware";
        return false;
    }
    if (log_) log_("Tulis file ke 0x" + String(addr, HEX) + " (" + String((unsigned)userFile.len) + " byte)");
    bool ok = erase(addr, userFile.len, prog) && write(addr, userFile, prog);
    if (ok && withVerify) {
        if (log_) log_("Verifikasi...");
        ok = verify(addr, userFile, prog);
    }
    userFile.close();
    return ok;
}
