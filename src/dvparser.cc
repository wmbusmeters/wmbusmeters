/*
 Copyright (C) 2018-2026 Fredrik Öhrström (gpl-3.0-or-later)

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include"always.h"
#include"log.h"
#include"util.h"
#include"dvparser.h"
#include"wmbus.h"

#include "crypto/crc16.h"
#include "utils/fs.h"

#include<algorithm>
#include<cassert>
#include<cmath>
#include<memory.h>
#include<limits>
#include<unordered_map>
#include<cinttypes>

// The parser should not crash on invalid data, but yeah, when I
// need to debug it because it crashes on invalid data, then
// I enable the following define...
//#define DEBUG_PARSER(...) fprintf(stdout, __VA_ARGS__)
#define DEBUG_PARSER(...)

using namespace std;

union RealConversion
{
    uint32_t i;
    float f;
};

const char *toString(VIFRange v)
{
    switch (v) {
        case VIFRange::None: return "None";
        case VIFRange::Any: return "Any";
#define X(name,from,to,quantity,unit) case VIFRange::name: return #name;
LIST_OF_VIF_RANGES
#undef X
    }
    assert(0);
}

VIFRange toVIFRange(const char *s)
{
    if (!strcmp(s, "None")) return VIFRange::None;
    if (!strcmp(s, "Any")) return VIFRange::Any;
#define X(name,from,to,quantity,unit) if (!strcmp(s, #name)) return VIFRange::name;
LIST_OF_VIF_RANGES
#undef X

    return VIFRange::None;
}

VIFCombinable toVIFCombinable(const char *s)
{
    if (!strcmp(s, "None")) return VIFCombinable::None;
    if (!strcmp(s, "Any")) return VIFCombinable::Any;
#define X(name,from,to) if (!strcmp(s, #name)) return VIFCombinable::name;
LIST_OF_VIF_COMBINABLES
#undef X

    return VIFCombinable::None;
}

const char *toString(VIFCombinable v)
{
    switch (v) {
        case VIFCombinable::None: return "None";
        case VIFCombinable::Any: return "Any";
#define X(name,from,to) case VIFCombinable::name: return #name;
LIST_OF_VIF_COMBINABLES
#undef X
    }
    assert(0);
}

VIFCombinable toVIFCombinable(int i)
{
#define X(name,from,to) if (from <= i && i <= to) return VIFCombinable::name;
LIST_OF_VIF_COMBINABLES
#undef X
    return VIFCombinable::None;
}

Unit toDefaultUnit(Vif v)
{
#define X(name,from,to,quantity,unit) { if (from <= v.intValue() && v.intValue() <= to) return unit; }
LIST_OF_VIF_RANGES
#undef X
    return Unit::Unknown;
}

Unit toDefaultUnit(VIFRange v)
{
    switch (v) {
    case VIFRange::Any:
    case VIFRange::None:
        assert(0);
        break;
#define X(name,from,to,quantity,unit) case VIFRange::name: return unit;
LIST_OF_VIF_RANGES
#undef X
    }
    assert(0);
}

VIFRange toVIFRange(int i)
{
#define X(name,from,to,quantity,unit) if (from <= i && i <= to) return VIFRange::name;
LIST_OF_VIF_RANGES
#undef X
    return VIFRange::None;
}

bool isInsideVIFRange(Vif vif, VIFRange vif_range)
{
    if (vif_range == VIFRange::AnyVolumeVIF)
    {
        // There are more volume units in the standard that will be added here.
        return isInsideVIFRange(vif, VIFRange::Volume);
    }
    if (vif_range == VIFRange::AnyEnergyVIF)
    {
        return
            isInsideVIFRange(vif, VIFRange::EnergyWh) ||
            isInsideVIFRange(vif, VIFRange::EnergyMJ) ||
            isInsideVIFRange(vif, VIFRange::EnergyMWh) ||
            isInsideVIFRange(vif, VIFRange::EnergyGJ);
    }
    if (vif_range == VIFRange::AnyPowerVIF)
    {
        // There are more power units in the standard that will be added here.
        return isInsideVIFRange(vif, VIFRange::PowerW) ||
               isInsideVIFRange(vif, VIFRange::PowerJh);
    }

#define X(name,from,to,quantity,unit) if (VIFRange::name == vif_range) { return from <= vif.intValue() && vif.intValue() <= to; }
LIST_OF_VIF_RANGES
#undef X
    return false;
}

unordered_map<uint16_t,vector<uchar>> hash_to_format_;
unordered_map<uint32_t,unordered_map<uint16_t,vector<uchar>>> mt_to_compact_formats_;

static string makeSyntheticStorageKey(uchar dif_data_len_nibble, int storage_nr, uchar vif)
{
    vector<uchar> key_bytes;

    int lsb_of_storage_nr = storage_nr & 1;
    int remaining_storage_bits = storage_nr >> 1;

    uchar dif = (dif_data_len_nibble & 0x0f) | (lsb_of_storage_nr ? 0x40 : 0x00);
    if (remaining_storage_bits > 0) {
        dif |= 0x80;
    }
    key_bytes.push_back(dif);

    while (remaining_storage_bits > 0)
    {
        uchar dife = remaining_storage_bits & 0x0f;
        remaining_storage_bits >>= 4;
        if (remaining_storage_bits > 0) {
            dife |= 0x80;
        }
        key_bytes.push_back(dife);
    }

    key_bytes.push_back(vif);

    // Add vif combinable Synthetic
    key_bytes.push_back(0x7f);
    key_bytes.push_back(0x77);

    return bin2hex(key_bytes);
}

enum class CompactProfileIncrementMode
{
    Unknown,
    Absolute,
    Increments,
    Decrements,
    SignedDifference,
};

enum class CompactProfileDistance
{
    Unknown,
    NotSpacedInTime,
    Seconds,
    Minutes,
    Hours,
    Days,
    HalfMonth,
    OneMonth,
    ThreeMonths,
    SixMonths,
};

static bool isCompactBinaryDifNibble(uchar slot_dif_nibble)
{
    return
        slot_dif_nibble == 0x1 || slot_dif_nibble == 0x2 || slot_dif_nibble == 0x3 ||
        slot_dif_nibble == 0x4 || slot_dif_nibble == 0x6 || slot_dif_nibble == 0x7;
}

static bool decodeCompactProfileHeader(uchar spacing_control,
                                       uchar spacing_value,
                                       uchar *slot_dif_nibble,
                                       CompactProfileIncrementMode *mode,
                                       CompactProfileDistance *distance,
                                       bool *binary_value_is_unsigned,
                                       int *spacing_step,
                                       int *array_column)
{
    *slot_dif_nibble = spacing_control & 0x0f;
    *mode = CompactProfileIncrementMode::Unknown;
    *distance = CompactProfileDistance::Unknown;
    *binary_value_is_unsigned = false;
    *spacing_step = 0;
    *array_column = 0;

    switch ((spacing_control >> 6) & 0x03)
    {
        case 0x0: *mode = CompactProfileIncrementMode::Absolute; break;
        case 0x1: *mode = CompactProfileIncrementMode::Increments; break;
        case 0x2: *mode = CompactProfileIncrementMode::Decrements; break;
        case 0x3: *mode = CompactProfileIncrementMode::SignedDifference; break;
    }

    if (isCompactBinaryDifNibble(*slot_dif_nibble))
    {
        uchar increment_bits = (spacing_control >> 6) & 0x03;
        // EN 13757-3 Annex F.2.4, Note 1:
        // binary values use unsigned coding for increment modes 01b and 10b,
        // and signed coding for 00b and 11b.
        *binary_value_is_unsigned = (increment_bits == 0x1 || increment_bits == 0x2);
    }

    uchar spacing_unit = (spacing_control >> 4) & 0x03;

    if (spacing_value == 0)
    {
        *distance = CompactProfileDistance::NotSpacedInTime;
        *spacing_step = 0;
        // EN 13757-3 Table F.8 footnote a:
        // with spacing value 0, spacing unit addresses up to four columns.
        *array_column = ((spacing_control >> 4) & 0x03) + 1;
        return true;
    }

    // EN 13757-3 Annex F.8: these spacing values are reserved.
    if (spacing_value == 251 || spacing_value == 252 || spacing_value == 255)
    {
        return false;
    }

    if (spacing_value >= 1 && spacing_value <= 250)
    {
        *spacing_step = spacing_value;
        switch (spacing_unit)
        {
            case 0x0: *distance = CompactProfileDistance::Seconds; break;
            case 0x1: *distance = CompactProfileDistance::Minutes; break;
            case 0x2: *distance = CompactProfileDistance::Hours; break;
            case 0x3: *distance = CompactProfileDistance::Days; break;
        }
        return true;
    }
    if (spacing_value == 253)
    {
        if (spacing_unit == 0x3)
        {
            *distance = CompactProfileDistance::HalfMonth;
            *spacing_step = 1;
            return true;
        }
        // EN 13757-3 Annex F.8: 253 is reserved unless spacing unit is days/month.
        return false;
    }
    if (spacing_value == 254)
    {
        if (spacing_unit == 0x1) { *distance = CompactProfileDistance::SixMonths; *spacing_step = 6; return true; }
        if (spacing_unit == 0x2) { *distance = CompactProfileDistance::ThreeMonths; *spacing_step = 3; return true; }
        if (spacing_unit == 0x3) { *distance = CompactProfileDistance::OneMonth; *spacing_step = 1; return true; }
        // EN 13757-3 Annex F.8: spacing value 254 with spacing unit 00b is reserved.
        return false;
    }

    return false;
}

// Combinable vifs of a data record, without the markers that make it a compact profile.
static set<VIFCombinable> combinableVifsWithoutProfileMarkers(const DVEntry &e)
{
    set<VIFCombinable> s = e.combinable_vifs;
    s.erase(VIFCombinable::CompactProfile);
    s.erase(VIFCombinable::CompactProfileWithRegister);
    s.erase(VIFCombinable::InverseCompactProfile);
    return s;
}

// Find the data record holding the base value that the compact profile refers to.
// Base value and profile elements do not have to share the data field coding: OMS Spec Vol.2
// Annex G, Table G.4 combines an 8 digit BCD base value with 4 digit BCD increments, since a
// reading needs more range than an increment. The coding is therefore not compared here, but
// is reported back so that reconstructed readings can be stored with it.
static bool findCompactProfileBaseValue(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                                        DVEntry &entry,
                                        uchar *base_dif_nibble,
                                        uint64_t *base_value)
{
    uint64_t base_storage = entry.storage_nr.uint64Value();
    int target_vif = entry.vif.intValue() & 0xff;
    int target_tariff = entry.tariff_nr.intValue();
    int target_subunit = entry.subunit_nr.intValue();
    set<VIFCombinable> target_combinables = combinableVifsWithoutProfileMarkers(entry);

    // A telegram can carry several profiles for the same quantity, told apart only by a
    // combinable vif such as BackwardFlow, and each of them needs its own base value. Prefer a
    // candidate whose combinable vifs match exactly; only when there is none, accept one that
    // differs, so that a base value is never lost that would have been found before.
    for (int require_matching_combinables = 1; require_matching_combinables >= 0; require_matching_combinables--)
    {
        for (auto &kv : *dv_entries)
        {
            DVEntry &cand = kv.second.second;
            // Variable length records are the compact profiles themselves, never a base value.
            if ((cand.dif_vif_key.dif() & 0x0f) == 0x0d) continue;
            if (require_matching_combinables &&
                combinableVifsWithoutProfileMarkers(cand) != target_combinables) continue;
            if (cand.storage_nr.uint64Value() != base_storage) continue;
            if ((cand.vif.intValue() & 0xff) != target_vif) continue;
            if (cand.tariff_nr.intValue() != target_tariff) continue;
            if (cand.subunit_nr.intValue() != target_subunit) continue;

            uint64_t v;
            if (cand.extractLong(&v))
            {
                *base_dif_nibble = cand.dif_vif_key.dif() & 0x0f;
                *base_value = v;
                return true;
            }
        }
    }

    return false;
}

static bool encodeDateBytes(const struct tm &date, int date_len, vector<uchar> *out)
{
    out->clear();

    int year = date.tm_year + 1900;
    int month = date.tm_mon + 1;
    int day = date.tm_mday;

    if (year < 2000 || year > 2127) return false;
    if (month < 1 || month > 12) return false;
    if (day < 1 || day > 31) return false;

    int y = year - 2000;
    uchar lo_date = (uchar)((day & 0x1f) | ((y & 0x07) << 5));
    uchar hi_date = (uchar)((month & 0x0f) | ((y & 0x78) << 1));

    if (date_len == 2)
    {
        out->push_back(lo_date);
        out->push_back(hi_date);
        return true;
    }

    if (date_len == 4)
    {
        if (date.tm_hour < 0 || date.tm_hour > 23) return false;
        if (date.tm_min < 0 || date.tm_min > 59) return false;
        uchar lo_time = (uchar)(date.tm_min & 0x3f);
        uchar hi_time = (uchar)(date.tm_hour & 0x1f);
        out->push_back(lo_time);
        out->push_back(hi_time);
        out->push_back(lo_date);
        out->push_back(hi_date);
        return true;
    }

    return false;
}

static bool findCompactProfileBaseDate(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                                       DVEntry &entry,
                                       uchar *date_dif_nibble,
                                       uchar *date_vif,
                                       MeasurementType *date_measurement_type,
                                       struct tm *base_date,
                                       int *date_len)
{
    uint64_t base_storage = entry.storage_nr.uint64Value();
    int target_tariff = entry.tariff_nr.intValue();
    int target_subunit = entry.subunit_nr.intValue();

    for (auto &kv : *dv_entries)
    {
        DVEntry &cand = kv.second.second;
        if (cand.storage_nr.uint64Value() != base_storage) continue;
        if (cand.tariff_nr.intValue() != target_tariff) continue;
        if (cand.subunit_nr.intValue() != target_subunit) continue;
        if (!isInsideVIFRange(cand.vif, VIFRange::Date)) continue;

        struct tm d;
        if (!cand.extractDate(&d)) continue;

        vector<uchar> bytes;
        hex2bin(cand.value, &bytes);
        if (bytes.size() != 2 && bytes.size() != 4) continue;

        *date_dif_nibble = cand.dif_vif_key.dif() & 0x0f;
        *date_vif = cand.vif.intValue() & 0xff;
        *date_measurement_type = cand.measurement_type;
        *base_date = d;
        *date_len = (int)bytes.size();
        return true;
    }

    return false;
}

// Find the actuality duration that belongs to the base value of a compact profile, i.e. the
// time between creating the base value and sending the telegram. OMS Spec Vol.2 Annex R, R.3.2
// makes it the time reference of TAF7 profiles, which usually carry no valid base time.
static bool findCompactProfileBaseActuality(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                                            DVEntry &entry,
                                            double *actuality_s)
{
    uint64_t base_storage = entry.storage_nr.uint64Value();
    int target_tariff = entry.tariff_nr.intValue();
    int target_subunit = entry.subunit_nr.intValue();

    for (auto &kv : *dv_entries)
    {
        DVEntry &cand = kv.second.second;
        if (cand.storage_nr.uint64Value() != base_storage) continue;
        if (cand.tariff_nr.intValue() != target_tariff) continue;
        if (cand.subunit_nr.intValue() != target_subunit) continue;
        if (!isInsideVIFRange(cand.vif, VIFRange::ActualityDuration)) continue;
        if (cand.combinable_vifs.count(VIFCombinable::Synthetic) > 0) continue;

        // Auto scaling brings seconds, minutes, hours and days alike to hours.
        double hours = 0;
        if (!cand.extractDouble(&hours, true, true)) continue;
        *actuality_s = hours * 3600.0;
        return true;
    }

    return false;
}

static bool decodeCompactSlotUnsigned(uchar slot_dif_nibble,
                                      const vector<uchar> &bytes,
                                      uint64_t *out)
{
    if (slot_dif_nibble == 0x1 || slot_dif_nibble == 0x2 || slot_dif_nibble == 0x3 ||
        slot_dif_nibble == 0x4 || slot_dif_nibble == 0x6 || slot_dif_nibble == 0x7)
    {
        uint64_t v = 0;
        for (size_t i = 0; i < bytes.size(); i++)
        {
            v |= ((uint64_t)bytes[i]) << (8 * i);
        }
        *out = v;
        return true;
    }

    if (slot_dif_nibble == 0x9 || slot_dif_nibble == 0xA || slot_dif_nibble == 0xB ||
        slot_dif_nibble == 0xC || slot_dif_nibble == 0xE)
    {
        uint64_t value = 0;
        uint64_t mul = 1;
        for (size_t i = 0; i < bytes.size(); i++)
        {
            int lo = bytes[i] & 0x0f;
            int hi = (bytes[i] >> 4) & 0x0f;
            if (lo > 9 || hi > 9) return false;
            value += (uint64_t)lo * mul;
            mul *= 10;
            value += (uint64_t)hi * mul;
            mul *= 10;
        }
        *out = value;
        return true;
    }

    return false;
}

static bool decodeCompactSlotSigned(uchar slot_dif_nibble,
                                    const vector<uchar> &bytes,
                                    bool binary_value_is_unsigned,
                                    int64_t *out)
{
    if (slot_dif_nibble == 0x9 || slot_dif_nibble == 0xA || slot_dif_nibble == 0xB ||
        slot_dif_nibble == 0xC || slot_dif_nibble == 0xE)
    {
        uint64_t u = 0;
        if (!decodeCompactSlotUnsigned(slot_dif_nibble, bytes, &u)) return false;
        if (u > (uint64_t)numeric_limits<int64_t>::max()) return false;
        *out = (int64_t)u;
        return true;
    }

    if (!isCompactBinaryDifNibble(slot_dif_nibble)) return false;

    uint64_t raw = 0;
    for (size_t i = 0; i < bytes.size(); i++)
    {
        raw |= ((uint64_t)bytes[i]) << (8 * i);
    }

    int bits = (int)bytes.size() * 8;
    if (bits <= 0 || bits > 64) return false;

    if (binary_value_is_unsigned)
    {
        if (raw > (uint64_t)numeric_limits<int64_t>::max()) return false;
        *out = (int64_t)raw;
        return true;
    }

    if (bits < 64)
    {
        uint64_t sign_mask = (uint64_t)1 << (bits - 1);
        uint64_t value_mask = ((uint64_t)1 << bits) - 1;
        raw &= value_mask;
        if (raw & sign_mask)
        {
            raw |= ~value_mask;
        }
    }
    *out = (int64_t)raw;
    return true;
}

static bool encodeCompactSlotUnsigned(uchar slot_dif_nibble,
                                      int slot_bytes,
                                      uint64_t value,
                                      vector<uchar> *out)
{
    out->clear();
    out->reserve(slot_bytes);

    if (slot_dif_nibble == 0x1 || slot_dif_nibble == 0x2 || slot_dif_nibble == 0x3 ||
        slot_dif_nibble == 0x4 || slot_dif_nibble == 0x6 || slot_dif_nibble == 0x7)
    {
        for (int i = 0; i < slot_bytes; i++)
        {
            out->push_back((uchar)((value >> (8 * i)) & 0xff));
        }
        return true;
    }

    if (slot_dif_nibble == 0x9 || slot_dif_nibble == 0xA || slot_dif_nibble == 0xB ||
        slot_dif_nibble == 0xC || slot_dif_nibble == 0xE)
    {
        for (int i = 0; i < slot_bytes; i++)
        {
            uchar lo = value % 10;
            value /= 10;
            uchar hi = value % 10;
            value /= 10;
            out->push_back((uchar)((hi << 4) | lo));
        }
        return value == 0;
    }

    return false;
}

static bool encodeCompactSlotSigned(uchar slot_dif_nibble,
                                    int slot_bytes,
                                    int64_t value,
                                    bool binary_value_is_unsigned,
                                    vector<uchar> *out)
{
    out->clear();
    out->reserve(slot_bytes);

    if (slot_dif_nibble == 0x9 || slot_dif_nibble == 0xA || slot_dif_nibble == 0xB ||
        slot_dif_nibble == 0xC || slot_dif_nibble == 0xE)
    {
        if (value < 0) return false;
        return encodeCompactSlotUnsigned(slot_dif_nibble, slot_bytes, (uint64_t)value, out);
    }

    if (!isCompactBinaryDifNibble(slot_dif_nibble)) return false;

    int bits = slot_bytes * 8;
    if (bits <= 0 || bits > 64) return false;

    uint64_t raw = 0;
    if (binary_value_is_unsigned)
    {
        if (value < 0) return false;
        if (bits < 64 && (uint64_t)value > (((uint64_t)1 << bits) - 1)) return false;
        raw = (uint64_t)value;
    }
    else
    {
        int64_t min_v;
        int64_t max_v;
        if (bits == 64)
        {
            min_v = numeric_limits<int64_t>::min();
            max_v = numeric_limits<int64_t>::max();
        }
        else
        {
            min_v = -((int64_t)1 << (bits - 1));
            max_v = ((int64_t)1 << (bits - 1)) - 1;
        }
        if (value < min_v || value > max_v) return false;
        raw = (uint64_t)value;
    }

    for (int i = 0; i < slot_bytes; i++)
    {
        out->push_back((uchar)((raw >> (8 * i)) & 0xff));
    }
    return true;
}

static bool isCompactSignedBinaryIllegalValue(const vector<uchar> &bytes)
{
    if (bytes.empty()) return false;

    // EN 13757-3 Annex F.2.4 references Annex A type B/C "illegal" coding.
    // For signed binary (type B), illegal is the most negative value, e.g.
    // -128 (0x80), -32768 (0x8000), etc.
    for (size_t i = 0; i + 1 < bytes.size(); i++)
    {
        if (bytes[i] != 0x00) return false;
    }
    return bytes.back() == 0x80;
}

static bool stepCompactProfileDate(struct tm *date,
                                   CompactProfileDistance distance,
                                   int spacing_step,
                                   bool inverse)
{
    int direction = inverse ? -1 : 1;

    if (distance == CompactProfileDistance::OneMonth ||
        distance == CompactProfileDistance::ThreeMonths ||
        distance == CompactProfileDistance::SixMonths)
    {
        int months = spacing_step;
        if (months <= 0) months = 1;
        addMonths(date, direction * months);
        return true;
    }

    int64_t step_seconds = 0;
    if (distance == CompactProfileDistance::Seconds)
    {
        step_seconds = spacing_step;
    }
    else if (distance == CompactProfileDistance::Minutes)
    {
        step_seconds = (int64_t)spacing_step * 60;
    }
    else if (distance == CompactProfileDistance::Hours)
    {
        step_seconds = (int64_t)spacing_step * 60 * 60;
    }
    else if (distance == CompactProfileDistance::Days)
    {
        step_seconds = (int64_t)spacing_step * 24 * 60 * 60;
    }
    else if (distance == CompactProfileDistance::HalfMonth)
    {
        // EN 13757-3 defines half-month spacing in conjunction with days/month unit.
        // Use calendar half-month boundaries (1st/16th) instead of a fixed 15-day offset.
        int day = date->tm_mday;
        if (inverse)
        {
            if (day >= 16)
            {
                date->tm_mday = 1;
            }
            else
            {
                addMonths(date, -1);
                date->tm_mday = 16;
            }
        }
        else
        {
            if (day <= 15)
            {
                date->tm_mday = 16;
            }
            else
            {
                addMonths(date, 1);
                date->tm_mday = 1;
            }
        }
        return true;
    }
    else
    {
        return false;
    }

    if (step_seconds <= 0) return false;

    time_t t = mktime(date);
    if (t == (time_t)-1) return false;

    int64_t shifted = (int64_t)t + direction * step_seconds;
    time_t ts = (time_t)shifted;
    if (!localtime_r(&ts, date)) return false;
    return true;
}

static void addSyntheticCompactProfileEntriesFor(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                                                 int offset,
                                                 DVEntry &entry)
{
    bool has_compact = entry.combinable_vifs.count(VIFCombinable::CompactProfile) > 0;
    bool has_compact_with_register = entry.combinable_vifs.count(VIFCombinable::CompactProfileWithRegister) > 0;
    bool has_inverse_compact = entry.combinable_vifs.count(VIFCombinable::InverseCompactProfile) > 0;
    if (!has_compact && !has_compact_with_register && !has_inverse_compact) return;

    vector<uchar> payload;
    hex2bin(entry.value, &payload);

    if (payload.size() < 2) return;

    // EN 13757-3 Annex F compact profile header in variable-length payload:
    //   byte 0 = spacing control (bit field), byte 1 = spacing value.
    // The lower nibble of spacing control defines profile element size using DIF low-nibble encoding.
    uchar spacing_control = payload[0];
    uchar spacing_value = payload[1];
    size_t data_start = 2;

    uchar slot_dif_nibble = 0;
    CompactProfileIncrementMode increment_mode;
    CompactProfileDistance distance;
    bool binary_value_is_unsigned = false;
    int spacing_step = 0;
    int array_column = 0;
    bool valid_header = decodeCompactProfileHeader(spacing_control,
                                                   spacing_value,
                                                   &slot_dif_nibble,
                                                   &increment_mode,
                                                   &distance,
                                                   &binary_value_is_unsigned,
                                                   &spacing_step,
                                                   &array_column);
    if (!valid_header) return;

    int slot_bytes = difLenBytes(slot_dif_nibble);
    if (slot_bytes <= 0) return; // variable-length or unknown slot type

    if ((payload.size() - data_start) % (size_t)slot_bytes != 0) return;

    // Storage of compact-profile payload acts as a base/reference value.
    // History points are generated from the next storage and onward.
    uint64_t base_storage = entry.storage_nr.uint64Value();
    int synthetic_index = 0;
    uint64_t running_base_value_u = 0;
    uchar base_dif_nibble = slot_dif_nibble;
    bool have_running_base_value = findCompactProfileBaseValue(dv_entries, entry, &base_dif_nibble, &running_base_value_u);
    int64_t running_base_value = (int64_t)running_base_value_u;

    // A reconstructed reading is stored with the coding of the base value record, not with the
    // coding of the increment. OMS Spec Vol.2 Annex N, N.13 sends a base value of 1995 Wh with
    // 1 byte increments; the readings derived from it do not fit into one byte.
    int base_value_bytes = difLenBytes(base_dif_nibble);
    if (base_value_bytes <= 0) have_running_base_value = false;

    // Spacing expressed in seconds, for the profiles that are spaced by a fixed amount of time.
    // Half month and month spacing is left out, there the calendar based dates are the answer.
    int spacing_seconds = 0;
    switch (distance)
    {
        case CompactProfileDistance::Seconds: spacing_seconds = spacing_step; break;
        case CompactProfileDistance::Minutes: spacing_seconds = spacing_step * 60; break;
        case CompactProfileDistance::Hours:   spacing_seconds = spacing_step * 3600; break;
        case CompactProfileDistance::Days:    spacing_seconds = spacing_step * 86400; break;
        default: break;
    }

    double base_actuality_s = 0;
    bool have_base_actuality = findCompactProfileBaseActuality(dv_entries, entry, &base_actuality_s);

    uchar date_dif_nibble = 0;
    uchar date_vif = 0;
    MeasurementType date_measurement_type = MeasurementType::Instantaneous;
    struct tm running_base_date {};
    int base_date_len = 0;
    bool have_running_base_date =
        findCompactProfileBaseDate(dv_entries,
                                   entry,
                                   &date_dif_nibble,
                                   &date_vif,
                                   &date_measurement_type,
                                   &running_base_date,
                                   &base_date_len);

    bool stop_iteration = false;

    auto add_slot = [&](size_t slot_offset)
    {
        if (stop_iteration) return;

        // All-bits-set for the slot width is the sentinel for "no data / slot not yet used".
        bool all_ff = true;
        for (int i = 0; i < slot_bytes; i++) {
            if (payload[slot_offset + i] != 0xff) { all_ff = false; break; }
        }

        bool is_incremental_mode = increment_mode != CompactProfileIncrementMode::Absolute;
        if (all_ff)
        {
            // For incremental compact profiles, invalid values terminate profile processing
            // from this slot and onward.
            if (is_incremental_mode)
            {
                stop_iteration = true;
            }
            return;
        }

        vector<uchar> value_bytes(payload.begin() + slot_offset,
                                  payload.begin() + slot_offset + slot_bytes);

        if (is_incremental_mode &&
            isCompactBinaryDifNibble(slot_dif_nibble) &&
            !binary_value_is_unsigned &&
            isCompactSignedBinaryIllegalValue(value_bytes))
        {
            stop_iteration = true;
            return;
        }

        bool reconstruct_reading = has_inverse_compact && is_incremental_mode && have_running_base_value;
        uchar value_dif_nibble = reconstruct_reading ? base_dif_nibble : slot_dif_nibble;

        int storage_nr = base_storage + 1 + synthetic_index;
        int synthetic_subunit = entry.subunit_nr.intValue();
        if (distance == CompactProfileDistance::NotSpacedInTime && array_column > 0)
        {
            // Use column index to separate parallel array columns.
            synthetic_subunit += array_column - 1;
        }
        string base_key = makeSyntheticStorageKey(value_dif_nibble, storage_nr, entry.vif.intValue() & 0xff);
        string key = base_key;
        int duplicate_nr = 2;
        while (dv_entries->count(key) > 0)
        {
            strprintf(&key, "%s_%d", base_key.c_str(), duplicate_nr);
            duplicate_nr++;
        }

        if (reconstruct_reading)
        {
            int64_t delta = 0;
            if (!decodeCompactSlotSigned(slot_dif_nibble, value_bytes, binary_value_is_unsigned, &delta))
            {
                stop_iteration = true;
                return;
            }

            bool overflow = false;
            int64_t absolute = running_base_value;
            if (increment_mode == CompactProfileIncrementMode::Increments)
            {
                overflow = __builtin_sub_overflow(running_base_value, delta, &absolute);
                // absolute = running_base_value - delta;
            }
            else if (increment_mode == CompactProfileIncrementMode::Decrements)
            {
                overflow = __builtin_add_overflow(running_base_value, delta, &absolute);
                // absolute = running_base_value + delta;
            }
            else if (increment_mode == CompactProfileIncrementMode::SignedDifference)
            {
                // difference = younger - older  =>  older = younger - difference
                overflow = __builtin_sub_overflow(running_base_value, delta, &absolute);
                // absolute = running_base_value - delta;
            }

            if (overflow)
            {
                // No valid absolute value for this or subsequent dependent slots.
                stop_iteration = true;
                return;
            }

            vector<uchar> encoded_absolute;
            if (!encodeCompactSlotSigned(value_dif_nibble, base_value_bytes, absolute, false, &encoded_absolute))
            {
                // Overflow or unsupported conversion: terminate this profile from here.
                stop_iteration = true;
                return;
            }

            value_bytes = encoded_absolute;
            running_base_value = absolute;
        }

        string value_hex = bin2hex(value_bytes);
        // Carry over the combinable vifs of the profile the point came from. A telegram can hold
        // two profiles for the same quantity, told apart only by a combinable such as BackwardFlow,
        // and a field matcher compares that set exactly. Without this the generated points of both
        // profiles look identical and a driver receives whichever the hash map happens to yield.
        set<VIFCombinable> single_synthetic_combinable_vif = combinableVifsWithoutProfileMarkers(entry);
        single_synthetic_combinable_vif.insert(VIFCombinable::Synthetic);
        set<uint16_t> no_combinable_vifs_raw;

        auto insert_res = dv_entries->emplace(key,
                          std::make_pair(offset,
                                 DVEntry(offset,
                                         DifVifKey(key),
                                         entry.measurement_type,
                                         entry.vif,
                                         std::move(single_synthetic_combinable_vif),
                                         std::move(no_combinable_vifs_raw),
                                         StorageNr(storage_nr),
                                         entry.tariff_nr,
                                         entry.subunit_nr,
                                         value_hex)));
        assert(insert_res.second);
        insert_res.first->second.second.subunit_nr = SubUnitNr(synthetic_subunit);
        debug("(dvparser) inserted 1 synthetic difvif %s\n", key.c_str());

        if (have_running_base_date)
        {
            struct tm next_date = running_base_date;
            if (stepCompactProfileDate(&next_date, distance, spacing_step, has_inverse_compact))
            {
                vector<uchar> date_bytes;
                if (encodeDateBytes(next_date, base_date_len, &date_bytes))
                {
                    string date_hex = bin2hex(date_bytes);
                    string date_base_key = makeSyntheticStorageKey(date_dif_nibble, storage_nr, date_vif);
                    string date_key = date_base_key;
                    int date_duplicate_nr = 2;
                    while (dv_entries->count(date_key) > 0)
                    {
                        strprintf(&date_key, "%s_%d", date_base_key.c_str(), date_duplicate_nr);
                        date_duplicate_nr++;
                    }

                    set<VIFCombinable> single_synthetic_combinable_vif;
                    single_synthetic_combinable_vif.insert(VIFCombinable::Synthetic);
                    set<uint16_t> no_date_combinable_vifs_raw;

                        auto date_insert_res = dv_entries->emplace(date_key,
                                        std::make_pair(offset,
                                               DVEntry(offset,
                                                       DifVifKey(date_key),
                                                       date_measurement_type,
                                                       Vif(date_vif),
                                                       std::move(single_synthetic_combinable_vif),
                                                       std::move(no_date_combinable_vifs_raw),
                                                       StorageNr(storage_nr),
                                                       entry.tariff_nr,
                                           SubUnitNr(synthetic_subunit),
                                           date_hex)));
                    assert(date_insert_res.second);
                    debug("(dvparser) inserted 2 synthetic difvif %s\n", key.c_str());

                    running_base_date = next_date;
                }
            }
        }
        else if (spacing_seconds > 0 && have_base_actuality)
        {
            // Without a base time the profile has no absolute time reference, which is the normal
            // case for TAF7 profiles: the meter has no clock and the receiving system timestamps
            // the telegram. Each point then gets its own actuality duration, the one of the base
            // value plus one spacing per step, so that a receiver with a clock can place it.
            uint32_t age = (uint32_t)lround(base_actuality_s) + (uint32_t)spacing_seconds * (uint32_t)(synthetic_index + 1);
            vector<uchar> age_bytes = { (uchar)(age & 0xff),
                                        (uchar)((age >> 8) & 0xff),
                                        (uchar)((age >> 16) & 0xff),
                                        (uchar)((age >> 24) & 0xff) };
            string age_hex = bin2hex(age_bytes);

            string age_base_key = makeSyntheticStorageKey(0x4, storage_nr, 0x74);
            string age_key = age_base_key;
            int age_duplicate_nr = 2;
            while (dv_entries->count(age_key) > 0)
            {
                strprintf(&age_key, "%s_%d", age_base_key.c_str(), age_duplicate_nr);
                age_duplicate_nr++;
            }

            // Same combinables as the reading itself, so import and export stay apart here too.
            set<VIFCombinable> age_combinable_vifs = combinableVifsWithoutProfileMarkers(entry);
            age_combinable_vifs.insert(VIFCombinable::Synthetic);
            set<uint16_t> no_age_combinable_vifs_raw;

            auto age_insert_res = dv_entries->emplace(age_key,
                                  std::make_pair(offset,
                                         DVEntry(offset,
                                                 DifVifKey(age_key),
                                                 entry.measurement_type,
                                                 Vif(0x74),
                                                 std::move(age_combinable_vifs),
                                                 std::move(no_age_combinable_vifs_raw),
                                                 StorageNr(storage_nr),
                                                 entry.tariff_nr,
                                                 SubUnitNr(synthetic_subunit),
                                                 age_hex)));
            assert(age_insert_res.second);
            debug("(dvparser) inserted synthetic actuality duration %s\n", age_key.c_str());
        }

        synthetic_index++;
    };

    if (has_inverse_compact || has_compact_with_register)
    {
        for (size_t i = data_start; i + (size_t)slot_bytes <= payload.size(); i += slot_bytes)
            add_slot(i);
    }
    else
    {
        for (size_t end = payload.size(); end >= data_start + (size_t)slot_bytes; end -= slot_bytes)
            add_slot(end - slot_bytes);
    }
}

static void addSyntheticCompactProfileEntries(unordered_map<string,pair<int,DVEntry>> *dv_entries)
{
    // Collect the profiles first, the expansion inserts into the map and must not run while
    // iterating it. Expand them in telegram order, so that the _2, _3 suffixes of the generated
    // keys stay the same as when every profile was expanded right after it was parsed.
    vector<pair<int,string>> profiles;
    for (auto &kv : *dv_entries)
    {
        const set<VIFCombinable> &vc = kv.second.second.combinable_vifs;
        if (vc.count(VIFCombinable::CompactProfile) > 0 ||
            vc.count(VIFCombinable::CompactProfileWithRegister) > 0 ||
            vc.count(VIFCombinable::InverseCompactProfile) > 0)
        {
            profiles.push_back({ kv.second.first, kv.first });
        }
    }
    sort(profiles.begin(), profiles.end());

    for (auto &p : profiles)
    {
        addSyntheticCompactProfileEntriesFor(dv_entries, p.first, (*dv_entries)[p.second].second);
    }
}

void registerCompactFormatForMVT(MVT mvt, uint16_t sig, vector<uchar> difvif)
{
    uint32_t key = (uint32_t(mvt.mfct & 0x7fff) << 8) | uint32_t(mvt.type);
    mt_to_compact_formats_[key][sig] = std::move(difvif);
    debug("(dvparser) registered compact frame format sig=%04x for mfct=%04x type=%02x\n", sig, mvt.mfct, mvt.type);
}

bool lookupCompactFormat(MVT mvt, uint16_t sig, vector<uchar> &format_bytes)
{
    uint32_t key = (uint32_t(mvt.mfct & 0x7fff) << 8) | uint32_t(mvt.type);
    auto it = mt_to_compact_formats_.find(key);
    if (it != mt_to_compact_formats_.end())
    {
        auto jt = it->second.find(sig);
        if (jt != it->second.end())
        {
            debug("(dvparser) found pre-declared format for sig=%04x mfct=%04x type=%02x\n", sig, mvt.mfct, mvt.type);
            format_bytes = jt->second;
            return true;
        }
    }
    if (hash_to_format_.count(sig) == 0)
    {
        debug("(dvparser) no compact frame format found for sig=%04x mfct=%04x type=%02x\n", sig, mvt.mfct, mvt.type);
        return false;
    }
    debug("(dvparser) found runtime-learned format for sig=%04x\n", sig);
    format_bytes = hash_to_format_[sig];
    return true;
}

static const char hex_upper[] = "0123456789ABCDEF";

bool parseDV(Telegram *t,
             vector<uchar> &databytes,
             vector<uchar>::iterator data,
             size_t data_len,
             unordered_map<string,pair<int,DVEntry>> *dv_entries,
             vector<uchar>::iterator *format,
             size_t format_len,
             uint16_t *format_hash,
             uint16_t *full_frame_crc)
{
    vector<uchar> reconstructed_full_frame;
    unordered_map<string,int> dv_count;
    vector<uchar> format_bytes;
    vector<uchar> id_bytes;
    vector<uchar> data_bytes;
    string dv, key;
    size_t start_parse_here = t->parsed.size();
    vector<uchar>::iterator data_start = data;
    vector<uchar>::iterator data_end = data+data_len;
    vector<uchar>::iterator format_end;
    bool data_has_difvifs = true;
    bool variable_length = false;
    int force_mfct_index = t->force_mfct_index;

    if (format == NULL) {
        // No format string was supplied, we therefore assume
        // that the difvifs necessary to parse the data is
        // part of the data! This is the default.
        format = &data;
        format_end = data_end;
#ifdef COLLECT_FILE
        string s = bin2hex(data, data_end, data_len);
        bool ok = appendFile(COLLECT_FILE, s);
        if (!ok) fprintf(stderr, "Failed to append to " COLLECT_FILE ".\n");
#endif
    } else {
        // A format string has been supplied. The data is compressed,
        // and can only be decoded using the supplied difvifs.
        // Since the data does not have the difvifs.
        data_has_difvifs = false;
        format_end = *format+format_len;
        string s = bin2hex(*format, format_end, format_len);
        debug("(dvparser) using format \"%s\"\n", s.c_str());
    }

    dv_entries->clear();

    // Data format is:

    // DIF byte (defines how the binary data bits should be decoded and howy man data bytes there are)
    // Sometimes followed by one or more dife bytes, if the 0x80 high bit is set.
    // The last dife byte does not have the 0x80 bit set.

    // VIF byte (defines what the decoded value means, water,energy,power,etc.)
    // Sometimes followed by one or more vife bytes, if the 0x80 high bit is set.
    // The last vife byte does not have the 0x80 bit set.

    // Data bytes, the number of data bytes are defined by the dif format.
    // Or if the dif says variable length, then the first data byte specifies the number of data bytes.

    // DIF again...

    // A Dif(Difes)Vif(Vifes) identifier can be for example be the 02FF20 for the Multical21
    // vendor specific status bits. The parser then uses this identifier as a key to store the
    // data bytes in a map. The same identifier could occur several times in a telegram,
    // even though it often don't. Since the first occurence is stored under 02FF20,
    // the second identical identifier stores its data under the key "02FF20_2" etc for 3 and forth...
    // A proper meter would use storagenr etc to differentiate between different measurements of
    // the same value.

    format_bytes.clear();
    id_bytes.clear();
    for (;;)
    {
        id_bytes.clear();
        DEBUG_PARSER("(dvparser debug) Remaining format data %ju\n", std::distance(*format,format_end));
        if (*format == format_end) break;

        if (force_mfct_index != -1)
        {
            // This is an old meter without a proper 0f or other hear start manufacturer data marker.
            int index = std::distance(data_start, data);

            if (index >= force_mfct_index)
            {
                DEBUG_PARSER("(dvparser) manufacturer specific data, parsing is done.\n");
                size_t datalen = std::distance(data, data_end);
                string value = bin2hex(data, data_end, datalen);
                t->addExplanationAndIncrementPos(data, datalen, KindOfData::CONTENT, Understanding::NONE, "manufacturer specific data %s", value.c_str());
                break;
            }
        }

        if (!data_has_difvifs && t->tpl_encrypted_end_offset > 0)
        {
            // A compact frame where the encrypted part is followed by unencrypted records.
            // The encrypted part is padded with 2F idle fillers up to the AES block boundary.
            // Skip the fillers, they are not data for the next record in the format and
            // they are not part of the full frame that the full frame crc is calculated over.
            int index = std::distance(databytes.begin(), data);
            int end = t->tpl_encrypted_end_offset;
            if (index < end && end <= (int)std::distance(databytes.begin(), data_end) &&
                std::all_of(data, databytes.begin()+end, [](uchar c) { return c == 0x2f; }))
            {
                t->addExplanationAndIncrementPos(data, end-index, KindOfData::PROTOCOL, Understanding::FULL,
                                                 "%s skip (idle filler before unencrypted data)",
                                                 bin2hex(data, databytes.begin()+end, end-index).c_str());
            }
        }

        uchar dif = **format;
        vector<uchar>::iterator record_format_start = *format;

        MeasurementType mt = difMeasurementType(dif);
        int datalen = difLenBytes(dif);
        DEBUG_PARSER("(dvparser debug) dif=%02x datalen=%d \"%s\" type=%s\n", dif, datalen, difType(dif).c_str(),
                     measurementTypeName(mt).c_str());

        if (datalen == -2)
        {
            if (dif == 0x0f)
            {
                DEBUG_PARSER("(dvparser) reached dif %02x manufacturer specific data, parsing is done.\n", dif);
                datalen = std::distance(data,data_end);
                string value = bin2hex(data+1, data_end, datalen-1);
                t->mfct_0f_index = 1+std::distance(data_start, data);
                assert(t->mfct_0f_index >= 0);
                set<VIFCombinable> no_combinable_vifs;
                set<uint16_t> no_combinable_vifs_raw;
                key = "0F";
                int offset = start_parse_here+t->mfct_0f_index-1;
                (*dv_entries)[key] = { offset, DVEntry(offset,
                                                       DifVifKey(key),
                                                       MeasurementType::Instantaneous,
                                                       Vif(0x7f),
                                                       no_combinable_vifs,
                                                       no_combinable_vifs_raw,
                                                       StorageNr(0),
                                                       TariffNr(0),
                                                       SubUnitNr(0),
                                                       value) };

                DVEntry *dve = &(*dv_entries)[key].second;

                trace("[DVPARSER] entry %s\n", dve->str().c_str());

                assert(key == dve->dif_vif_key.str());
                t->addExplanationAndIncrementPos(data, datalen, KindOfData::CONTENT, Understanding::NONE, "%02X manufacturer specific data %s", dif, value.c_str());
                break;
            }
            if (dif == 0x1f)
            {
                DEBUG_PARSER("(dvparser) reached dif %02x more records in next telegram.\n", dif);
                datalen = std::distance(data,data_end);
                string value = bin2hex(data+1, data_end, datalen-1);
                t->mfct_0f_index = 1+std::distance(data_start, data);
                t->mfct_1f_index = 1+std::distance(data_start, data);
                assert(t->mfct_0f_index >= 0);
                t->addExplanationAndIncrementPos(data, datalen, KindOfData::CONTENT, Understanding::FULL, "%02X more data in next telegram %s", dif, value.c_str());
                break;
            }
            DEBUG_PARSER("(dvparser) reached unknown dif %02x treating remaining data as manufacturer specific, parsing is done.\n", dif);
            datalen = std::distance(data, data_end);
            assert(datalen > 0);
            string value = bin2hex(data+1, data_end, datalen-1);
            t->mfct_0f_index = 1+std::distance(data_start, data);
            assert(t->mfct_0f_index >= 0);
            t->addExplanationAndIncrementPos(data, datalen, KindOfData::CONTENT, Understanding::NONE, "%02X unknown dif treating remaining data as mfct specific %s", dif, value.c_str());
            break;
        }
        if (dif == 0x2f) {
            if (!data_has_difvifs) reconstructed_full_frame.push_back(dif);
            t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL, "%02X skip", dif);
            DEBUG_PARSER("\n");
            continue;
        }
        if (datalen == -1) {
            variable_length = true;
        } else {
            variable_length = false;
        }
        if (data_has_difvifs) {
            format_bytes.push_back(dif);
            id_bytes.push_back(dif);
            t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL, "%02X dif (%s)", dif, difType(dif).c_str());
        } else {
            id_bytes.push_back(**format);
            (*format)++;
        }


        int difenr = 0;
        int subunit = 0;
        int tariff = 0;
        int lsb_of_storage_nr = (dif & 0x40) >> 6;
        uint64_t storage_nr = lsb_of_storage_nr;

        bool has_another_dife = (dif & 0x80) == 0x80;

        while (has_another_dife)
        {
            if (difenr >= 10) { debug("(dvparser) warning: too many dife found!\n"); break; }
            if (*format == format_end) { debug("(dvparser) warning: unexpected end of data (dife expected)\n"); break; }

            // The maximum number of bits for a storage nr is 41. dif (1 bit) + 10 difes (4 bit each)
            // This is just silly that would allow for 2199023255552 storages.
            // The other values do fit in normal 32 bit ints.

            assert(difenr < 10);
            assert(difenr >= 0);
            uchar dife = **format;
            int subunit_bit = (dife & 0x40) >> 6;
            subunit |= subunit_bit << difenr;
            int tariff_bits = (dife & 0x30) >> 4;
            tariff |= tariff_bits << (difenr*2);
            uint64_t storage_nr_bits = (dife & 0x0f);
            storage_nr |= storage_nr_bits << (1+difenr*4);

            DEBUG_PARSER("(dvparser debug) dife=%02x (subunit=%d tariff=%d storagenr=%" PRIu64 ")\n", dife, subunit, tariff, storage_nr);

            if (data_has_difvifs)
            {
                format_bytes.push_back(dife);
                id_bytes.push_back(dife);
                t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                 "%02X dife (subunit=%d tariff=%d storagenr=%" PRIu64 ")",
                                                 dife, subunit, tariff, storage_nr);
            }
            else
            {
                id_bytes.push_back(**format);
                (*format)++;
            }

            has_another_dife = (dife & 0x80) == 0x80;
            difenr++;
        }

        if (*format == format_end) { debug("(dvparser) warning: unexpected end of data (vif expected)\n"); break; }

        uchar vif = **format;
        int full_vif = vif & 0x7f;
        bool extension_vif = false;
        int combinable_full_vif = 0;
        bool combinable_extension_vif = false;
        set<VIFCombinable> found_combinable_vifs;
        set<uint16_t> found_combinable_vifs_raw;

        DEBUG_PARSER("(dvparser debug) vif=%04x \"%s\"\n", vif, vifType(vif).c_str());

        if (data_has_difvifs)
        {
            format_bytes.push_back(vif);
            id_bytes.push_back(vif);
            t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                             "%02X vif (%s)", vif, vifType(vif).c_str());
        } else
        {
            id_bytes.push_back(**format);
            (*format)++;
        }

        // Check if this is marker for one of the extended sets of vifs: first, second and third or manufacturer.
        if (vif == 0xfb || vif == 0xfd || vif == 0xef || vif == 0xff)
        {
            // Extension vifs.
            full_vif <<= 8;
            extension_vif = true;
        }

        // Grabbing a variable length vif. This does not currently work
        // with the compact format. Should the high bit be set here?
        // One meter (qsmoke) does not set the high bit, since the next byte is not strictly a vife, it is a length byte.
        // Another meter does set the hight bit....
        // We accept both hear, I do not yet know what the standard says.
        if (vif == 0x7c || vif == 0xfc)
        {
            DEBUG_PARSER("(dvparser debug) variable length vif found\n");
            if (*format == format_end) { debug("(dvparser) warning: unexpected end of data (vif varlen expected)\n"); break; }
            uchar viflen = **format;
            id_bytes.push_back(viflen);
            t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                             "%02X viflen (%d)", viflen, viflen);
            for (uchar i = 0; i < viflen; ++i)
            {
                if (*format == format_end) { debug("(dvparser) warning: unexpected end of data (vif varlen byte %d/%d expected)\n",
                                                   i+1, viflen); break; }
                uchar v = **format;
                t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                 "%02X vif (%c)", v, v);
                id_bytes.push_back(v);
            }
        }

        // Do we have another vife byte? We better have one, if extension_vif is true.
        bool has_another_vife = (vif & 0x80) == 0x80;
        int num_vife = 0;

        while (has_another_vife)
        {
            num_vife++;
            if (num_vife > 10) { debug("(dvparser) warning: too many vife found!\n"); break; }

            if (*format == format_end) { debug("(dvparser) warning: unexpected end of data (vife expected)\n"); break; }

            uchar vife = **format;
            DEBUG_PARSER("(dvparser debug) vife=%02x (%s)\n", vife, vifeType(dif, vif, vife).c_str());

            if (data_has_difvifs)
            {
                // Collect the difvifs to create signature for future use.
                format_bytes.push_back(vife);
                id_bytes.push_back(vife);
            }
            else
            {
                // Reuse the existing
                id_bytes.push_back(**format);
                (*format)++;
            }

            has_another_vife = (vife & 0x80) == 0x80;

            if (extension_vif)
            {
                // First vife after the extension marker is the real vif.
                full_vif |= (vife & 0x7f);
                extension_vif = false;
                if (data_has_difvifs)
                {
                    t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                     "%02X vife (%s)", vife, vifeType(dif, vif, vife).c_str());
                }
            }
            else
            {
                if (combinable_extension_vif)
                {
                    // First vife after the combinable extension marker is the real vif.
                    combinable_full_vif |= (vife & 0x7f);
                    combinable_extension_vif = false;
                    VIFCombinable vc = toVIFCombinable(combinable_full_vif);
                    found_combinable_vifs.insert(vc);
                    found_combinable_vifs_raw.insert(combinable_full_vif);

                    if (data_has_difvifs)
                    {
                        t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                         "%02X combinable extension vife (%s)", vife, toString(vc));
                    }
                }
                else
                {
                    combinable_full_vif = vife & 0x7f;
                    // Check if this is marker for one of the extended combinable vifs
                    if (combinable_full_vif == 0x7c || combinable_full_vif == 0x7f)
                    {
                        combinable_full_vif <<= 8;
                        combinable_extension_vif = true;
                        VIFCombinable vc = toVIFCombinable(vife & 0x7f);
                        if (data_has_difvifs)
                        {
                            t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                             "%02X combinable vif (%s)", vife, toString(vc));
                        }
                    }
                    else
                    {
                        VIFCombinable vc = toVIFCombinable(combinable_full_vif);
                        found_combinable_vifs.insert(vc);
                        found_combinable_vifs_raw.insert(combinable_full_vif);

                        if (data_has_difvifs)
                        {
                            int exp = 0;
                            if (combinableScaleExponent(combinable_full_vif, &exp))
                            {
                                t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                                 "%02X combinable vif (%s scale 10%s)", vife, toString(vc),
                                                                 to_superscript((int8_t)exp).c_str());
                            }
                            else
                            {
                                t->addExplanationAndIncrementPos(*format, 1, KindOfData::PROTOCOL, Understanding::FULL,
                                                                 "%02X combinable vif (%s)", vife, toString(vc));
                            }
                        }
                    }
                }
            }
        }

        dv.clear();
        dv.reserve(id_bytes.size()*2);
        for (uchar c : id_bytes) {
            dv.push_back(hex_upper[c >> 4]);
	    dv.push_back(hex_upper[c & 0x0f]);
        }
        DEBUG_PARSER("(dvparser debug) key \"%s\"\n", dv.c_str());

        int count = ++dv_count[dv];
        if (count > 1) {
            strprintf(&key, "%s_%d", dv.c_str(), count);
        } else {
            strprintf(&key, "%s", dv.c_str());
        }
        // A synthetic compact-profile expansion should never generate keys that can
        // exist in a normal telegra, since wmbusmeters adds the wmbusmeters specific Synthetic
        // combinable 0x7ff7 to the synthetic entries.
        // However, if a telegram encodes such combinables, it might, the emplace might fail.
        // We skip past any such collision here.
        while (dv_entries->count(key) != 0) {
            ++count;
            strprintf(&key, "%s_%d", dv.c_str(), count);
            warning("(dvparser) conflict where telegram uses wmbusmeters specific combinable 0x7ff7\n");
        }
        dv_count[dv] = count;
        DEBUG_PARSER("(dvparser debug) DifVif key is %s\n", key.c_str());

        if (!data_has_difvifs) reconstructed_full_frame.insert(reconstructed_full_frame.end(), record_format_start, *format);
        vector<uchar>::iterator record_data_start = data;

        int remaining = std::distance(data, data_end);
        if (remaining < 1)
        {
            debug("(dvparser) warning: unexpected end of data\n");
            break;
        }

        int lvar = -1;
        if (variable_length) {
            DEBUG_PARSER("(dvparser debug) varlen %02x\n", *(data+0));
            lvar = *(data);
            datalen = lvarLenBytes(lvar);
            if (datalen < 0)
            {
                // A reserved LVAR leaves the length unknown, nothing after it can be found.
                t->addExplanationAndIncrementPos(data, 1, KindOfData::PROTOCOL, Understanding::NONE, "%02X varlen reserved", lvar);
                debug("(dvparser) warning: reserved lvar %02x\n", lvar);
                break;
            }
            t->addExplanationAndIncrementPos(data, 1, KindOfData::PROTOCOL, Understanding::FULL, "%02X varlen=%d %s", lvar, datalen, lvarType(lvar));
            remaining--; // Drop the length byte.
        }
        DEBUG_PARSER("(dvparser debug) remaining data %d len=%d\n", remaining, datalen);
        if (remaining < datalen)
        {
            debug("(dvparser) warning: unexpected end of data\n");
            datalen = remaining-1;
        }

        string value = bin2hex(data, data_end, datalen);
        int offset = start_parse_here+data-data_start;

        auto insert_res = dv_entries->emplace(key,
                              std::make_pair(offset,
                                     DVEntry(offset,
                                         key,
                                         mt,
                                         Vif(full_vif),
                                         std::move(found_combinable_vifs),
                                         std::move(found_combinable_vifs_raw),
                                         StorageNr(storage_nr),
                                         TariffNr(tariff),
                                         SubUnitNr(subunit),
                                         value)));
        assert(insert_res.second);
        auto &entry = insert_res.first->second;
        DVEntry *dve = &entry.second;
        dve->lvar = lvar;

        trace("[DVPARSER] entry %s\n", dve->str().c_str());

        assert(key == dve->dif_vif_key.str());

        if (value.length() > 0) {
            // This call increments data with datalen.
            t->addExplanationAndIncrementPos(data, datalen, KindOfData::CONTENT, Understanding::NONE, "%s", value.c_str());
            DEBUG_PARSER("(dvparser debug) data \"%s\"\n\n", value.c_str());
        }
        if (!data_has_difvifs) reconstructed_full_frame.insert(reconstructed_full_frame.end(), record_data_start, data);
        if (remaining == datalen || data == databytes.end()) {
            // We are done here!
            break;
        }
    }

    // Expand the compact profiles only now that every record is known. The base value, base time
    // and actuality duration they refer to may come after the profile, eg. OMS Vol.2 Annex N.13
    // and the Apator TAF7 telegrams send the actuality duration last.
    addSyntheticCompactProfileEntries(dv_entries);

    if (!data_has_difvifs && full_frame_crc != NULL)
    {
        *full_frame_crc = crc16_EN13757(safeButUnsafeVectorPtr(reconstructed_full_frame), reconstructed_full_frame.size());
    }

    if (data_has_difvifs) {
        size_t format_bytes_len = format_bytes.size();

        if (format_bytes_len != 0) {
            uint16_t hash = crc16_EN13757(safeButUnsafeVectorPtr(format_bytes), format_bytes_len);

            if (hash_to_format_.count(hash) == 0) {
                hash_to_format_[hash] = format_bytes;
                debug("(dvparser) found new format \"%s\" with hash %x, remembering!\n", bin2hex(format_bytes).c_str(), hash);
            }
        }
    }

    return true;
}

int difNameToNr(const char *dif)
{
    if (!strcmp(dif, "int8")) return 0x1;
    if (!strcmp(dif, "int16")) return 0x2;
    if (!strcmp(dif, "int24")) return 0x3;
    if (!strcmp(dif, "int32")) return 0x4;
    if (!strcmp(dif, "real32")) return 0x5;
    if (!strcmp(dif, "int48")) return 0x6;
    if (!strcmp(dif, "int64")) return 0x7;
    if (!strcmp(dif, "bcd2")) return 0x9;
    if (!strcmp(dif, "bcd4")) return 0xA;
    if (!strcmp(dif, "bcd6")) return 0xB;
    if (!strcmp(dif, "bcd8")) return 0xC;
    if (!strcmp(dif, "bcd12")) return 0xE;
    return 0;
}

int measurementTypeToNr(const char *mt)
{
    if (!strcmp(mt, "Instantaneous")) return 0x00;
    if (!strcmp(mt, "Maximum")) return 0x10;
    if (!strcmp(mt, "Minimum")) return 0x20;
    if (!strcmp(mt, "ValueDuringErrorState")) return 0x20;
    return 0;
}

int vifRangeAndUnitToNr(const char *vif_range, const char *unit)
{
    if (!strcmp(vif_range, "Volume"))
    {
        if (!strcmp(unit, "m3"))
        {
            return 0x16;
        }
        if (!strcmp(unit, "l"))
        {
            return 0x13;
        }
    }
    if (!strcmp(vif_range, "Energy"))
    {
        if (!strcmp(unit, "m3"))
        {
            return 0x16;
        }
        if (!strcmp(unit, "l"))
        {
            return 0x13;
        }
    }
    return 0;
}

string generate_dif_vif_key(const char *dif, const char *vif_range, const char *unit)
{
    int dif_byte = difNameToNr(dif);
    int vif_byte = vifRangeAndUnitToNr(vif_range, unit);

    return tostrprintf("%02X%02X", dif_byte, vif_byte);
}

struct OffsetEntries {
    Telegram *telegram;
    int offset;
    unordered_map<string,pair<int,DVEntry>> *dv_entries;
};
typedef OffsetEntries OffsetEntries;

void add_value(XMQQuery *q, XMQNode *node, OffsetEntries *oe)
{
    Telegram *t = oe->telegram;
    int offset = oe->offset;
    unordered_map<string,pair<int,DVEntry>> *dv_entries = oe->dv_entries;

    const char *difvifkey_s = NULL;
    XMQStatus rc = xmqGetStringRel(q, "@dvk", node, &difvifkey_s);
    if (rc != XMQ_OK)
    {
        warning("(ixml) cannot read the dvk: %s", xmqQueryError(q));
        return;
    }
    string difvifkey = difvifkey_s;

    const char *hex = NULL;
    rc = xmqGetStringRel(q, ".", node, &hex);
    if (rc != XMQ_OK)
    {
        warning("(ixml) cannot read the value of dvk %s: %s", difvifkey.c_str(), xmqQueryError(q));
        return;
    }
    string value = hex;

    // The offset is only used for the explanations, it is 0 when missing.
    int32_t o = 0;
    rc = xmqGetIntRel(q, "@off", node, &o);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND)
    {
        warning("(ixml) cannot read the offset of dvk %s: %s", difvifkey.c_str(), xmqQueryError(q));
    }
    o = o/2;

    DifVifKey dvk(difvifkey);

    (*dv_entries)[difvifkey] = { offset+o, DVEntry(offset+o,
                                               dvk.str(),
                                               dvk.measurementType(),
                                               Vif(dvk.vif()),
                                               {},
                                               {},
                                               dvk.storageNr(),
                                               dvk.tariffNr(),
                                               dvk.subUnitNr(),
                                               value) };

    t->addSpecialExplanation(offset+o, value.length()/2, KindOfData::CONTENT, Understanding::FULL, "*** %s", value.c_str());
}

void update_offset(XMQQuery *q, XMQNode *node)
{
    XMQNode *o = NULL;
    XMQStatus rc = xmqGetNodeRel(q, "@off", node, &o);
    if (rc != XMQ_OK) return;
    const char *c = xmqGetContent(o);
    fprintf(stderr, "UPDATTO %s\n", c);
    xmqSetContent(o, c);
}

bool parseWithIXML(Telegram *t,
                   int offset,
                   std::string hex,
                   XMQDoc *ixml_grammar,
                   std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries)
{
    XMQDoc *decode = NULL;
    XMQStatus rc = xmqNewDoc(&decode);
    assert(rc == XMQ_OK);
    bool b = xmqParseBufferWithIXML(decode,
                                    hex.c_str(),
                                    NULL,
                                    ixml_grammar,
                                    0) == XMQ_OK;

    // Add off=12 attributes so that we can print
    // explanations that map to the original telegram.
    xmqAnnotateOffsets(decode, "off", NULL);

    if (isDebugEnabled() || t->beingAnalyzed())
    {
        XMQOutputSettings *os = NULL;
        rc = xmqNewOutputSettings(&os);
        assert(rc == XMQ_OK);
        char *start;
        char *stop;
        xmqSetupPrintMemory(os, &start, &stop);
        xmqPrint(decode, os);
        xmqFreeOutputSettings(os);
        debug("(ixml) decoded:\n%s", start);
        t->addIXMLExplanation(offset, start);
        free(start);
    }

    OffsetEntries oe { t, offset, dv_entries };

    // The query keeps the strings read by add_value, they are copied before it is freed.
    XMQQuery *q = NULL;
    XMQSelection *sel = NULL;
    rc = xmqNewQuery(decode, NULL, &q);
    if (rc == XMQ_OK) rc = xmqSelect(decode, "//*[@dvk]", &sel);
    if (rc == XMQ_OK)
    {
        XMQNode *node = NULL;
        while (xmqSelectionNext(sel, &node)) add_value(q, node, &oe);
    }
    else
    {
        const char *err = sel ? xmqSelectionError(sel) : NULL;
        warning("(ixml) cannot select the dvk values: %s\n", err ? err : "out of memory");
    }

    xmqFreeSelection(sel);
    xmqFreeQuery(q);
    xmqFreeDoc(decode);

    return b;
}

bool hasKey(std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries, std::string key)
{
    return dv_entries->count(key) > 0;
}

bool findKey(MeasurementType mit, VIFRange vif_range, StorageNr storagenr, TariffNr tariffnr,
             std::string *key, std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries)
{
    return findKeyWithNr(mit, vif_range, storagenr, tariffnr, 1, key, dv_entries);
}

bool findKeyWithNr(MeasurementType mit, VIFRange vif_range, StorageNr storagenr, TariffNr tariffnr, int nr,
                   std::string *key, std::unordered_map<std::string,std::pair<int,DVEntry>> *dv_entries)
{
    /*debug("(dvparser) looking for type=%s vifrange=%s storagenr=%" PRIu64 " tariffnr=%d\n",
      measurementTypeName(mit).c_str(), toString(vif_range), storagenr.intValue(), tariffnr.intValue());*/

    for (auto& v : *dv_entries)
    {
        MeasurementType ty = v.second.second.measurement_type;
        Vif vi = v.second.second.vif;
        StorageNr sn = v.second.second.storage_nr;
        TariffNr tn = v.second.second.tariff_nr;

        /* debug("(dvparser) match? %s type=%s vife=%x (%s) and storagenr=%" PRIu64 "\n",
              v.first.c_str(),
              measurementTypeName(ty).c_str(), vi.intValue(), storagenr, sn);*/

        if (isInsideVIFRange(vi, vif_range) &&
            (mit == MeasurementType::Instantaneous || mit == ty) &&
            (storagenr == AnyStorageNr || storagenr == sn) &&
            (tariffnr == AnyTariffNr || tariffnr == tn))
        {
            *key = v.first;
            nr--;
            if (nr <= 0) return true;
            debug("(dvparser) found key %s for type=%s vif=%x storagenr=%" PRIu64 "\n",
                  v.first.c_str(), measurementTypeName(ty).c_str(),
                  vi.intValue(), storagenr.uint64Value());
        }
    }
    return false;
}

