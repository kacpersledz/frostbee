// SPDX-License-Identifier: MIT
// Adapted from qxtno/espressbee-display (d70b014).
#include "date.h"
#include <stdio.h>
#include <string.h>

// The request asks for Time, TimeZone, DstStart, DstEnd and DstShift.
// All five successful ZCL read records have a four-byte little-endian value.
bool date_initialize(date_reference_t *ref, const uint8_t *records, size_t length, time_t now)
{
    static const uint8_t types[] = {0xe2, 0, 0x2b, 0x23, 0x23, 0x2b};
    uint32_t values[6] = {0};
    unsigned seen = 0;
    if (length != 5 * 8) return false;
    for (size_t i = 0; i < length; i += 8) {
        const uint8_t *p = records + i;
        unsigned id = p[0];
        if (id >= sizeof(types) || !types[id] || p[1] || p[2] || p[3] != types[id] ||
            (seen & (1U << id))) return false;
        seen |= 1U << id;
        memcpy(&values[id], p + 4, 4);
    }
    int32_t zone = values[2], shift = values[5];
    if (values[0] == UINT32_MAX || values[0] == 0 || zone < -86400 || zone > 86400 ||
        shift < -86400 || shift > 86400 ||
        (shift && (values[3] >= values[4] || values[4] == UINT32_MAX))) return false;

    *ref = (date_reference_t){
        .valid = true, .offset = (int64_t)values[0] - now, .zone = zone,
        .start = values[3], .end = values[4], .shift = shift,
    };
    return true;
}

time_t local_seconds(const date_reference_t *ref, time_t now)
{
    int64_t utc = now + ref->offset;
    time_t local = utc + 946684800LL + ref->zone; // Zigbee epoch 2000-01-01
    if (utc >= ref->start && utc <= ref->end) local += ref->shift;
    return local;
}

calendar_date_t date_at(const date_reference_t *ref, time_t now)
{
    if (!ref->valid) return (calendar_date_t){0};
    time_t local = local_seconds(ref, now);
    struct tm tm;
    if (!gmtime_r(&local, &tm)) return (calendar_date_t){0};
    return (calendar_date_t){tm.tm_wday, tm.tm_mday, tm.tm_mon + 1};
}

void date_format(char *line, size_t capacity, calendar_date_t date)
{
    static const char *const weekdays[] = {
        "niedziela", "poniedziałek", "wtorek", "środa", "czwartek", "piątek", "sobota"
    };
    static const char *const months[] = {
        "", "stycznia", "lutego", "marca", "kwietnia", "maja", "czerwca",
        "lipca", "sierpnia", "września", "października", "listopada", "grudnia"
    };
    if (!date.day || date.weekday > 6 || !date.month || date.month > 12) {
        if (capacity) line[0] = 0;
        return;
    }
    snprintf(line, capacity, "%s, %u %s", weekdays[date.weekday], date.day, months[date.month]);
}
