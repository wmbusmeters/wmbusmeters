/*
 Copyright (C) 2023-2026 Fredrik Öhrström (gpl-3.0-or-later)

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

#include"driver_dynamic.h"
#include"xmq_foreach.h"
#include"always.h"
#include"log.h"
#include"meters_common_implementation.h"
#include"translatebits.h"
#include"xmq.h"

#include"crypto/crc16.h"

#include"utils/fs.h"

#include<assert.h>
#include<errno.h>
#include<stdlib.h>
#include<string.h>

using namespace std;

string check_driver_name(const char *name, string file);
string check_aliases(const char *aliases, string file);
MeterType check_meter_type(const char *meter_type_s, string file);
string check_default_fields(const char *fields, string file);
void check_detection_triplets(DriverInfo *di, string file);

string check_field_name(const char *name, DriverDynamic *dd);
string check_field_ixml(const char *ixml, DriverDynamic *dd);
bool check_boolean_property(const char *value, const char *property, DriverDynamic *dd, bool default_value = false);
long check_long_property(const char *value, const char *property, DriverDynamic *dd);
bool check_field_match_entire_payload(const char *mep, DriverDynamic *dd);
bool check_field_match_entire_frame(const char *mef, DriverDynamic *dd);
string check_field_info(const char *info, DriverDynamic *dd);
ReadableString check_field_readable_string(const char *rs_s, DriverDynamic *dd);
Quantity check_field_quantity(const char *quantity_s, DriverDynamic *dd);
Change check_field_change(Quantity q, const char *change_s, DriverDynamic *dd);
VifScaling check_vif_scaling(const char *vif_scaling_s, DriverDynamic *dd);
DifSignedness check_dif_signedness(const char *dif_signedness_s, DriverDynamic *dd);
PrintProperties check_print_properties(const char *print_properties_s, DriverDynamic *dd);
string get_translation(XMQDoc *doc, XMQNode *node, string name, string lang);
string check_calculate(const char *formula, DriverDynamic *dd);
Unit check_display_unit(const char *display_unit, DriverDynamic *dd);
double check_force_scale(const char *force_scale, DriverDynamic *dd);
Unit check_override_vif_unit(const char *override_vif_unit, DriverDynamic *dd);
int check_decimals(const char *decimals_s, DriverDynamic *dd);

bool checked_set_difvifkey(const char *difvifkey_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_measurement_type(const char *measurement_type_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_vif_range(const char *vif_range_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_indexnr(const char *indexnr_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_storagenr_range(const char *storagenr_range_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_tariffnr_range(const char *tariffnr_range_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_set_subunitnr_range(const char *subunitnr_range_s, FieldMatcher *fm, DriverDynamic *dd);
Translate::MapType checked_map_type(const char *map_type_s, DriverDynamic *dd);
uint64_t checked_mask_bits(const char *mask_bits_s, DriverDynamic *dd);
uint64_t checked_value(const char *value_s, DriverDynamic *dd);
uint64_t checked_map_from(XMQDoc *doc, XMQNode *map, DriverDynamic *dd);
TestBit checked_test_type(const char *test_s, DriverDynamic *dd);
void checked_add_vif_combinable(const char *vif_range_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_add_vif_combinable_raw(const char *vif_combinable_raw_s, FieldMatcher *fm, DriverDynamic *dd);

const char *line = "-------------------------------------------------------------------------------";

bool DriverDynamic::load(DriverInfo *di, const string &file_name, const char *content)
{
    if (!content)
    {
        if (!endsWith(file_name, ".xmq")) return false;
        if (!checkFileExists(file_name.c_str())) return false;
    }

    string file = file_name;
    XMQReturnDoc rd = xmqNewDoc();
    assert(rd.status == XMQ_OK);
    XMQDoc *doc = rd.doc;

    bool ok = false;

    if (!content)
    {
        vector<char> buf;
        ok = loadFile(file.c_str(), &buf);
        if (!ok)
        {
            string msg = tostrprintf("(driver) error cannot load wmbusmeters driver file %s", file.c_str());
            di->errorInDriver(msg);
            return false;
        }

        ok = xmqParseBuffer(doc, buf.data(), buf.data()+buf.size(), NULL, 0);
        di->setDynamicSource(string(buf.begin(), buf.end()));
    }
    else
    {
        file = "builtin";
        ok = xmqParseBuffer(doc, content, content+strlen(content), NULL, 0);
        di->setDynamicSource(content);
    }

    if (!ok) {
        warning("(driver) error loading wmbusmeters driver file %s\n%s\n%s\n",
                file.c_str(),
                xmqDocError(doc),
                line);

        return false;
    }

    // Add the TPL flags and others declared in library.xmq
    di->addDefaultFlags();

    try
    {
        string name = check_driver_name(xmqGetString(doc, "/driver/name"), file);
        di->setName(name);

        const char *deprecated_by = xmqGetString(doc, "/driver/deprecated_by");
        if (deprecated_by)
        {
            // This driver is deprecated by:
            // "ultrimisv2 upgrade before 2027-01-01"
            di->setDeprecatedBy(deprecated_by);
        }
        string aliases = check_aliases(xmqGetString(doc, "/driver/aliases"), file);
        di->setAliases(aliases);

        MeterType meter_type = check_meter_type(xmqGetString(doc, "/driver/meter_type"), file);
        di->setMeterType(meter_type);

        const char *info = xmqGetString(doc, "/driver/info");
        if (info)
        {
            di->setInfo(info);
        }

        string default_fields = check_default_fields(xmqGetString(doc, "/driver/default_fields"), file);
        di->setDefaultFields(default_fields);

        const char *media_type_s = xmqGetString(doc, "/driver/force_media_type");
        if (media_type_s) di->setMediaType(media_type_s);

        if (!content)
        {
            verbose("(driver) loading driver %s from file %s\n", name.c_str(), file.c_str());
        }

        di->setDynamic(file, doc);

        xmq_foreach(doc, "/driver/detect/mvt", add_detect, di);
        xmq_foreach(doc, "/driver/compact_frame_formats/difvif", add_compact_frame_format, di);
        xmq_foreach(doc, "/driver/mfct_tpl_status_bits", add_mfct_tpl_status, di);
        xmq_foreach(doc, "/driver/default_keys/key", add_default_key, di);
        xmq_foreach(doc, "/driver/flags/flag", add_flag, di);

        if (!deprecated_by)
        {
            check_detection_triplets(di, file);
        }

        if (di->hasError())
        {
            warning("%s\n", di->errorInDriverMsg().c_str());
            return false;
        }

        di->setConstructor([](MeterInfo& mi, DriverInfo& di){ return shared_ptr<Meter>(new DriverDynamic(mi, di)); });

        return true;
    }
    catch (...)
    {
        // Once setDynamic has been called the doc is owned (and freed) by di.
        if (di->getDynamicDriver() == doc) di->setDynamic(file, NULL);
        else xmqFreeDoc(doc);
        return false;
    }
}

DriverDynamic::DriverDynamic(MeterInfo &mi, DriverInfo &di) :
    MeterCommonImplementation(mi, di), file_name_(di.getDynamicFileName())
{
    XMQDoc *doc = NULL;
    try
    {
        doc = di.getDynamicDriver();
        assert(doc);

        verbose("(driver) constructing driver %s from already loaded file %s\n",
                di.name().str().c_str(),
                fileName().c_str());

        const char *transform_payload_s = xmqGetString(doc, "/driver/transform_payload");
        if (transform_payload_s)
        {
            if (string(transform_payload_s) == "diehl_prios")
            {
                setDiehlPriosDecode(true);
            }
            else if (string(transform_payload_s) == "try_qundis_decode")
            {
                setTryQundisDecode(true);
            }
            else if (transform_payload_s && string(transform_payload_s) == "buggy_sanxing_609B")
            {
                // Opt-in only: permits the non-standard 0x609B decrypt-check marker (see
                // Telegram::potentiallyDecrypt in wmbus.cc) for meters using this driver,
                // same shape as the diehl_prios hook above.
                setBuggySanxing609BDecode(true);
            }
            else
            {
                warning("(driver) error in %s, transform_payload cannot be %s\n"
                        "Allowed values are diehl_prios, try_qundis_decode and sanxing_6098.\n",
                        file_name_.c_str(),
                        transform_payload_s);
                throw 1;
            }
        }

        xmq_foreach(doc, "/driver/templates/template_field", add_template_field, this);
        xmq_foreach(doc, "/driver/library/use", add_use, this);
        xmq_foreach(doc, "/driver/fields/field", add_field, this);

        // If a status field has INCLUDE_TPL_STATUS and a lookup but no matcher,
        // use that lookup to decode manufacturer-specific TPL status bits.
        for (FieldInfo &fi : field_infos_)
        {
            if (fi.printProperties().hasINCLUDETPLSTATUS() &&
                !fi.hasMatcher() &&
                fi.lookup().hasLookups())
            {
                setMfctTPLStatusBits(fi.lookup());
                break;
            }
        }
    }
    catch(...)
    {
        // The doc is owned by the DriverInfo and shared by all meters using this driver.
    }

    if (driverInfo()->hasError())
    {
        warning("%s\n", driverInfo()->errorInDriverMsg().c_str());
    }
}

DriverDynamic::~DriverDynamic()
{
}

XMQProceed DriverDynamic::add_detect(XMQDoc *doc, XMQNode *detect, DriverInfo *di)
{
    string mvt = xmqGetStringRel(doc, ".", detect);

    auto fields = splitString(mvt, ',');
    if (fields.size() != 3)
    {
        warning("(driver) error in %s, wrong number of fields in mvt triple: mvt = %s\n"
                "%s\n"
                "There should be three fields, for example: mvt = AAA,07,05\n"
                "%s\n",
                di->getDynamicFileName().c_str(),
                mvt.c_str(),
                line,
                line);
        return XMQ_CONTINUE;
    }

    string mfct = fields[0];
    int mfct_code = 0;
    // A * is a wildcard, stored as 0xff.
    long version = fields[1] == "*" ? 0xff : strtol(fields[1].c_str(), NULL, 16);
    long type = fields[2] == "*" ? 0xff : strtol(fields[2].c_str(), NULL, 16);

    if (mfct.length() == 3)
    {
        char a = mfct[0];
        char b = mfct[1];
        char c = mfct[2];
        if (!(a >= 'A' && a <= 'Z' &&
              b >= 'A' && b <= 'Z' &&
              c >= 'A' && c <= 'Z'))
        {
            warning("(driver) error in %s, bad manufacturer in mvt triplet: %s\n"
                    "%s\n"
                    "Use 3 uppercase characters A-Z or 4 lowercase hex chars.\n"
                    "%s\n",
                    di->getDynamicFileName().c_str(),
                    mfct.c_str(),
                    line,
                    line);
            return XMQ_CONTINUE;
        }
        mfct_code = toMfctCode(a, b, c);
    }
    else
    {
        char *eptr;
        mfct_code = strtol(mfct.c_str(), &eptr, 16);
        if (*eptr)
        {
            warning("(driver) error in %s, bad manufacturer in mvt triplet: %s\n"
                    "%s\n"
                    "Use 3 uppercase characters A-Z or 4 lowercase hex chars.\n"
                    "%s\n",
                    di->getDynamicFileName().c_str(),
                    mfct.c_str(),
                    line,
                    line);
            return XMQ_CONTINUE;
        }
    }

    if (version > 255 || version < 0)
    {
        warning("(driver) error in %s, bad version in mvt triplet: %02lx\n"
                "%s\n"
                "The version must be a hex value from 00 to ff, or * as a wildcard.\n"
                "%s\n",
                di->getDynamicFileName().c_str(),
                version,
                line,
                line);
        return XMQ_CONTINUE;
    }

    if (type > 255 || type < 0)
    {
        warning("(driver) error in %s, bad type in mvt triplet: %02lx\n"
                "%s\n"
                "The type must be a hex value from 00 to ff, or * as a wildcard.\n"
                "%s\n",
                di->getDynamicFileName().c_str(),
                type,
                line,
                line);
        return XMQ_CONTINUE;
    }

    string mfct_flag = manufacturerFlag(mfct_code);
    debug("(driver) %s register detection from \"%s\" mvt=%s,%02lx,%02lx\n",
          di->name().str().c_str(),
          di->getDynamicFileName().c_str(),
          mfct_flag.c_str(),
          version,
          type);

    di->addMVT(mfct_code, version, type);
    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_compact_frame_format(XMQDoc *doc, XMQNode *node, DriverInfo *di)
{
    const char *difvif_s = xmqGetStringRel(doc, ".", node);

    if (!difvif_s)
    {
        warning("(driver) error in %s, compact_frame_format requires difvif\n"
                "%s\n",
                di->getDynamicFileName().c_str(),
                line);
        return XMQ_CONTINUE;
    }

    vector<uchar> difvif;
    hex2bin(difvif_s, &difvif);
    uint16_t sig = crc16_EN13757(difvif.data(), difvif.size());
    di->addCompactFrameFormat(sig, std::move(difvif));
    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_use(XMQDoc *doc, XMQNode *field, DriverDynamic *dd)
{
    string name = xmqGetStringRel(doc, ".", field);
    bool ok = dd->addOptionalLibraryFields(name);
    if (!ok)
    {
        warning("(driver) error in %s, unknown library field: %s \n",
                dd->fileName().c_str(),
                name.c_str());
    }

    return XMQ_CONTINUE;
}

XMQProceed collect_node(XMQDoc *doc, XMQNode *node, vector<XMQNode*> *nodes)
{
    nodes->push_back(node);
    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_template_field(XMQDoc *doc, XMQNode *template_field, DriverDynamic *dd)
{
    const char *name = xmqGetStringRel(doc, "name", template_field);
    if (!name)
    {
        warning("(driver) error in %s, a templates/template_field is missing its name\n",
                dd->fileName().c_str());
        return XMQ_CONTINUE;
    }
    dd->templates_[name] = template_field;

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_field(XMQDoc *doc, XMQNode *field, DriverDynamic *dd)
{
    // The field name must be supplied without a unit ie total (not total_m3) since units are managed by wmbusmeters.
    string name = check_field_name(xmqGetStringRel(doc, "name", field), dd);

    // The quantity ie Volume, gives the default unit (m3) for the field. The unit can be overriden with display_unit.
    Quantity quantity = check_field_quantity(xmqGetStringRel(doc, "quantity", field), dd);

    // The change is Sample, Net or Increasing. This setting provides extra knowledge about the field
    // which cannot be deduced from the difvif keys. We can guess though.
    Change change = check_field_change(quantity, xmqGetStringRel(doc, "change", field), dd);

    // Text fields are either version strings or lookups from status bits.
    // All other fields are numeric, ie they have a unit. This also includes date and datetime.
    bool is_numeric = !nonNumericQuantity(quantity);

    // For ixml parsing of mfct specific payloads, payloads that do not even bother with the 0x0f.
    bool match_entire_payload = check_boolean_property(xmqGetStringRel(doc, "match_entire_payload", field), "match_entire_payload", dd, false);

    if (is_numeric && match_entire_payload)
    {
        warning("(driver) error in %s, match_entire_payload can only be enabled for quantity=String.\n",
                dd->fileName().c_str());
        match_entire_payload = false;
    }

    // For ixml parsing using the full frame (including TPL header bytes like tpl_acc).
    bool match_entire_frame = check_field_match_entire_frame(xmqGetStringRel(doc, "match_entire_frame", field), dd);

    if (is_numeric && match_entire_frame)
    {
        warning("(driver) error in %s, match_entire_frame can only be enabled for quantity=String.\n",
                dd->fileName().c_str());
        match_entire_frame = false;
    }

    // The vif scaling is by default Auto but can be set to None for pesky fields.
    // Then the correct value can be calculated using a formula or with a force_scale.
    // Also setting override_vif_unit with change vif_scaling to None.
    VifScaling vif_scaling = check_vif_scaling(xmqGetStringRel(doc, "vif_scaling", field), dd);

    // The dif signedness is by default Signed but can be overriden for pesky fields.
    DifSignedness dif_signedness = check_dif_signedness(xmqGetStringRel(doc, "dif_signedness", field), dd);

    // The properties are by default empty but can be specified for specific fields.
    PrintProperties properties = check_print_properties(xmqGetStringRel(doc, "attributes", field), dd);

    if (properties.hasSTATUS())
    {
        bool already_set = dd->status_field_found_;
        dd->status_field_found_ = true;
        if (already_set)
        {
            string msg = tostrprintf("(driver) error in %s, only one field can be marked as STATUS, but also field %s is.",
                                     dd->fileName().c_str(), name.c_str());
            dd->driverInfo()->errorInDriver(msg);
        }
    }

    const char *deprecated_by = xmqGetStringRel(doc, "deprecated_by", field);

    // The info fields explains what the value is for. Ie. is storage 1 the previous day or month value etc.
    string info = check_field_info(xmqGetStringRel(doc, "info", field), dd);

    // Check if we override the readable string processing.
    ReadableString rs = check_field_readable_string(xmqGetStringRel(doc, "readable_string", field), dd);

    // The ixml field can be used to decode mfct specific fields.
    string ixml = check_field_ixml(xmqGetStringRel(doc, "ixml", field), dd);

    // The calculate formula is optional.
    string calculate = check_calculate(xmqGetStringRel(doc, "calculate", field), dd);

    // The display unit is usually based on the quantity. But you can override it.
    Unit display_unit = check_display_unit(xmqGetStringRel(doc, "display_unit", field), dd);

    // A field can force a scale factor. Defaults to 1.0 but you can override
    // with 1.123 or 1/32 or 0.33333 or 3.14/2.5
    double force_scale = check_force_scale(xmqGetStringRel(doc, "force_scale", field), dd);

    // A field can force a unit to the found value. Normally the VIF is used to figure
    // out the unit, but if a meter uses a mfct specific unit we might need to override.
    Unit override_vif_unit = check_override_vif_unit(xmqGetStringRel(doc, "override_vif_unit", field), dd);

    if (override_vif_unit != Unit::Unknown)
    {
        vif_scaling = VifScaling::None;
    }

    // A field can declare a null value. When the extracted value equals this, it becomes null in output.
    const char *null_value_s = xmqGetStringRel(doc, "null_value", field);
    double null_value = 0;
    bool has_null_value = false;
    if (null_value_s)
    {
        null_value = atof(null_value_s);
        has_null_value = true;
    }

    // ...but a better alternative is matching the raw payload. This compares the raw data bytes interpreted
    // as unsigned little-endian number, so it avoids troubles with value scaling, etc.
    const char *null_raw_value_s = xmqGetStringRel(doc, "null_raw_value", field);
    uint64_t null_raw_value = 0;
    bool has_null_raw_value = false;
    if (null_raw_value_s)
    {
        char *end = NULL;
        errno = 0;
        null_raw_value = strtoull(null_raw_value_s, &end, 0);
        if (errno != 0 || end == null_raw_value_s || *end != 0 || null_raw_value_s[0] == '-')
        {
            warning("(driver) error in %s, bad null_raw_value: %s\n"
                    "Expected an unsigned integer, eg 0x8000 or 32768.\n",
                    dd->fileName().c_str(),
                    null_raw_value_s);
            throw 1;
        }
        has_null_raw_value = true;
    }

    // A field can print more (or fewer) than the default 6 decimals, at most 15 significant digits.
    const char *decimals_s = xmqGetStringRel(doc, "decimals", field);
    int decimals = check_decimals(decimals_s, dd);
    if (decimals_s && !is_numeric)
    {
        warning("(driver) error in %s, decimals can only be set for a numeric field, not for %s.\n",
                dd->fileName().c_str(), name.c_str());
        throw 1;
    }

    const char *transform_payload_s = xmqGetStringRel(doc, "transform_payload", field);
    bool use_tpl_aes_cbc_iv_payload_transform = false;
    int payload_offset = 0;
    int payload_length = 0;
    int tpl_acc_offset = 0;
    if (transform_payload_s)
    {
        vector<string> parts = splitString(transform_payload_s, ',');
        for (string &part : parts) trimWhitespace(&part);

        string transform_payload_name = parts[0];
        if (transform_payload_name == "tpl_aes_cbc_iv")
        {
            use_tpl_aes_cbc_iv_payload_transform = true;
            if (parts.size() == 4)
            {
                payload_offset = atoi(parts[1].c_str());
                payload_length = atoi(parts[2].c_str());
                tpl_acc_offset = atoi(parts[3].c_str());
            }
            else if (parts.size() != 1)
            {
                warning("(driver) error in %s, transform_payload tpl_aes_cbc_iv must be either "
                        "\"tpl_aes_cbc_iv\" or \"tpl_aes_cbc_iv,<payload_offset>,<payload_length>,<tpl_acc_offset>\" not \"%s\"\n",
                        dd->fileName().c_str(), transform_payload_s);
                use_tpl_aes_cbc_iv_payload_transform = false;
            }
        }
        else
        {
            warning("(driver) error in %s, unknown transform_payload \"%s\"\n",
                    dd->fileName().c_str(), transform_payload_s);
        }
    }
    const char *payload_offset_s = xmqGetStringRel(doc, "payload_offset", field);
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (payload_offset_s) payload_offset = atoi(payload_offset_s);
    }

    const char *payload_length_s = xmqGetStringRel(doc, "payload_length", field);
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (payload_length_s) payload_length = atoi(payload_length_s);
    }

    const char *tpl_acc_offset_s = xmqGetStringRel(doc, "payload_tpl_acc_offset", field);
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (tpl_acc_offset_s) tpl_acc_offset = atoi(tpl_acc_offset_s);
    }

    // Now find all matchers.
    FieldMatcher match = FieldMatcher::build();
    dd->tmp_matcher_ = &match;
    int num_matches = xmq_foreach(doc, "match", add_match, dd, field);
    // Check if there were any matches at all, if not, then disable the matcher.
    match.active = num_matches > 0;

    if (match.active && match_entire_payload)
    {
        warning("(driver) error in %s, match_entire_payload cannot be combined with match { }.\n",
                dd->fileName().c_str());
        match_entire_payload = false;
    }

    if (match.active && match_entire_frame)
    {
        warning("(driver) error in %s, match_entire_frame cannot be combined with match { }.\n",
                dd->fileName().c_str());
        match_entire_frame = false;
    }

    if (use_tpl_aes_cbc_iv_payload_transform && !match_entire_payload)
    {
        warning("(driver) error in %s, transform_payload requires match_entire_payload = true.\n",
                dd->fileName().c_str());
        use_tpl_aes_cbc_iv_payload_transform = false;
    }

    // A field can reuse a named template's lookup(s), declaring only the
    // properties (eg. pre_shift_right) it wants to override.
    XMQNode *template_field_node = NULL;
    const char *template_name = xmqGetStringRel(doc, "template", field);
    if (template_name)
    {
        auto it = dd->templates_.find(template_name);
        if (it == dd->templates_.end())
        {
            warning("(driver) error in %s, field %s refers to unknown template \"%s\"\n",
                    dd->fileName().c_str(), name.c_str(), template_name);
        }
        else
        {
            template_field_node = it->second;
        }
    }

    // Now find all lookups. Pair the field's own lookup{} blocks (in document order) with
    // the template's lookup{} blocks (also in document order); each pair is parsed together,
    // the field's own properties/map{} entries winning over the template's.
    Translate::Lookup lookup = Translate::Lookup();
    dd->tmp_lookup_ = &lookup;

    vector<XMQNode*> field_lookup_nodes;
    xmq_foreach(doc, "lookup", collect_node, &field_lookup_nodes, field);

    vector<XMQNode*> template_lookup_nodes;
    if (template_field_node)
    {
        xmq_foreach(doc, "lookup", collect_node, &template_lookup_nodes, template_field_node);
    }

    size_t num_lookup_nodes = field_lookup_nodes.size() > template_lookup_nodes.size() ?
        field_lookup_nodes.size() : template_lookup_nodes.size();

    for (size_t i = 0; i < num_lookup_nodes; ++i)
    {
        XMQNode *fl = i < field_lookup_nodes.size() ? field_lookup_nodes[i] : NULL;
        XMQNode *tl = i < template_lookup_nodes.size() ? template_lookup_nodes[i] : NULL;
        dd->tmp_template_lookup_ = tl;
        add_lookup(doc, fl ? fl : tl, dd);
    }
    dd->tmp_template_lookup_ = NULL;
    int num_lookups = (int)num_lookup_nodes;

    if (is_numeric)
    {
        if (calculate == "")
        {
            dd->addNumericFieldWithExtractor(
                name,
                info,
                properties,
                quantity,
                vif_scaling,
                dif_signedness,
                match,
                display_unit,
                force_scale,
                override_vif_unit
                );
            if (has_null_value)
            {
                dd->lastAddedField()->setNullValue(null_value);
            }
            if (has_null_raw_value)
            {
                dd->lastAddedField()->setNullRawValue(null_raw_value);
            }
        }
        else
        {
            if (!match.active)
            {
                dd->addNumericFieldWithCalculator(
                    name,
                    info,
                    properties,
                    quantity,
                    calculate,
                    display_unit
                    );
            }
            else
            {
                dd->addNumericFieldWithCalculatorAndMatcher(
                    name,
                    info,
                    properties,
                    quantity,
                    calculate,
                    match,
                    display_unit
                    );
                if (has_null_raw_value)
                {
                    dd->lastAddedField()->setNullRawValue(null_raw_value);
                }
            }
        }
        dd->lastAddedField()->setChange(change);
        dd->lastAddedField()->setDecimals(decimals);
    }
    else
    {
        if (num_lookups > 0)
        {
            dd->addStringFieldWithExtractorAndLookup(
                name,
                info,
                properties,
                match,
                lookup,
                quantity
                );
        }
        else
        {
            dd->addStringFieldWithExtractor(
                name,
                info,
                properties,
                match,
                ixml,
                match_entire_payload,
                quantity
                );
            if (match_entire_frame)
            {
                dd->lastAddedField()->matchEntireFrame(true);
            }
            if (rs != ReadableString::Unknown)
            {
                dd->lastAddedField()->setReadableString(rs);
            }
            if (use_tpl_aes_cbc_iv_payload_transform)
            {
                dd->lastAddedField()->setTPLAESCBCIVPayloadTransform(payload_offset, payload_length, tpl_acc_offset);
            }
        }
    }
    if (deprecated_by)
    {
        dd->lastAddedField()->markAsDeprecatedBy(deprecated_by);
    }

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_match(XMQDoc *doc, XMQNode *match, DriverDynamic *dd)
{
    FieldMatcher *fm = dd->tmp_matcher_;

    if (checked_set_difvifkey(xmqGetStringRel(doc, "difvifkey", match), fm, dd)) return XMQ_CONTINUE;

    checked_set_measurement_type(xmqGetStringRel(doc, "measurement_type", match), fm, dd);

    checked_set_vif_range(xmqGetStringRel(doc, "vif_range", match), fm, dd);

    checked_set_indexnr(xmqGetStringRel(doc, "index_nr", match), fm, dd);
    checked_set_storagenr_range(xmqGetStringRel(doc, "storage_nr", match), fm, dd);
    checked_set_tariffnr_range(xmqGetStringRel(doc, "tariff_nr", match), fm, dd);
    checked_set_subunitnr_range(xmqGetStringRel(doc, "subunit_nr", match), fm, dd);

    xmq_foreach(doc, "add_combinable", add_combinable, dd, match);
    xmq_foreach(doc, "add_combinable_raw", add_combinable_raw, dd, match);

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_combinable(XMQDoc *doc, XMQNode *match, DriverDynamic *dd)
{
    FieldMatcher *fm = dd->tmp_matcher_;

    checked_add_vif_combinable(xmqGetStringRel(doc, ".", match), fm, dd);

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_combinable_raw(XMQDoc *doc, XMQNode *match, DriverDynamic *dd)
{
    FieldMatcher *fm = dd->tmp_matcher_;

    checked_add_vif_combinable_raw(xmqGetStringRel(doc, ".", match), fm, dd);

    return XMQ_CONTINUE;
}

/**
   add_map:
   Add a mapping from a value (bits,index,decimal) to a string name.

   map {
       name  = SURGE
       value = 0x02
       test  = set
   }
*/
uint64_t checked_map_from(XMQDoc *doc, XMQNode *map, DriverDynamic *dd)
{
    const char *bit_s = xmqGetStringRel(doc, "bit", map);
    if (bit_s)
    {
        long v = check_long_property(bit_s, "bit", dd);
        return (uint64_t)1 << v;
    }
    return checked_value(xmqGetStringRel(doc, "value", map), dd);
}