void extractDV(DifVifKey &dvk, uchar *dif, int *vif, bool *has_difes, bool *has_vifes,
               MeasurementType *measurement_type,
               StorageNr *storage_nr,
               TariffNr *tariff_nr,
               SubUnitNr *subunit_nr)
{
    string tmp = dvk.str();
    extractDV(tmp, dif, vif, has_difes, has_vifes, measurement_type, storage_nr, tariff_nr, subunit_nr);
}

void extractDV(string &s, uchar *dif, int *vif, bool *has_difes, bool *has_vifes,
               MeasurementType *measurement_type,
               StorageNr *storage_nr,
               TariffNr *tariff_nr,
               SubUnitNr *subunit_nr)
{
    vector<uchar> bytes;
    hex2bin(s, &bytes);
    size_t i = 0;
    *has_difes = false;
    *has_vifes = false;
    if (bytes.size() == 0)
    {
        *dif = 0;
        *vif = 0;
        return;
    }

    *dif = bytes[i];
    uint64_t lsb_of_storage_nr = (*dif & 0x40) >> 6;
    uint64_t storage = lsb_of_storage_nr;
    int difenr = 0;
    int subunit = 0;
    int tariff = 0;
    *measurement_type = difMeasurementType(*dif);
    while (i < bytes.size() && (bytes[i] & 0x80))
    {
        // There should never be more than 10 dife:s, but we need to skip them
        // to get to the vif, if for some reason someone has managed to store
        // too many dife:s here.
        i++;
        if (difenr < 10)
        {
            int dife = bytes[i];
            int subunit_bit = (dife & 0x40) >> 6;
            subunit |= subunit_bit << difenr;
            int tariff_bits = (dife & 0x30) >> 4;
            tariff |= tariff_bits << (difenr*2);
            uint64_t storage_nr_bits = (dife & 0x0f);
            storage |= storage_nr_bits << (1+difenr*4);
            *has_difes = true;
        }
        difenr++;
    }
    i++;

    *storage_nr = StorageNr(storage);
    *tariff_nr = TariffNr(tariff);
    *subunit_nr = SubUnitNr(subunit);

    if (i >= bytes.size())
    {
        *vif = 0;
        return;
    }

    *vif = bytes[i];
    if (*vif == 0xfb || // first extension
        *vif == 0xfd || // second extensio
        *vif == 0xef || // third extension
        *vif == 0xff)   // vendor extension
    {
        if (i+1 < bytes.size())
        {
            // Create an extended vif, like 0xfd31 for example.
            *vif = bytes[i] << 8 | bytes[i+1];
            i++;
        }
    }

    while (i < bytes.size() && (bytes[i] & 0x80))
    {
        i++;
        *has_vifes = true;
    }
}

