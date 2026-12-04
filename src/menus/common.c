#include "menus/common.h"
#include "bluetooth_manager.h"
#include "ui/toast.h"
#include "util/i18n.h"

bool menu_disconnect_accessories(void) {
    if (!bluetooth_manager_has_connections()) return true;

    ui_toast_blocking("%s", _("Disconnecting accessories..."));
    bool done = bluetooth_manager_disconnect_all();
    ui_toast_clear();

    if (!done) ui_toast("%s", _("Couldn't disconnect accessories. Try again."));
    return done;
}
