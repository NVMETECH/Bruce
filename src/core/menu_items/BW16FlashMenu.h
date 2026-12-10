#ifndef __BW16_FLASH_MENU_H__
#define __BW16_FLASH_MENU_H__

#include <MenuItemInterface.h>

class BW16FlashMenu : public MenuItemInterface {
public:
    BW16FlashMenu() : MenuItemInterface("BW16 Flasher") {}

    void optionsMenu(void);
    void drawIcon(float scale);
    bool hasTheme() { return false; }
    const String& themePath() override {
        static const String emptyPath = "";
        return emptyPath;
    }

private:
    bool withBoot = true;
    bool withVerify = true;
    uint32_t baud = 921600;
    uint32_t addr = 0x6000;

    void toggleBoot();
    void toggleVerify();
    void chooseBaud();
    void chooseAddr();
    void runFlash();
    void pinsMenu();
    void runDiag();
    int pickPin(const String &title, int current);
};

#endif