bool extractDVuint8(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                    string key,
                    int *offset,
                    uchar *value)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract uint8 from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        *value = 0;
        return false;
    }

    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;
    vector<uchar> v;
    hex2bin(p.second.value, &v);

    *value = v[0];
    return true;
}

bool extractDVuint16(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                     string key,
                     int *offset,
                     uint16_t *value)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract uint16 from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        *value = 0;
        return false;
    }

    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;
    vector<uchar> v;
    hex2bin(p.second.value, &v);

    *value = v[1]<<8 | v[0];
    return true;
}

bool extractDVuint24(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                     string key,
                     int *offset,
                     uint32_t *value)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract uint24 from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        *value = 0;
        return false;
    }

    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;
    vector<uchar> v;
    hex2bin(p.second.value, &v);

    *value = v[2] << 16 | v[1]<<8 | v[0];
    return true;
}

bool extractDVuint32(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                     string key,
                     int *offset,
                     uint32_t *value)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract uint32 from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        *value = 0;
        return false;
    }

    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;
    vector<uchar> v;
    hex2bin(p.second.value, &v);

    *value = (uint32_t(v[3]) << 24) |  (uint32_t(v[2]) << 16) | (uint32_t(v[1])<<8) | uint32_t(v[0]);
    return true;
}

