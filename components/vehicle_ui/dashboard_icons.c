#include "dashboard_icons.h"

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>

#define ICON_GENERIC     "\xEF\x83\x89"
#define ICON_GEAR        "\xEF\x80\x93"
#define ICON_CLOCK       "\xEF\x80\x97"
#define ICON_ROAD        "\xEF\x80\x98"
#define ICON_EXHAUST     "\xEF\x81\xAD"
#define ICON_ELECTRIC    "\xEF\x83\xA7"
#define ICON_VEHICLE     "\xEF\x86\xB9"
#define ICON_CONTROL     "\xEF\x87\x9E"
#define ICON_TEMPERATURE "\xEF\x8B\x89"
#define ICON_FUEL        "\xEF\x94\xAF"
#define ICON_BATTERY     "\xEF\x97\x9F"
#define ICON_OIL         "\xEF\x98\x93"
#define ICON_GAUGE       "\xEF\x98\xA5"
#define ICON_AIR         "\xEF\x9C\xAE"

const char *dashboard_icon_for_pid(uint8_t pid)
{
    switch (pid) {
    case 0x5CU:
        return ICON_OIL;
    case 0x05U: case 0x0FU: case 0x46U:
        return ICON_TEMPERATURE;
    case 0x3CU: case 0x3DU: case 0x3EU: case 0x3FU: case 0x78U: case 0x79U:
        return ICON_EXHAUST;
    case 0x0BU: case 0x10U: case 0x33U: case 0x70U: case 0x74U:
        return ICON_AIR;
    case 0x06U: case 0x07U: case 0x08U: case 0x09U: case 0x0AU:
    case 0x22U: case 0x23U: case 0x24U: case 0x25U: case 0x26U: case 0x27U:
    case 0x28U: case 0x29U: case 0x2AU: case 0x2BU: case 0x2FU:
    case 0x34U: case 0x35U: case 0x36U: case 0x37U:
    case 0x38U: case 0x39U: case 0x3AU: case 0x3BU:
    case 0x44U: case 0x52U: case 0x5DU: case 0x5EU: case 0x6DU:
        return ICON_FUEL;
    case 0x0CU: case 0x04U: case 0x43U: case 0x62U: case 0x63U:
    case 0xA1U: case 0xA2U: case 0xA3U:
        return ICON_GAUGE;
    case 0x0DU:
        return ICON_VEHICLE;
    case 0x1FU: case 0x4DU: case 0x4EU:
        return ICON_CLOCK;
    case 0x21U: case 0x31U: case 0xA6U:
        return ICON_ROAD;
    case 0x0EU:
        return ICON_ELECTRIC;
    case 0x11U: case 0x2CU: case 0x2DU: case 0x2EU: case 0x45U:
    case 0x47U: case 0x48U: case 0x49U: case 0x4AU: case 0x4BU:
    case 0x4CU: case 0x53U: case 0x5AU:
        return ICON_CONTROL;
    case 0x42U:
        return ICON_BATTERY;
    default:
        return ICON_GENERIC;
    }
}

static bool contains_case_insensitive(const char *text, const char *part)
{
    if (text == NULL) {
        return false;
    }
    for (; *text != '\0'; ++text) {
        const char *a = text;
        const char *b = part;
        while (*a != '\0' && *b != '\0' &&
               tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
            ++a;
            ++b;
        }
        if (*b == '\0') {
            return true;
        }
    }
    return false;
}

static bool contains_oil_word(const char *text)
{
    if (text == NULL) {
        return false;
    }
    for (const char *p = text; *p != '\0'; ++p) {
        if ((p == text || !isalnum((unsigned char)p[-1])) &&
            tolower((unsigned char)p[0]) == 'o' &&
            p[1] != '\0' && tolower((unsigned char)p[1]) == 'i' &&
            p[2] != '\0' && tolower((unsigned char)p[2]) == 'l' &&
            !isalnum((unsigned char)p[3])) {
            return true;
        }
    }
    return false;
}

const char *dashboard_icon_for_did(const char *name)
{
    if (contains_oil_word(name)) {
        return ICON_OIL;
    }
    if (contains_case_insensitive(name, "exhaust") ||
        contains_case_insensitive(name, "catalyst") ||
        contains_case_insensitive(name, "egt")) {
        return ICON_EXHAUST;
    }
    if (contains_case_insensitive(name, "temperature") ||
        contains_case_insensitive(name, "coolant")) {
        return ICON_TEMPERATURE;
    }
    if (contains_case_insensitive(name, "fuel") ||
        contains_case_insensitive(name, "injection")) {
        return ICON_FUEL;
    }
    if (contains_case_insensitive(name, "battery") ||
        contains_case_insensitive(name, "voltage")) {
        return ICON_BATTERY;
    }
    if (contains_case_insensitive(name, "boost") ||
        contains_case_insensitive(name, "intake air") ||
        contains_case_insensitive(name, "air flow") ||
        contains_case_insensitive(name, "turbo")) {
        return ICON_AIR;
    }
    if (contains_case_insensitive(name, "transmission") ||
        contains_case_insensitive(name, "gear")) {
        return ICON_GEAR;
    }
    if (contains_case_insensitive(name, "engine speed") ||
        contains_case_insensitive(name, "torque")) {
        return ICON_GAUGE;
    }
    if (contains_case_insensitive(name, "vehicle speed")) {
        return ICON_VEHICLE;
    }
    return ICON_GENERIC;
}