XMQProceed DriverDynamic::add_map(XMQDoc *doc, XMQNode *map, DriverDynamic *dd)
{
    const char *name_s = xmqGetStringRel(doc, "name", map);
    if (!name_s)
    {
        warning("(driver) error in %s, a map must have a flag name.\n",
                dd->driverInfo()->getDynamicFileName().c_str());
        return XMQ_CONTINUE;
    }

    if (dd->driverInfo()->hasFlagsInDriver() &&
        dd->tmp_rule_->type == Translate::MapType::BitToString &&
        !dd->driverInfo()->hasFlag(name_s))
    {
        warning("(driver) error in %s, trying to use (%s) in a map but it is not declared in flags {...}.\n",
                dd->driverInfo()->getDynamicFileName().c_str(),
                name_s);
        return XMQ_CONTINUE;
    }

    uint64_t value = checked_map_from(doc, map, dd);
    TestBit test_type = checked_test_type(xmqGetStringRel(doc, "test", map), dd);

    dd->tmp_rule_->add(Translate::Map(value, name_s, test_type));

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_inherited_map(XMQDoc *doc, XMQNode *map, DriverDynamic *dd)
{
    uint64_t value = checked_map_from(doc, map, dd);

    for (Translate::Map &m : dd->tmp_rule_->map)
    {
        if (m.from == value)
        {
            // The field's own lookup already declares a map{} entry for this bit/value,
            // it wins over the template's.
            return XMQ_CONTINUE;
        }
    }

    const char *name = xmqGetStringRel(doc, "name", map);
    TestBit test_type = checked_test_type(xmqGetStringRel(doc, "test", map), dd);

    if (dd->driverInfo()->hasFlagsInDriver() &&
        dd->tmp_rule_->type == Translate::MapType::BitToString &&
        !dd->driverInfo()->hasFlag(name))
    {
        warning("(driver) error in %s, trying to use (%s) in a template map but it is not declared in flags {...}.\n",
                dd->driverInfo()->getDynamicFileName().c_str(),
                name);
        return XMQ_CONTINUE;
    }

    dd->tmp_rule_->add(Translate::Map(value, name, test_type));

    return XMQ_CONTINUE;
}

/**
    add_lookup:
    Add a lookup from bits,index or decimal to a sequence of string tokens.
    Or fallback to the name (ERROR_FLAGS_8) suffixed by the untranslateable bits.

    lookup {
        name               = ERROR_FLAGS
        map_type           = BitToString
        mask_bits          = 0xffff
        pre_shift_right    = 4    // optional: shift the input bits right by this much
                                   // before mask_bits/map matching, so the same map{}
                                   // table can be reused at different bit offsets.
        default_message    = OK
        map { } map {}
    }
*/
XMQProceed DriverDynamic::add_lookup(XMQDoc *doc, XMQNode *lookup, DriverDynamic *dd)
{
    // If this lookup was paired with a template lookup (see add_field), any property
    // not declared on lookup itself is taken from the template instead. The template's
    // map{} entries are inherited and merged with the field's own (a field's own entry
    // for a given bit/value wins over the template's). NULL when there is no template
    // in play.
    XMQNode *fallback = dd->tmp_template_lookup_;

    const char *name = xmqGetStringRel(doc, "name", lookup);
    if (!name && fallback) name = xmqGetStringRel(doc, "name", fallback);

    const char *map_type_s = xmqGetStringRel(doc, "map_type", lookup);
    if (!map_type_s && fallback) map_type_s = xmqGetStringRel(doc, "map_type", fallback);
    Translate::MapType map_type = checked_map_type(map_type_s, dd);

    const char *mask_bits_s = xmqGetStringRel(doc, "mask_bits", lookup);
    if (!mask_bits_s && fallback) mask_bits_s = xmqGetStringRel(doc, "mask_bits", fallback);
    uint64_t mask_bits = checked_mask_bits(mask_bits_s, dd);

    const char *pre_shift_right_s = xmqGetStringRel(doc, "pre_shift_right", lookup);
    if (!pre_shift_right_s && fallback) pre_shift_right_s = xmqGetStringRel(doc, "pre_shift_right", fallback);

    const char *default_message = xmqGetStringRel(doc, "default_message", lookup);
    if (!default_message && fallback) default_message = xmqGetStringRel(doc, "default_message", fallback);

    if (default_message == NULL) default_message = "";

    Translate::Rule rule = Translate::Rule(name, map_type);
    dd->tmp_rule_ = &rule;

    rule.set(MaskBits(mask_bits));
    if (pre_shift_right_s)
    {
        long shift = check_long_property(pre_shift_right_s, "pre_shift_right", dd);
        rule.set(PreShiftRight(shift));
    }
    rule.set(DefaultMessage(default_message));

    xmq_foreach(doc, "map", add_map, dd, lookup);
    if (fallback)
    {
        // Inherit the template's map{} entries too, merging them with the field's own.
        // A field's own entry for a given bit/value wins over the template's.
        xmq_foreach(doc, "map", add_inherited_map, dd, fallback);
    }

    dd->tmp_lookup_->add(rule);

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_mfct_tpl_status_map(XMQDoc *doc, XMQNode *map, Translate::Rule *rule)
{
    const char *name = xmqGetStringRel(doc, "name", map);
    const char *value_s = xmqGetStringRel(doc, "value", map);
    const char *test_s = xmqGetStringRel(doc, "test", map);

    if (!name || !value_s || !test_s) return XMQ_CONTINUE;

    uint64_t value = strtoull(value_s, NULL, 0);
    TestBit test = (strcasecmp(test_s, "set") == 0) ? TestBit::Set : TestBit::NotSet;

    rule->add(Translate::Map(value, name, test));

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_mfct_tpl_status(XMQDoc *doc, XMQNode *node, DriverInfo *di)
{
    const char *mask_bits_s = xmqGetStringRel(doc, "mask_bits", node);
    const char *default_message = xmqGetStringRel(doc, "default_message", node);

    uint64_t mask_bits = mask_bits_s ? strtoull(mask_bits_s, NULL, 0) : 0xff;
    if (!default_message) default_message = "OK";

    Translate::Rule rule("TPL_STS", Translate::MapType::BitToString);
    rule.set(MaskBits(mask_bits));
    rule.set(DefaultMessage(default_message));

    xmq_foreach(doc, "map", add_mfct_tpl_status_map, &rule, node);

    Translate::Lookup lookup;
    lookup.add(rule);
    di->mfctTPLStatusBits() = lookup;

    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_default_key(XMQDoc *doc, XMQNode *node, DriverInfo *di)
{
    const char *key_s = xmqGetStringRel(doc, ".", node);
    if (!key_s) return XMQ_CONTINUE;

    vector<uchar> key;
    if (!hex2bin(key_s, &key) || key.size() != 16)
    {
        warning("(driver) invalid default_key '%s' in %s (must be 32 hex chars)\n",
                key_s, di->getDynamicFileName().c_str());
        return XMQ_CONTINUE;
    }
    di->addDefaultKey(key);
    return XMQ_CONTINUE;
}

XMQProceed DriverDynamic::add_flag(XMQDoc *doc, XMQNode *node, DriverInfo *di)
{
    di->markHasFlagsInDriver();

    const char *name_s = xmqGetStringRel(doc, "name", node);
    if (!name_s)
    {
        warning("(driver) error in %s, a declared flag must have a name.\n",
                di->getDynamicFileName().c_str());
        return XMQ_CONTINUE;
    }
    string name = name_s;
    const char *info_s = xmqGetStringRel(doc, "info", node); // Is optional.
    if (!info_s) info_s = "";
    string info = info_s;

    if (di->hasFlag(name))
    {
        warning("(driver) error in %s, trying to declare flag %s twice.\n",
                di->getDynamicFileName().c_str(),
                name_s);
        return XMQ_CONTINUE;
    }
    di->addFlag(name, info);

    return XMQ_CONTINUE;
}

string check_driver_name(const char *name, string file)
{
    if (!name)
    {
        warning("(driver) error in %s, cannot find: driver/name\n"
                "%s\n"
                "A driver file looks like this: driver { name = abc123 ... }\n"
                "%s\n",
                file.c_str(),
                line,
                line);
        throw 1;
    }

    if (!is_lowercase_alpha_num_underscore(name))
    {
        warning("(driver) error in %s, bad driver name: %s\n"
                "%s\n"
                "The driver name must consist of lower case ascii a-z, digits 0-9 and _ .\n"
                "%s\n",
                file.c_str(),
                name,
                line,
                line);
        throw 1;
    }

    return name;
}

MeterType check_meter_type(const char *meter_type_s, string file)
{
    if (!meter_type_s)
    {
        warning("(driver) error in %s, cannot find: driver/meter_type\n"
                "%s\n"
                "Remember to add: meter_type = ...\n"
                "Available meter types are:\n%s\n"
                "%s\n",
                file.c_str(),
                line,
                availableMeterTypes(),
                line);
        throw 1;
    }

    MeterType meter_type = toMeterType(meter_type_s);

    if (meter_type == MeterType::UnknownMeter)
    {
        warning("(driver) error in %s, unknown meter type: %s\n"
                "%s\n"
                "Available meter types are:\n%s\n"
                "%s\n",
                file.c_str(),
                meter_type_s,
                line,
                availableMeterTypes(),
                line);
        throw 1;
    }

    return meter_type;
}

string check_aliases(const char *aliases, string file)
{
    if (!aliases)
    {
        return "";
    }

    return aliases;
}

string check_default_fields(const char *default_fields, string file)
{
    if (!default_fields)
    {
        warning("(driver) error in %s, cannot find: driver/default_fields\n"
                "%s\n"
                "Remember to add for example: default_fields = name,id,total_m3,timestamp\n"
                "Where you change total_m3 to your meters most important field.\n"
                "%s\n",
                file.c_str(),
                line,
                line);
        throw 1;
    }

    return default_fields;
}

void check_detection_triplets(DriverInfo *di, string file)
{
    if (di->mvts().size() == 0)
    {
        warning("(driver) error in %s, cannot find any detection triplets: driver/detect/mvt\n"
                "%s\n"
                "Remember to add: detect { mvt = AAA,05,07 mvt = AAA,06,07 ... }\n"
                "The triplets consists of MANUFACTURER,VERSION,TYPE\n"
                "You can see these values when listening to all meters.\n"
                "The manufacturer can be given as three uppercase characters A-Z\n"
                "or as 4 lower case hex digits.\n"
                "%s\n",
                file.c_str(),
                line,
                line);
        throw 1;
    }
}

string check_field_name(const char *name, DriverDynamic *dd)
{
    if (!name)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/name\n"
                "%s\n"
                "Remember to add for example: field { name = total ... }\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    string vname;
    Unit u;
    if (extractUnit(string(name), &vname, &u))
    {
        // Special exception to allow operating_time_h
        Quantity q = toQuantity(u);
        if (q != Quantity::PointInTime && q != Quantity::Time)
        {
            warning("(driver) error in %s, bad field name %s (field names should not have units)\n"
                    "%s\n"
                    "The field name should not have a unit since units are added automatically.\n"
                    "Either indirectly based on the quantity or directly based on the display_unit.\n"
                    "%s\n",
                    dd->fileName().c_str(),
                    name,
                    line,
                    line);
        }
    }

    return name;
}

string check_field_info(const char *info, DriverDynamic *dd)
{
    if (!info) return "";

    return info;
}

string check_field_ixml(const char *ixml, DriverDynamic *dd)
{
    if (!ixml) return "";

    return ixml;
}

bool check_field_match_entire_payload(const char *mep, DriverDynamic *dd)
{
    if (!mep) return false;

    if (!strcmp(mep, "true")) return true;
    if (!strcmp(mep, "false")) return false;

    warning("(driver) error in %s, match_entire_payload must be true/false not \"%s\"\n",
            dd->fileName().c_str(), mep);

    return false;
}

bool check_boolean_property(const char *value, const char *property, DriverDynamic *dd, bool default_value)
{
    if (!value) return default_value;

    if (!strcmp(value, "true")) return true;
    if (!strcmp(value, "false")) return false;

    warning("(driver) error in %s, %s must be true/false not \"%s\"\n",
            dd->fileName().c_str(), property, value);

    return default_value;
}

long check_long_property(const char *value, const char *property, DriverDynamic *dd)
{
    char *end;
    errno = 0;

    long val = strtol(value, &end, 10);

    if (end == value || errno == ERANGE || *end != '\0')
    {
        warning("(driver) error in %s, bad integer: %s\n",
                dd->fileName().c_str(),
                value);
        throw 1;
    }

    return val;
}

bool check_field_match_entire_frame(const char *mef, DriverDynamic *dd)
{
    if (!mef) return false;

    if (!strcmp(mef, "true")) return true;
    if (!strcmp(mef, "false")) return false;

    warning("(driver) error in %s, match_entire_frame must be true/false not \"%s\"\n",
            dd->fileName().c_str(), mef);

    return false;
}

Quantity check_field_quantity(const char *quantity_s, DriverDynamic *dd)
{
    if (!quantity_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/quantity\n"
                "%s\n"
                "Remember to add for example: field { quantity = Volume ... }\n"
                "Available quantities:\n%s\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                availableQuantities(),
                line);
        throw 1;
    }

    Quantity quantity = toQuantity(quantity_s);

    if (quantity == Quantity::Unknown)
    {
        warning("(driver) error in %s, bad quantity: %s\n"
                "%s\n"
                "Available quantities:\n"
                "%s\n"
                "%s\n",
                dd->fileName().c_str(),
                quantity_s,
                line,
                availableQuantities(),
                line);
        throw 1;
    }

    return quantity;
}

Change check_field_change(Quantity q, const char *change_s, DriverDynamic *dd)
{
    if (!change_s)
    {
        // It is permitted not to have a change setting for backwards compatibility reasons.
        // Also we can make an educated guess on the change for different quantities.
        // Like Temperature becomes Sample and Energy becomes Increasing.
        // If you create a calculated field: net_water_m3 = total_m3 - total_backward_3
        // then you should mark it with change = Net, since the default will be Increasing.

        return defaultChangeForQuantity(q);
    }

    Change change = toChange(change_s);

    if (change == Change::Unknown)
    {
        warning("(driver) error in %s, bad change: %s\n"
                "%s\n"
                "Available change:\n"
                "Instant    (Sample of the current value, eg temperature or power.)\n"
                "Net        (Net balance of imported/exported energy.)\n"
                "Increasing (Total water consumption always increasing unless reset.\n",
                dd->fileName().c_str(),
                change_s,
                line);
        throw 1;
    }

    return change;
}

ReadableString check_field_readable_string(const char *rs_s, DriverDynamic *dd)
{
    if (!rs_s) return ReadableString::Unknown;

    ReadableString rs = toReadableString(rs_s);

    if (rs == ReadableString::Unknown)
    {
        warning("(driver) error in %s, bad readable_string: %s\n"
                "Available readable_string:\n"
                "Normal\n"
                "Reversed\n",
                dd->fileName().c_str(),
                rs_s);
        throw 1;
    }

    return rs;
}

int check_decimals(const char *decimals_s, DriverDynamic *dd)
{
    if (!decimals_s)
    {
        return DEFAULT_DECIMALS;
    }

    int d = -1;
    size_t len = strlen(decimals_s);
    if (len >= 1 && len <= 2 && isdigit(decimals_s[0]) && (len == 1 || isdigit(decimals_s[1])))
    {
        d = atoi(decimals_s);
    }
    if (d < 0 || d > MAX_DECIMALS)
    {
        warning("(driver) error in %s, bad decimals: %s\n"
                "%s\n"
                "decimals must be an integer from 0 to %d, the default is %d.\n"
                "%s\n",
                dd->fileName().c_str(),
                decimals_s,
                line,
                MAX_DECIMALS,
                DEFAULT_DECIMALS,
                line);
        throw 1;
    }
    return d;
}

VifScaling check_vif_scaling(const char *vif_scaling_s, DriverDynamic *dd)
{
    if (!vif_scaling_s)
    {
        return VifScaling::Auto;
    }

    VifScaling vif_scaling = toVifScaling(vif_scaling_s);

    if (vif_scaling == VifScaling::Unknown)
    {
        warning("(driver) error in %s, bad vif scaling: %s\n"
                "%s\n"
                "Available vif scalings:\n"
                "Auto\n"
                "None\n"
                "%s\n",
                dd->fileName().c_str(),
                vif_scaling_s,
                line,
                line);
        throw 1;
    }

    return vif_scaling;
}

DifSignedness check_dif_signedness(const char *dif_signedness_s, DriverDynamic *dd)
{
    if (!dif_signedness_s)
    {
        return DifSignedness::Signed;
    }

    DifSignedness dif_signedness = toDifSignedness(dif_signedness_s);

    if (dif_signedness == DifSignedness::Unknown)
    {
        warning("(driver) error in %s, bad dif signedness: %s\n"
                "%s\n"
                "Available dif signedness:\n"
                "Signed\n"
                "Unsigned\n"
                "%s\n",
                dd->fileName().c_str(),
                dif_signedness_s,
                line,
                line);
        throw 1;
    }

    return dif_signedness;
}

PrintProperties check_print_properties(const char *print_properties_s, DriverDynamic *dd)
{
    if (!print_properties_s)
    {
        return PrintProperties(0);
    }

    PrintProperties print_properties = toPrintProperties(print_properties_s);
    if (print_properties.hasUnknown())
    {
        warning("(driver) error in %s, unknown attributes: %s\n",
                dd->fileName().c_str(),
                print_properties_s);
        throw 1;
    }

    return print_properties;
}

string get_translation(XMQDoc *doc, XMQNode *node, string name, string lang)
{
    string xpath = name+"/"+lang;
    const char *txt = xmqGetStringRel(doc, xpath.c_str(), node);
    if (!txt)
    {
        xpath = name+"/en";
        txt = xmqGetStringRel(doc, xpath.c_str(), node);
        if (!txt)
        {
            txt = "";
        }
    }

    return txt;
}

string check_calculate(const char *formula, DriverDynamic *dd)
{
    if (!formula) return "";

    return formula;
}

Unit check_display_unit(const char *display_unit_s, DriverDynamic *dd)
{
    if (!display_unit_s)
    {
        return Unit::Unknown;
    }

    Unit u = toUnit(display_unit_s);
    if (u == Unit::Unknown)
    {
        warning("(driver) error in %s, unknown display unit: %s\n"
                "Available units:\n"
                "%s\n",
                dd->fileName().c_str(),
                display_unit_s,
                availableUnits());
        throw 1;
    }

    return u;
}

double check_force_scale(const char *force_scale, DriverDynamic *dd)
{
    if (force_scale == 0) return 1.0;

    const char *start = force_scale;
    const char *stop = force_scale+strlen(force_scale);
    while (start < stop && (*start == ' ' || *start == '\n')) start++;
    while (start < stop && (*stop == ' ' || *stop == '\n')) stop--;

    const char *slash = strchr(force_scale, '/');
    if (slash == NULL)
    {
        char *end;
        double d = strtod(start, &end);
        if (end != stop)
        {
            warning("(driver) error in %s, unparseable force_scale: %s\n"
                    "You can force scales such as:\n"
                    "3.14\n"
                    "2/3\n"
                    "12.5\n"
                    "12.5/5.3\n",
                    dd->fileName().c_str(),
                    force_scale);
            throw 1;
        }
        return d;
    }

    const char *numerator_stop = slash;
    const char *denominator_start = slash+1;
    while (start < numerator_stop && (*numerator_stop == ' ' || *numerator_stop == '\n')) numerator_stop--;
    while (denominator_start < stop && (*denominator_start == ' ' || *denominator_start == '\n')) denominator_start++;

    char *end;
    double num = strtod(start, &end);
    if (end != numerator_stop)
    {
        warning("(driver) error in %s, unparseable numerator in force_scale: %s\n"
                "You can force scales such as:\n"
                "3.14\n"
                "2/3\n"
                "12.5\n"
                "12.5/5.3\n",
                dd->fileName().c_str(),
                force_scale);
        throw 1;
    }

    double denom = strtod(denominator_start, &end);
    if (end != stop)
    {
        warning("(driver) error in %s, unparseable denominator in force_scale: %s\n"
                "You can force scales such as:\n"
                "3.14\n"
                "2/3\n"
                "12.5\n"
                "12.5/5.3\n",
                dd->fileName().c_str(),
                force_scale);
        throw 1;
    }

    double d = num / denom;
    return d;
}

Unit check_override_vif_unit(const char *override_vif_unit_s, DriverDynamic *dd)
{
    if (!override_vif_unit_s)
    {
        return Unit::Unknown;
    }

    Unit u = toUnit(override_vif_unit_s);
    if (u == Unit::Unknown)
    {
        warning("(driver) error in %s, unknown override vif unit: %s\n"
                "Available units:\n"
                "%s\n",
                dd->fileName().c_str(),
                override_vif_unit_s,
                availableUnits());
        throw 1;
    }

    return u;
}

bool checked_set_difvifkey(const char *difvifkey_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!difvifkey_s) return false;

    bool invalid_hex = false;
    bool hex = isHexStringStrict(difvifkey_s, &invalid_hex);

    if (!hex || invalid_hex)
    {
        warning("(driver) error in %s, bad divfikey: %s\n"
                "%s\n"
                "Should be all hex.\n"
                "%s\n",
                dd->fileName().c_str(),
                difvifkey_s,
                line,
                line);
        throw 1;
    }

    fm->set(DifVifKey(difvifkey_s));

    return true;
}

void checked_set_measurement_type(const char *measurement_type_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!measurement_type_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/match/measurement_type\n"
                "%s\n"
                "Remember to add for example: match { measurement_type = Instantaneous ... }\n"
                "Available measurement types:\n"
                "Instantaneous\n"
                "Minimum\n"
                "Maximum\n"
                "AtError\n"
                "Any\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    MeasurementType measurement_type = toMeasurementType(measurement_type_s);

    if (measurement_type == MeasurementType::Unknown)
    {
        warning("(driver) error in %s, bad measurement_type: %s\n"
                "%s\n"
                "Available measurement types:\n"
                "Instantaneous\n"
                "Minimum\n"
                "Maximum\n"
                "AtError\n"
                "Any\n"
                "%s\n",
                dd->fileName().c_str(),
                measurement_type_s,
                line,
                line);
        throw 1;
    }

    fm->set(measurement_type);
}

void checked_set_vif_range(const char *vif_range_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!vif_range_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/match/vif_range\n"
                "%s\n"
                "Remember to add for example: match { ... vif_range = ReturnTemperature ... }\n"
                "Available vif ranges:\n"
                "%s\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                availableVIFRanges().c_str(),
                line);
        throw 1;
    }

    VIFRange vif_range = toVIFRange(vif_range_s);

    if (vif_range == VIFRange::None)
    {
        warning("(driver) error in %s, bad vif_range: %s\n"
                "%s\n"
                "Available vif ranges:\n"
                "%s\n"
                "%s\n",
                dd->fileName().c_str(),
                vif_range_s,
                line,
                availableVIFRanges().c_str(),
                line);
        throw 1;
    }

    fm->set(vif_range);
}