bool extractDVdouble(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                     string key,
                     int *offset,
                     double *value,
                     bool auto_scale,
                     bool force_unsigned)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract double from non-existant key \"%s\"\n", key.c_str());
        *offset = 0;
        *value = 0;
        return false;
    }
    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;

    if (p.second.value.length() == 0) {
        verbose("(dvparser) warning: key found but no data  \"%s\"\n", key.c_str());
        *offset = 0;
        *value = 0;
        return false;
    }

    return p.second.extractDouble(value, auto_scale, force_unsigned);
}

bool checkSizeHex(size_t expected_len, DifVifKey &dvk, string &v)
{
    if (v.length() == expected_len) return true;

    warning("(dvparser) bad decode since difvif %s expected %zu hex chars but got \"%s\"\n",
            dvk.str().c_str(), expected_len, v.c_str());
    return false;
}

bool is_all_F(string &v)
{
    for (size_t i = 0; i < v.length(); ++i)
    {
        if (v[i] != 'F') return false;
    }
    return true;
}

bool combinableScaleExponent(uint16_t raw_combinable, int *exp)
{
    if (raw_combinable >= 0x70 && raw_combinable <= 0x77)
    {
        *exp = (int)(raw_combinable & 0x07) - 6;
        return true;
    }
    if (raw_combinable == 0x7d)
    {
        *exp = 3;
        return true;
    }
    return false;
}

