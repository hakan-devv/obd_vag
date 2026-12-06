#include <assert.h>
#include <string.h>

#include "../dashboard_icons.h"

int main(void)
{
    assert(strcmp(dashboard_icon_for_pid(0x5CU), "\xEF\x98\x93") == 0);
    assert(strcmp(dashboard_icon_for_pid(0x05U), "\xEF\x8B\x89") == 0);
    assert(strcmp(dashboard_icon_for_pid(0x2FU), "\xEF\x94\xAF") == 0);
    assert(strcmp(dashboard_icon_for_pid(0x78U), "\xEF\x81\xAD") == 0);
    assert(strcmp(dashboard_icon_for_pid(0x0CU), "\xEF\x98\xA5") == 0);
    assert(strcmp(dashboard_icon_for_pid(0xFFU), "\xEF\x83\x89") == 0);
    assert(strcmp(dashboard_icon_for_did("Engine oil temperature"), "\xEF\x98\x93") == 0);
    assert(strcmp(dashboard_icon_for_did("EXHAUST GAS TEMPERATURE"), "\xEF\x81\xAD") == 0);
    assert(strcmp(dashboard_icon_for_did("Transmission temperature"), "\xEF\x8B\x89") == 0);
    assert(strcmp(dashboard_icon_for_did("Battery voltage"), "\xEF\x97\x9F") == 0);
    assert(strcmp(dashboard_icon_for_did("Ignition coil current"), "\xEF\x83\x89") == 0);
    assert(strcmp(dashboard_icon_for_did("Unclassified sensor"), "\xEF\x83\x89") == 0);
    assert(strcmp(dashboard_icon_for_did(NULL), "\xEF\x83\x89") == 0);
    return 0;
}
