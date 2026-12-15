#include "fa401_config.h"
#if defined(FA401_BLE_MOUSE) && defined(FA401_C_BATTERY)
#include <sdkconfig.h>
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error "FA401-C requires a rollback-enabled bootloader"
#endif

// Override Arduino's weak early confirmation. A new slot is accepted only
// when the updater reconnects to its live OTA service and verifies its digest.
extern "C" bool verifyRollbackLater() { return true; }
#endif