double DVEntry::combinableScale()
{
    double scale = 1.0;
    for (uint16_t raw : combinable_vifs_raw)
    {
        int exp = 0;
        if (combinableScaleExponent(raw, &exp)) scale *= pow(10.0, exp);
    }
    return scale;
}

bool DVEntry::extractDouble(double *out, bool auto_scale, bool force_unsigned)
{
    int t = dif_vif_key.dif() & 0xf;
    if (t == 0xd && isTypeM())
    {
        // A relative Type M date/time is a duration in seconds, the vif has no scale for it.
        vector<uchar> v;
        hex2bin(value, &v);
        return decodeTypeMDuration(v, out);
    }
    if (t == 0x0 ||
        t == 0x8 ||
        t == 0xd ||
        t == 0xf)
    {
        // Cannot extract from nothing, selection for readout, variable length or special.
        // Variable length is used for compact varlen history. Should be added in the future.
        return false;
    }
    else
    if (t == 0x1 || // 8 Bit Integer/Binary
        t == 0x2 || // 16 Bit Integer/Binary
        t == 0x3 || // 24 Bit Integer/Binary
        t == 0x4 || // 32 Bit Integer/Binary
        t == 0x6 || // 48 Bit Integer/Binary
        t == 0x7)   // 64 Bit Integer/Binary
    {
        vector<uchar> v;
        hex2bin(value, &v);
        uint64_t raw = 0;
        bool negate = false;
        uint64_t negate_mask = 0;
        if (t == 0x1) {
            if (!checkSizeHex(2, dif_vif_key, value)) return false;
            assert(v.size() == 1);
            raw = v[0];
            if (!force_unsigned && (raw & (uint64_t)0x80UL) != 0) { negate = true; negate_mask = ~((uint64_t)0)<<8; }
        } else if (t == 0x2) {
            if (!checkSizeHex(4, dif_vif_key, value)) return false;
            assert(v.size() == 2);
            raw = v[1]*256 + v[0];
            if (!force_unsigned && (raw & (uint64_t)0x8000UL) != 0) { negate = true; negate_mask = ~((uint64_t)0)<<16; }
        } else if (t == 0x3) {
            if (!checkSizeHex(6, dif_vif_key, value)) return false;
            assert(v.size() == 3);
            raw = v[2]*256*256 + v[1]*256 + v[0];
            if (!force_unsigned && (raw & (uint64_t)0x800000UL) != 0) { negate = true; negate_mask = ~((uint64_t)0)<<24; }
        } else if (t == 0x4) {
            if (!checkSizeHex(8, dif_vif_key, value)) return false;
            assert(v.size() == 4);
            raw = ((unsigned int)v[3])*256*256*256
                + ((unsigned int)v[2])*256*256
                + ((unsigned int)v[1])*256
                + ((unsigned int)v[0]);
            if (!force_unsigned && (raw & (uint64_t)0x80000000UL) != 0) { negate = true; negate_mask = ~((uint64_t)0)<<32; }
        } else if (t == 0x6) {
            if (!checkSizeHex(12, dif_vif_key, value)) return false;
            assert(v.size() == 6);
            raw = ((uint64_t)v[5])*256*256*256*256*256
                + ((uint64_t)v[4])*256*256*256*256
                + ((uint64_t)v[3])*256*256*256
                + ((uint64_t)v[2])*256*256
                + ((uint64_t)v[1])*256
                + ((uint64_t)v[0]);
            if (!force_unsigned && (raw & (uint64_t)0x800000000000UL) != 0) { negate = true; negate_mask = ~((uint64_t)0)<<48; }
        } else if (t == 0x7) {
            if (!checkSizeHex(16, dif_vif_key, value)) return false;
            assert(v.size() == 8);
            raw = ((uint64_t)v[7])*256*256*256*256*256*256*256
                + ((uint64_t)v[6])*256*256*256*256*256*256
                + ((uint64_t)v[5])*256*256*256*256*256
                + ((uint64_t)v[4])*256*256*256*256
                + ((uint64_t)v[3])*256*256*256
                + ((uint64_t)v[2])*256*256
                + ((uint64_t)v[1])*256
                + ((uint64_t)v[0]);
            if (!force_unsigned && (raw & (uint64_t)0x8000000000000000UL) != 0) { negate = true; negate_mask = 0; }
        }
        double scale = 1.0;
        double draw = (double)raw;
        if (negate)
        {
            draw = (double)((int64_t)(negate_mask | raw));
        }
        // Convert the value to wmbusmeters standardized unit for the vif.
        if (auto_scale) scale = vifScale(dif_vif_key.vif()) / combinableScale();
        *out = (draw) / scale;
    }
    else
    if (t == 0x9 || // 2 digit BCD
        t == 0xA || // 4 digit BCD
        t == 0xB || // 6 digit BCD
        t == 0xC || // 8 digit BCD
        t == 0xE)   // 12 digit BCD
    {
        // Negative BCD values are always visible in bcd. I.e. they are always signed.
        // Ignore assumption on signedness.
        // 74140000 -> 00001474
        string& v = value;
        uint64_t raw = 0;
        bool negate = false;

        if (is_all_F(v))
        {
            *out = std::nan("");
            return false;
        }
        for (size_t i = 0; i < v.size(); ++i)
        {
            // Only the most significant nibble may be F, denoting a negative BCD.
            if (v[i] >= '0' && v[i] <= '9') continue;
            if (i + 2 == v.size() && v[i] == 'F') continue;
            // Publish an unavailable reading, replacing any previously valid value.
            *out = std::nan("");
            return true;
        }
        if (t == 0x9) {
            if (!checkSizeHex(2, dif_vif_key, v)) return false;
            if (v[0] == 'F') { negate = true; v[0] = '0'; }
            raw = (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xA) {
            if (!checkSizeHex(4, dif_vif_key, v)) return false;
            if (v[2] == 'F') { negate = true; v[2] = '0'; }
            raw = (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xB) {
            if (!checkSizeHex(6, dif_vif_key, v)) return false;
            if (v[4] == 'F') { negate = true; v[4] = '0'; }
            raw = (v[4]-'0')*10*10*10*10*10 + (v[5]-'0')*10*10*10*10
                + (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xC) {
            if (!checkSizeHex(8, dif_vif_key, v)) return false;
            if (v[6] == 'F') { negate = true; v[6] = '0'; }
            raw = (v[6]-'0')*10*10*10*10*10*10*10 + (v[7]-'0')*10*10*10*10*10*10
                + (v[4]-'0')*10*10*10*10*10 + (v[5]-'0')*10*10*10*10
                + (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xE) {
            if (!checkSizeHex(12, dif_vif_key, v)) return false;
            if (v[10] == 'F') { negate = true; v[10] = '0'; }
            raw =(v[10]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10*10*10 + (v[11]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10*10
                + (v[8]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10 + (v[9]-'0')*((uint64_t)10)*10*10*10*10*10*10*10
                + (v[6]-'0')*((uint64_t)10)*10*10*10*10*10*10 + (v[7]-'0')*((uint64_t)10)*10*10*10*10*10
                + (v[4]-'0')*((uint64_t)10)*10*10*10*10 + (v[5]-'0')*((uint64_t)10)*10*10*10
                + (v[2]-'0')*((uint64_t)10)*10*10 + (v[3]-'0')*((uint64_t)10)*10
                + (v[0]-'0')*((uint64_t)10) + (v[1]-'0');
        }
        double scale = 1.0;
        double draw = (double)raw;
        if (negate)
        {
            draw = (double)draw * -1;
        }
        if (auto_scale) scale = vifScale(dif_vif_key.vif()) / combinableScale();
        *out = (draw) / scale;
    }
    else
    if (t == 0x5) // 32 Bit Real
    {
        vector<uchar> v;
        hex2bin(value, &v);
        if (!checkSizeHex(8, dif_vif_key, value)) return false;
        assert(v.size() == 4);
        RealConversion rc;
        rc.i = v[3]<<24 | v[2]<<16 | v[1]<<8 | v[0];

        // Assumes float uses the standard IEEE 754 bit set.
        // 1 bit sign,  8 bit exp, 23 bit mantissa
        // RealConversion is tested on an amd64 platform. How about
        // other platsforms with different byte ordering?
        double draw = rc.f;
        double scale = 1.0;
        if (auto_scale) scale = vifScale(dif_vif_key.vif()) / combinableScale();
        *out = (draw) / scale;
    }
    else
    {
        warning("(dvparser) Unsupported dif format for extraction to double! dif=%02x\n", dif_vif_key.dif());
        return false;
    }

    return true;
}

bool extractDVlong(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                   string key,
                   int *offset,
                   uint64_t *out)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract long from non-existant key \"%s\"\n", key.c_str());
        *offset = 0;
        *out = 0;
        return false;
    }

    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;

    if (p.second.value.length() == 0) {
        verbose("(dvparser) warning: key found but no data  \"%s\"\n", key.c_str());
        *offset = 0;
        *out = 0;
        return false;
    }

    return p.second.extractLong(out);
}

bool DVEntry::extractLong(uint64_t *out)
{
    int t = dif_vif_key.dif() & 0xf;
    if (t == 0x1 || // 8 Bit Integer/Binary
        t == 0x2 || // 16 Bit Integer/Binary
        t == 0x3 || // 24 Bit Integer/Binary
        t == 0x4 || // 32 Bit Integer/Binary
        t == 0x6 || // 48 Bit Integer/Binary
        t == 0x7)   // 64 Bit Integer/Binary
    {
        vector<uchar> v;
        hex2bin(value, &v);
        uint64_t raw = 0;
        if (t == 0x1) {
            if (!checkSizeHex(2, dif_vif_key, value)) return false;
            assert(v.size() == 1);
            raw = v[0];
        } else if (t == 0x2) {
            if (!checkSizeHex(4, dif_vif_key, value)) return false;
            assert(v.size() == 2);
            raw = v[1]*256 + v[0];
        } else if (t == 0x3) {
            if (!checkSizeHex(6, dif_vif_key, value)) return false;
            assert(v.size() == 3);
            raw = v[2]*256*256 + v[1]*256 + v[0];
        } else if (t == 0x4) {
            if (!checkSizeHex(8, dif_vif_key, value)) return false;
            assert(v.size() == 4);
            raw = ((unsigned int)v[3])*256*256*256
                + ((unsigned int)v[2])*256*256
                + ((unsigned int)v[1])*256
                + ((unsigned int)v[0]);
        } else if (t == 0x6) {
            if (!checkSizeHex(12, dif_vif_key, value)) return false;
            assert(v.size() == 6);
            raw = ((uint64_t)v[5])*256*256*256*256*256
                + ((uint64_t)v[4])*256*256*256*256
                + ((uint64_t)v[3])*256*256*256
                + ((uint64_t)v[2])*256*256
                + ((uint64_t)v[1])*256
                + ((uint64_t)v[0]);
        } else if (t == 0x7) {
            if (!checkSizeHex(16, dif_vif_key, value)) return false;
            assert(v.size() == 8);
            raw = ((uint64_t)v[7])*256*256*256*256*256*256*256
                + ((uint64_t)v[6])*256*256*256*256*256*256
                + ((uint64_t)v[5])*256*256*256*256*256
                + ((uint64_t)v[4])*256*256*256*256
                + ((uint64_t)v[3])*256*256*256
                + ((uint64_t)v[2])*256*256
                + ((uint64_t)v[1])*256
                + ((uint64_t)v[0]);
        }
        *out = raw;
    }
    else
    if (t == 0x9 || // 2 digit BCD
        t == 0xA || // 4 digit BCD
        t == 0xB || // 6 digit BCD
        t == 0xC || // 8 digit BCD
        t == 0xE)   // 12 digit BCD
    {
        // 74140000 -> 00001474
        string& v = value;
        if (is_all_F(v))
        {
            return false;
        }
        uint64_t raw = 0;
        bool negate = false;
        if (t == 0x9) {
            if (!checkSizeHex(2, dif_vif_key, value)) return false;
            if (v[0] == 'F') { negate = true; v[0] = '0'; }
            assert(v.size() == 2);
            raw = (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xA) {
            if (!checkSizeHex(4, dif_vif_key, value)) return false;
            if (v[2] == 'F') { negate = true; v[2] = '0'; }
            assert(v.size() == 4);
            raw = (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xB) {
            if (!checkSizeHex(6, dif_vif_key, value)) return false;
            if (v[4] == 'F') { negate = true; v[4] = '0'; }
            assert(v.size() == 6);
            raw = (v[4]-'0')*10*10*10*10*10 + (v[5]-'0')*10*10*10*10
                + (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xC) {
            if (!checkSizeHex(8, dif_vif_key, value)) return false;
            if (v[6] == 'F') { negate = true; v[6] = '0'; }
            assert(v.size() == 8);
            raw = (v[6]-'0')*10*10*10*10*10*10*10 + (v[7]-'0')*10*10*10*10*10*10
                + (v[4]-'0')*10*10*10*10*10 + (v[5]-'0')*10*10*10*10
                + (v[2]-'0')*10*10*10 + (v[3]-'0')*10*10
                + (v[0]-'0')*10 + (v[1]-'0');
        } else if (t ==  0xE) {
            if (!checkSizeHex(12, dif_vif_key, value)) return false;
            if (v[10] == 'F') { negate = true; v[10] = '0'; }
            assert(v.size() == 12);
            raw = ((v[10]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10*10*10 + (v[11]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10*10
                  + (v[8]-'0')*((uint64_t)10)*10*10*10*10*10*10*10*10 + (v[9]-'0')*((uint64_t)10)*10*10*10*10*10*10*10
                  + (v[6]-'0')*((uint64_t)10)*10*10*10*10*10*10 + (v[7]-'0')*((uint64_t)10)*10*10*10*10*10
                  + (v[4]-'0')*((uint64_t)10)*10*10*10*10 + (v[5]-'0')*((uint64_t)10)*10*10*10
                  + (v[2]-'0')*((uint64_t)10)*10*10 + (v[3]-'0')*((uint64_t)10)*10
                  + (v[0]-'0')*((uint64_t)10) + (v[1]-'0'));
        }

        if (negate)
        {
            raw = (uint64_t)(((int64_t)raw)*-1);
        }

        *out = raw;
    }
    else
    {
        warning("(dvparser) Unsupported dif format for extraction to long! dif=%02x\n", dif_vif_key.dif());
        return false;
    }

    return true;
}

bool extractDVHexString(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                        string key,
                        int *offset,
                        string *value)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract string from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        return false;
    }
    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;
    *value = p.second.value;

    return true;
}


bool extractDVReadableString(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                             string key,
                             int *offset,
                             string *out)
{
    if ((*dv_entries).count(key) == 0) {
        verbose("(dvparser) warning: cannot extract string from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        return false;
    }
    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;

    return p.second.extractReadableString(out);
}

bool DVEntry::extractReadableString(string *out)
{
    int t = dif_vif_key.dif() & 0xf;

    string v = value;

    if (t == 0x1 || // 8 Bit Integer/Binary
        t == 0x2 || // 16 Bit Integer/Binary
        t == 0x3 || // 24 Bit Integer/Binary
        t == 0x4 || // 32 Bit Integer/Binary
        t == 0x6 || // 48 Bit Integer/Binary
        t == 0x7 || // 64 Bit Integer/Binary
        t == 0xD)   // Variable length
    {
        if (isLikelyAscii(v))
        {
            // For example an enhanced id 32 bits binary looks like:
            // 44434241 and will be reversed to: 41424344 and translated using ascii
            // to ABCD
            v = reverseBinaryAsciiSafeToString(v);
        }
        else
        {
            v = reverseBCD(v);
        }
    }
    if (t == 0x9 || // 2 digit BCD
        t == 0xA || // 4 digit BCD
        t == 0xB || // 6 digit BCD
        t == 0xC || // 8 digit BCD
        t == 0xE)   // 12 digit BCD
    {
        // For example an enhanced id 12 digit bcd looks like:
        // 618171183100 and will be reversed to: 003118718161
        v = reverseBCD(v);
    }

    *out = v;
    return true;
}

bool DVEntry::extractReadableStringReversed(string *out)
{
    int t = dif_vif_key.dif() & 0xf;

    string v = value;

    if (t == 0x1 || // 8 Bit Integer/Binary
        t == 0x2 || // 16 Bit Integer/Binary
        t == 0x3 || // 24 Bit Integer/Binary
        t == 0x4 || // 32 Bit Integer/Binary
        t == 0x6 || // 48 Bit Integer/Binary
        t == 0x7 || // 64 Bit Integer/Binary
        t == 0xD)   // Variable length
    {
        if (isLikelyAscii(v))
        {
            // For example an enhanced id var len bits binary looks like:
            // 414620689344470C and will be translated using ascii
            // to ABCD
            v = binaryAsciiSafeToString(v);
        }
    }

    *out = v;
    return true;
}

bool DVEntry::extractHexString(string *out)
{
    *out = value;
    return true;
}

double DVEntry::getCounter(DVEntryCounterType ct)
{
    switch (ct)
    {
    case DVEntryCounterType::STORAGE_COUNTER: return storage_nr.uint64Value();
    case DVEntryCounterType::TARIFF_COUNTER: return tariff_nr.intValue();
    case DVEntryCounterType::SUBUNIT_COUNTER: return subunit_nr.intValue();
    case DVEntryCounterType::UNKNOWN: break;
    }

    return std::numeric_limits<double>::quiet_NaN();
}

string DVEntry::str()
{
    string s =
        tostrprintf("%d: %s %s vif=%x %s%s st=%llu ta=%d su=%d",
                    offset,
                    dif_vif_key.str().c_str(),
                    toString(measurement_type),
                    vif.intValue(),
                    combinable_vifs.size() > 0 ? "HASCOMB ":"",
                    combinable_vifs_raw.size() > 0 ? "HASCOMBRAW ":"",
                    (unsigned long long)storage_nr.uint64Value(),
                    tariff_nr.intValue(),
                    subunit_nr.intValue()
            );

    return s;
}

bool extractDate(uchar hi, uchar lo, struct tm *date)
{
    // |     hi    |    lo     |
    // | YYYY MMMM | YYY DDDDD |

    int day   = (0x1f) & lo;
    int year1 = ((0xe0) & lo) >> 5;
    int month = (0x0f) & hi;
    int year2 = ((0xf0) & hi) >> 1;
    int year  = (2000 + year1 + year2);

    date->tm_mday = day;         /* Day of the month (1-31) */
    date->tm_mon = month - 1;    /* Month (0-11) */
    date->tm_year = year - 1900; /* Year - 1900 */

    if (month > 12) return false;
    return true;
}

bool extractTime(uchar hi, uchar lo, struct tm *date)
{
    // |    hi    |    lo    |
    // | ...hhhhh | ..mmmmmm |
    int min  = (0x3f) & lo;
    int hour = (0x1f) & hi;

    date->tm_min = min;
    date->tm_hour = hour;

    if (min > 59) return false;
    if (hour > 23) return false;
    return true;
}

bool extractDVdate(unordered_map<string,pair<int,DVEntry>> *dv_entries,
                   string key,
                   int *offset,
                   struct tm *out)
{
    if ((*dv_entries).count(key) == 0)
    {
        verbose("(dvparser) warning: cannot extract date from non-existant key \"%s\"\n", key.c_str());
        *offset = -1;
        memset(out, 0, sizeof(struct tm));
        return false;
    }
    pair<int,DVEntry>&  p = (*dv_entries)[key];
    *offset = p.first;

    return p.second.extractDate(out);
}

bool decodeTypeMDuration(const vector<uchar> &bytes, double *seconds)
{
    // LVAR E2h-EAh: one header byte and 1 to 9 bytes of signed count.
    size_t n = bytes.size();
    if (n < 2 || n > 10) return false;

    // The most significant byte is the header:
    // bit 7 start time, bits 6-5 resolution, bits 4-0 time offset.
    // Only the time offset 10000b (-16) is a relative time, the start time does not matter then.
    uchar header = bytes[n-1];
    if ((header & 0x1f) != 0x10) return false;

    // The most negative count, -2^(X-9), signals "invalid".
    bool invalid = bytes[n-2] == 0x80;
    for (size_t i = 0; i < n-2; i++) invalid &= bytes[i] == 0;
    if (invalid) return false;

    // Up to 72 bits of count in two's complement, long double keeps 64 bits of them exact.
    long double count = 0;
    for (size_t i = n-1; i-- > 0;) count = count * 256 + bytes[i];
    if (bytes[n-2] & 0x80) count -= powl(2.0L, 8 * (n-1));

    static const long double resolution_s[] = { 2.0L, 1.0L, 1.0L/256, 1.0L/32768 };
    *seconds = (double)(count * resolution_s[(header >> 5) & 0x03]);
    return true;
}

static bool is_leap_year_gregorian(int year)
{
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

bool DVEntry::extractDate(struct tm *out)
{
    memset(out, 0, sizeof(*out));
    out->tm_isdst = -1; // Figure out the dst automatically!

    vector<uchar> v;
    hex2bin(value, &v);

    // A variable length date/time is Type M (EN 13757-3 table A.12), not Type G, F or I,
    // even when it happens to have the same number of bytes.
    if ((dif_vif_key.dif() & 0x0f) == 0x0d) return false;

    bool ok = true;
    if (v.size() == 2) {
        ok &= ::extractDate(v[1], v[0], out);
    }
    else if (v.size() == 4) {
        ok &= ::extractDate(v[3], v[2], out);
        ok &= ::extractTime(v[1], v[0], out);
    }
    else if (v.size() == 6) {
        ok &= ::extractDate(v[4], v[3], out);
        ok &= ::extractTime(v[2], v[1], out);
        // ..ss ssss
        int sec  = (0x3f) & v[0];
        out->tm_sec = sec;
        // There are also bits for day of week, week of year.
        // A bit for if daylight saving is in use or not and its offset.
        // A bit if it is a leap year.
        // I am unsure how to deal with this here..... TODO

        /*
          New code in preparation for handling a beter decoding of these datetimes...
          Not yet in use because I am not sure how to interpret the standard.

        // EN 13757-3:2018 Annex A, Table A.8 (Type I / CP48)
        // We debug this since we still do not know exactly how to decode the
        // datetime. Not all implementations online seem to agree.
        debugPayload("(dvparser) decoding TypeI/CP48 datetime", v);

        int sec = (0x3f) & v[0];
        int min = (0x3f) & v[1];
        int hour = (0x1f) & v[2];
        int day = (0x1f) & v[3];
        int month = (0x0f) & v[4];
        int year_low = (v[3] >> 5) & 0x07;
        int year_high = (v[4] >> 4) & 0x0f;
        int year7 = (year_high << 3) | year_low;

        // UI3 [21..23]: day of week (1=Monday, 7=Sunday, 0=not specified).
        int day_of_week = (v[2] >> 5) & 0x07;

        // UI1 [6]: daylight-saving active flag.
        bool daylight_saving = (v[0] & 0x40) != 0;

        // UI1 [7]: leap-year marker; do not reject on mismatch because devices may set
        // this independently from year wildcards, and tm has no explicit carrier bit.
        bool leap_year_flag = (v[0] & 0x80) != 0;

        // UI6 [40..45]: week number (0 means not specified).
        int week = v[5] & 0x3f;

        // UI1 [14] + UI2 [46..47]: DST correction sign/hours.
        // struct tm has no portable field for this; decode for validation/traceability.
        int dst_sign = (v[1] & 0x40) ? 1 : -1;
        int dst_hours = (v[5] >> 6) & 0x03;
        if (dst_hours == 0) dst_sign = 0;

        int time_invalid = (v[1] & 0x80);
        debug("(dvparser) sec=%d min=%d hour=%d day=%d month=%d year_low=%d "
              "year_hi=%d year7=%d day_of_week=%d dayligt_saving=%d leap_year_flag=%d week=%d dst_sign=%d dst_hours=%d time_invalid_bit=%d\n",
              sec, min, hour, day, month, year_low, year_high, year7,
              day_of_week, daylight_saving, leap_year_flag, week, dst_sign, dst_hours, time_invalid);

        // Wildcard/not-specified values are legal in CP48 but cannot be represented in struct tm.
        // Map them to a stable baseline while still reporting success.
        out->tm_sec = (sec == 63) ? 0 : sec;
        out->tm_min = (min == 63) ? 0 : min;
        out->tm_hour = (hour == 31) ? 0 : hour;
        out->tm_mday = (day == 0) ? 1 : day;
        out->tm_mon = ((month == 0) ? 1 : month) - 1;
        out->tm_year = ((year7 == 127) ? 2000 : (2000 + year7)) - 1900;

        debug("(dvparser) tm_sec=%d tm_min=%d tm_hour=%d tm_mday=%d tm_mon=%d tm_year=%d\n",
              out->tm_sec, out->tm_min, out->tm_hour, out->tm_mday, out->tm_mon, out->tm_year);

        if (sec > 59 && sec != 63) ok = false;
        if (min > 59 && min != 63) ok = false;
        if (hour > 23 && hour != 31) ok = false;
        if (day > 31) ok = false;
        if (month > 12) ok = false;
        if (week > 53) ok = false;

        if (!ok)
        {
            debug("(dvparser) Bad value for one of sec,min,hour,day,month,week!\n");
        }

        // UI1 [15]: invalid-time flag.
        if (time_invalid)
        {
            // This should be report to STATUS somehow! TODO
            warning("(dvparser) warning: cp48 time invalid flag set broken meter?\n");
            ok = false;
        }

        if (day_of_week != 0)
        {
            out->tm_wday = day_of_week % 7; // tm_wday uses 0=Sunday.
            debug("(dvparser) calculated tm_wday=%d based on day_of_week\n", out->tm_wday);
        }

        // CP48 stores local wall-clock time.  The DST bit is informational — the hour
        // field already carries the correct local time, so we must not use this bit to
        // adjust mktime's interpretation.  Setting tm_isdst=0 on a summer date would
        // make mktime treat the time as winter (standard) time and produce a spurious
        // +1-hour shift on DST-aware systems.  Only set it to 1 (explicit DST) when the
        // flag is actually set; otherwise leave the initial -1 (auto-detect) in place.
        if (daylight_saving) {
            debug("(dvparser) dayligt saving bit detected setting tm_isdst=1\n");
            out->tm_isdst = 1;
        }

        int year = (year7 == 127) ? -1 : (out->tm_year + 1900);
        if (year >= 0 && is_leap_year_gregorian(year) != leap_year_flag)
        {
            warning("(dvparser) warning: cp48 leap-year flag mismatch for year %d buggy meter?\n", year);
        }
        */
    }

    return ok;
}

bool FieldMatcher::matches(DVEntry &dv_entry)
{
    if (!active) return false;

    // Test an explicit dif vif key.
    if (match_dif_vif_key)
    {
        bool b = dv_entry.dif_vif_key == dif_vif_key;
        return b;
    }

    // Test ranges and types.
    bool range = (!match_vif_range || isInsideVIFRange(dv_entry.vif, vif_range));
    bool raw = (!match_vif_raw || dv_entry.vif == vif_raw);
    bool type = (!match_measurement_type || dv_entry.measurement_type == measurement_type);
    bool storage = (!match_storage_nr || (dv_entry.storage_nr >= storage_nr_from && dv_entry.storage_nr <= storage_nr_to));
    bool tariff = (!match_tariff_nr || (dv_entry.tariff_nr >= tariff_nr_from && dv_entry.tariff_nr <= tariff_nr_to));
    bool subunit = (!match_subunit_nr || (dv_entry.subunit_nr >= subunit_nr_from && dv_entry.subunit_nr <= subunit_nr_to));

    //printf("Match? range=%d raw=%d type=%d storage=%d tariff=%d subunit=%d \n", range, raw, type, storage, tariff, subunit);

    bool b = range & raw & type & storage & tariff & subunit;

    if (!b) return false;

    // So far so good, now test the combinables.

    // If field matcher has no combinables, then do NOT match any dventry with a combinable!
    if (vif_combinables.size()== 0 && vif_combinables_raw.size() == 0)
    {
        // If there is a combinable vif, then there is a raw combinable vif. So comparing both not strictly necessary.
        if (dv_entry.combinable_vifs.size() == 0 && dv_entry.combinable_vifs_raw.size() == 0) return true;
        // Oups, field matcher does not expect any combinables, but the dv_entry has combinables.
        // This means no match for us since combinables must be handled explicitly.
        return false;
    }

    // Lets check that the dv_entry vif combinables raw contains the field matcher requested combinable raws.
    // The raws are used for meters using reserved and manufacturer specific vif combinables.
    for (uint16_t vcr : vif_combinables_raw)
    {
        if (dv_entry.combinable_vifs_raw.count(vcr) == 0)
        {
            // Ouch, one of the requested vif combinables raw did not exist in the dv_entry. No match!
            return false;
        }
    }

    // Lets check that the dv_entry combinables contains the field matcher requested combinables.
    // The named vif combinables are used by well behaved meters.
    for (VIFCombinable vc : vif_combinables)
    {
        if (vc != VIFCombinable::Any && dv_entry.combinable_vifs.count(vc) == 0)
        {
            // Ouch, one of the requested combinables did not exist in the dv_entry. No match!
            return false;
        }
    }

    // Now if we have not selected the Any combinable match pattern,
    // then we need to check if there are unmatched combinables in the telegram, if so fail the match.
    if (vif_combinables.count(VIFCombinable::Any) == 0)
    {
        if (vif_combinables.size() > 0)
        {
            for (VIFCombinable vc : dv_entry.combinable_vifs)
            {
                if (vif_combinables.count(vc) == 0)
                {
                    // Oups, the telegram entry had a vif combinable that we had no matcher for.
                    return false;
                }
            }
        }
        else
        {
            for (uint16_t vcr : dv_entry.combinable_vifs_raw)
            {
                if (vif_combinables_raw.count(vcr) == 0)
                {
                    // Oups, the telegram entry had a vif combinable raw that we had no matcher for.
                    return false;
                }
            }
        }
    }

    // Yay, they were all found.
    return true;
}

const char *toString(MeasurementType mt)
{
    switch (mt)
    {
    case MeasurementType::Any: return "Any";
    case MeasurementType::Instantaneous: return "Instantaneous";
    case MeasurementType::Minimum: return "Minimum";
    case MeasurementType::Maximum: return "Maximum";
    case MeasurementType::AtError: return "AtError";
    case MeasurementType::Unknown: return "Unknown";
    }
    return "?";
}

MeasurementType toMeasurementType(const char *s)
{
    if (!strcmp(s, "Any")) return MeasurementType::Any;
    if (!strcmp(s, "Instantaneous")) return MeasurementType::Instantaneous;
    if (!strcmp(s, "Minimum")) return MeasurementType::Minimum;
    if (!strcmp(s, "Maximum")) return MeasurementType::Maximum;
    if (!strcmp(s, "AtError")) return MeasurementType::AtError;
    if (!strcmp(s, "Unknown")) return MeasurementType::Unknown;

    return MeasurementType::Unknown;
}

string FieldMatcher::str()
{
    string s = "";

    if (match_dif_vif_key)
    {
        s = s+"DVK("+dif_vif_key.str()+") ";
    }

    if (match_measurement_type)
    {
        s = s+"MT("+toString(measurement_type)+") ";
    }

    if (match_vif_range)
    {
        s = s+"VR("+toString(vif_range)+") ";
    }

    if (match_vif_raw)
    {
        s = s+"VRR("+to_string(vif_raw)+") ";
    }

    if (vif_combinables.size() > 0)
    {
        s += "Comb(";

        for (auto vc : vif_combinables)
        {
            s = s+toString(vc)+" ";
        }

        s.pop_back();
        s += ")";
    }

    if (match_storage_nr)
    {
        s = s+"S("+to_string(storage_nr_from.uint64Value())+"-"+to_string(storage_nr_to.uint64Value())+") ";
    }

    if (match_tariff_nr)
    {
        s = s+"T("+to_string(tariff_nr_from.intValue())+"-"+to_string(tariff_nr_to.intValue())+") ";
    }

    if (match_subunit_nr)
    {
        s += "U("+to_string(subunit_nr_from.intValue())+"-"+to_string(subunit_nr_to.intValue())+") ";
    }

    if (index_nr.intValue() != 1)
    {
        s += "I("+to_string(index_nr.intValue())+")";
    }

    if (s.size() > 0)
    {
        s.pop_back();
    }

    return s;
}

DVEntryCounterType toDVEntryCounterType(const std::string &s)
{
    if (s == "storage_counter") return DVEntryCounterType::STORAGE_COUNTER;
    if (s == "tariff_counter") return DVEntryCounterType::TARIFF_COUNTER;
    if (s == "subunit_counter") return DVEntryCounterType::SUBUNIT_COUNTER;
    return DVEntryCounterType::UNKNOWN;
}

const char *toString(DVEntryCounterType ct)
{
    switch (ct)
    {
    case DVEntryCounterType::UNKNOWN: return "unknown";
    case DVEntryCounterType::STORAGE_COUNTER: return "storage_counter";
    case DVEntryCounterType::TARIFF_COUNTER: return "tariff_counter";
    case DVEntryCounterType::SUBUNIT_COUNTER: return "subunit_counter";
    }

    return "unknown";
}

string available_vif_ranges_;

const string &availableVIFRanges()
{
    if (available_vif_ranges_ != "") return available_vif_ranges_;

#define X(n,from,to,q,u) available_vif_ranges_ += string(#n) + "\n";
LIST_OF_VIF_RANGES
#undef X

    // Remove last newline
    available_vif_ranges_.pop_back();
    return available_vif_ranges_;
}

string available_vif_combinables_;

const string &availableVIFCombinables()
{
    if (available_vif_combinables_ != "") return available_vif_combinables_;

#define X(n,from,to) available_vif_combinables_ += string(#n) + "\n";
LIST_OF_VIF_COMBINABLES
#undef X

    // Remove last newline
    available_vif_combinables_.pop_back();
    return available_vif_combinables_;
}