void checked_set_indexnr(const char *indexnr_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!indexnr_s) return;

    bool ok = isNumber(indexnr_s);
    if (!ok)
    {
        warning("(driver) error in %s, bad indexnr: %s\n"
                "%s\n",
                dd->fileName().c_str(),
                indexnr_s,
                line);
        throw 1;
    }

    fm->set(IndexNr(atoi(indexnr_s)));
}

void checked_set_storagenr_range(const char *storagenr_range_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!storagenr_range_s) return;

    auto fields = splitString(storagenr_range_s, ',');
    bool ok = isNumber(fields[0]);
    if (fields.size() > 1)
    {
        ok &= isNumber(fields[1]);
    }
    if (!ok || fields.size() > 2)
    {
        warning("(driver) error in %s, bad storagenr_range: %s\n"
                "%s\n",
                dd->fileName().c_str(),
                storagenr_range_s,
                line);
        throw 1;
    }

    if (fields.size() == 1)
    {
        fm->set(StorageNr(atoi(fields[0].c_str())));
    }
    else
    {
        fm->set(StorageNr(atoi(fields[0].c_str())),
                StorageNr(atoi(fields[1].c_str())));
    }
}

void checked_set_tariffnr_range(const char *tariffnr_range_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!tariffnr_range_s) return;

    auto fields = splitString(tariffnr_range_s, ',');
    bool ok = isNumber(fields[0]);
    if (fields.size() > 1)
    {
        ok &= isNumber(fields[1]);
    }
    if (!ok || fields.size() > 2)
    {
        warning("(driver) error in %s, bad tariffnr_range: %s\n"
                "%s\n",
                dd->fileName().c_str(),
                tariffnr_range_s,
                line);
        throw 1;
    }

    if (fields.size() == 1)
    {
        fm->set(TariffNr(atoi(fields[0].c_str())));
    }
    else
    {
        fm->set(TariffNr(atoi(fields[0].c_str())),
                TariffNr(atoi(fields[1].c_str())));
    }
}

