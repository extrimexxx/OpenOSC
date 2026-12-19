#pragma once
#include "openosc/display/display.hpp"
#include "openosc/recovery/catalog.hpp"
#include "openosc/update/image.hpp"
#include "openosc/storage/fat/checker.hpp"
#include "openosc/usb/host_probe.hpp"

namespace openosc {
class RecoveryScreens {
public:
    explicit RecoveryScreens(Display& screen) : screen_(screen) {}
    void menu(unsigned selected, uint32_t jedec, uint32_t bytes, const char* status, bool updateFolderError = false);
    void files(const ImageCatalog& catalog, unsigned selected);
    void calibration(unsigned channel, bool hex);
    // `fonts`: the package also brings a font pack (package format 2).
    void confirm(const char* title, const char* detail, bool yes,
                 const ImageHeader* image = nullptr, bool rawBinary = false, bool fonts = false);
    void deleteUpdate(const char* filename, bool yes);
    void startApplication(const char* version, bool yes, bool updated, FRESULT deleteResult);
    void message(const char* title, const char* detail);
    // `probe`: what the last live probe of the bus saw; shown below the prompt for field reports.
    void disconnect(bool yes, const usb::HostProbe& probe);
    void backupResult(uint32_t crc);
    void fatReport(const fat::Report& report);
    void fatRepairConfirm(const fat::Report& report, bool yes);
    void fatMirrorConfirm(const fat::Report& report, bool yes);
    void fatFormatConfirm(bool yes);
private:
    void frame(const char* title, const char* footer);
    void choices(bool yes, const char* noLabel, const char* yesLabel);
    Display& screen_;
};
}