void checked_set_subunitnr_range(const char *subunitnr_range_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!subunitnr_range_s) return;

    auto fields = splitString(subunitnr_range_s, ',');
    bool ok = isNumber(fields[0]);
    if (fields.size() > 1)
    {
        ok &= isNumber(fields[1]);
    }
    if (!ok || fields.size() > 2)
    {
        warning("(driver) error in %s, bad subunitnr_range: %s\n"
                "%s\n",
                dd->fileName().c_str(),
                subunitnr_range_s,
                line);
        throw 1;
    }

    if (fields.size() == 1)
    {
        fm->set(SubUnitNr(atoi(fields[0].c_str())));
    }
    else
    {
        fm->set(SubUnitNr(atoi(fields[0].c_str())),
                SubUnitNr(atoi(fields[1].c_str())));
    }
}


void checked_add_vif_combinable(const char *vif_combinable_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!vif_combinable_s) return;

    VIFCombinable vif_combinable = toVIFCombinable(vif_combinable_s);

    if (vif_combinable == VIFCombinable::None)
    {
        warning("(driver) error in %s, bad vif_combinable: %s\n"
                "%s\n"
                "Available vif combinables:\n"
                "%s\n"
                "%s\n",
                dd->fileName().c_str(),
                vif_combinable_s,
                line,
                availableVIFCombinables().c_str(),
                line);
        throw 1;
    }

    fm->add(vif_combinable);
}

void checked_add_vif_combinable_raw(const char *vif_combinable_raw_s, FieldMatcher *fm, DriverDynamic *dd)
{
    if (!vif_combinable_raw_s) return;

    uint16_t raw_value = (uint16_t)strtoul(vif_combinable_raw_s, NULL, 0);
    fm->add(VIFCombinableRaw(raw_value));
}

Translate::MapType checked_map_type(const char *map_type_s, DriverDynamic *dd)
{
    if (!map_type_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/lookup/map_type\n"
                "%s\n"
                "Remember to add for example: lookup { map_type = BitToString ... }\n"
                "Available map types:\n"
                "BitToString\n"
                "IndexToString\n"
                "DecimalsToString\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    Translate::MapType map_type = toMapType(map_type_s);

    if (map_type == Translate::MapType::Unknown)
    {
        warning("(driver) error in %s, bad map_type: %s\n"
                "%s\n"
                "Available map types:\n"
                "BitToString\n"
                "IndexToString\n"
                "DecimalToString\n"
                "%s\n",
                dd->fileName().c_str(),
                map_type_s,
                line,
                line);
        throw 1;
    }

    return map_type;
}


uint64_t checked_mask_bits(const char *mask_bits_s, DriverDynamic *dd)
{
    if (!mask_bits_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/lookup/mask_bits\n"
                "%s\n"
                "Remember to add for example: lookup { mask_bits = 0x00ff ... }\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    uint64_t mask = strtoull(mask_bits_s, NULL, 16);

    return mask;
}

uint64_t checked_value(const char *value_s, DriverDynamic *dd)
{
    if (!value_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/lookup/map/value\n"
                "%s\n"
                "Remember to add for example: lookup { map { ... value = 0x01 ... }}\n"
                "or a bit                     lookup { map { ... bit = 8 ... }}\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    uint64_t value = strtoull(value_s, NULL, 16);

    return value;
}

TestBit checked_test_type(const char *test_s, DriverDynamic *dd)
{
    if (!test_s)
    {
        warning("(driver) error in %s, cannot find: driver/fields/field/lookup/map/test\n"
                "%s\n"
                "Remember to add for example: lookup { map { test = Set }  }\n"
                "Available test types:\n"
                "Set\n"
                "NotSet\n"
                "%s\n",
                dd->fileName().c_str(),
                line,
                line);
        throw 1;
    }

    TestBit test_type = toTestBit(test_s);

    if (test_type == TestBit::Unknown)
    {
        warning("(driver) error in %s, bad test: %s\n"
                "%s\n"
                "Available test types:\n"
                "Set\n"
                "NotSet\n"
                "%s\n",
                dd->fileName().c_str(),
                test_s,
                line,
                line);
        throw 1;
    }

    return test_type;
}
