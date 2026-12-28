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
#include"always.h"
#include"log.h"
#include"meters_common_implementation.h"
#include"translatebits.h"
#include"xmq.h"

#include"crypto/crc16.h"

#include"utils/fs.h"

#include<assert.h>
#include<memory>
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
uint64_t checked_map_from(XMQQuery *q, XMQNode *map, DriverDynamic *dd);
TestBit checked_test_type(const char *test_s, DriverDynamic *dd);
void checked_add_vif_combinable(const char *vif_range_s, FieldMatcher *fm, DriverDynamic *dd);
void checked_add_vif_combinable_raw(const char *vif_combinable_raw_s, FieldMatcher *fm, DriverDynamic *dd);

// A lookup in the driver failed for another reason than a missing key,
// eg the key is given twice. The query has the error.
static void throw_driver_lookup_error(XMQQuery *q, const string &file)
{
    warning("(driver) error in %s, %s", file.c_str(), xmqQueryError(q));
    throw 1;
}

// An xpath in the driver code could not be evaluated, or the memory ran out.
static void throw_driver_select_error(XMQDoc *doc, XMQSelection *sel)
{
    const char *file = xmqGetDocSourceName(doc);
    const char *msg = xmqSelectionError(sel);
    warning("(driver) error in %s, %s", file ? file : "", msg ? msg : "out of memory");
    throw 1;
}

// The selections are freed by a unique_ptr, since the code that handles the nodes can throw.
typedef unique_ptr<XMQSelection, void(*)(XMQSelection*)> SelectionOwner;

const char *line = "-------------------------------------------------------------------------------";

bool DriverDynamic::load(DriverInfo *di, const string &file_name, const char *content)
{
    if (!content)
    {
        if (!endsWith(file_name, ".xmq")) return false;
        if (!checkFileExists(file_name.c_str())) return false;
    }

    string file = file_name;
    XMQDoc *doc = NULL;
    XMQStatus rc = xmqNewDoc(&doc);
    assert(rc == XMQ_OK);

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

        ok = xmqParseBuffer(doc, buf.data(), buf.data()+buf.size(), NULL, 0) == XMQ_OK;
        di->setDynamicSource(string(buf.begin(), buf.end()));
    }
    else
    {
        file = "builtin";
        ok = xmqParseBuffer(doc, content, content+strlen(content), NULL, 0) == XMQ_OK;
        di->setDynamicSource(content);
    }

    if (!ok) {
        warning("(driver) error loading wmbusmeters driver file %s\n%s\n%s\n",
                file.c_str(),
                xmqDocError(doc),
                line);

        return false;
    }

    // The file name is used in the error messages of the lookups.
    xmqSetDocSourceName(doc, file.c_str());

    // Add the TPL flags and others declared in library.xmq
    di->addDefaultFlags();

    try
    {
        // The query is used for all lookups of the driver. It is freed when leaving the
        // try block, before the catch below frees the doc.
        XMQQuery *q = NULL;
        rc = xmqNewQuery(doc, NULL, &q);
        unique_ptr<XMQQuery, void(*)(XMQQuery*)> q_owner(q, xmqFreeQuery);
        if (rc != XMQ_OK)
        {
            warning("(driver) error in %s, cannot create a query, out of memory\n", file.c_str());
            throw 1;
        }

        const char *name_s = NULL;
        rc = xmqGetString(q, "/driver/name", &name_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        string name = check_driver_name(name_s, file);
        di->setName(name);

        const char *deprecated_by = NULL;
        rc = xmqGetString(q, "/driver/deprecated_by", &deprecated_by);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        if (deprecated_by)
        {
            // This driver is deprecated by:
            // "ultrimisv2 upgrade before 2027-01-01"
            di->setDeprecatedBy(deprecated_by);
        }
        const char *aliases_s = NULL;
        rc = xmqGetString(q, "/driver/aliases", &aliases_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        string aliases = check_aliases(aliases_s, file);
        di->setAliases(aliases);

        const char *meter_type_s = NULL;
        rc = xmqGetString(q, "/driver/meter_type", &meter_type_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        MeterType meter_type = check_meter_type(meter_type_s, file);
        di->setMeterType(meter_type);

        const char *info = NULL;
        rc = xmqGetString(q, "/driver/info", &info);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        if (info)
        {
            di->setInfo(info);
        }

        const char *default_fields_s = NULL;
        rc = xmqGetString(q, "/driver/default_fields", &default_fields_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        string default_fields = check_default_fields(default_fields_s, file);
        di->setDefaultFields(default_fields);

        const char *media_type_s = NULL;
        rc = xmqGetString(q, "/driver/force_media_type", &media_type_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
        if (media_type_s) di->setMediaType(media_type_s);

        if (!content)
        {
            verbose("(driver) loading driver %s from file %s\n", name.c_str(), file.c_str());
        }

        di->setDynamic(file, doc);

        SelectionOwner sel(NULL, xmqFreeSelection);
        XMQSelection *s = NULL;
        XMQNode *node = NULL;

        rc = xmqSelect(doc, "/driver/detect/mvt", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_detect(q, node, di);

        rc = xmqSelect(doc, "/driver/compact_frame_formats/difvif", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_compact_frame_format(q, node, di);

        rc = xmqSelect(doc, "/driver/mfct_tpl_status_bits", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_mfct_tpl_status(doc, q, node, di);

        rc = xmqSelect(doc, "/driver/default_keys/key", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_default_key(q, node, di);

        rc = xmqSelect(doc, "/driver/flags/flag", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_flag(q, node, di);
        rc = xmqSelect(doc, "/driver/fields/field/action", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node))
        {
            const char *val = NULL;
            rc = xmqGetStringRel(q, ".", node, &val);
            if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file);
            if (val && string(val) == "ExtractAsTelegram") di->setHasExtractAsTelegram(true);
        }
        sel.reset();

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

        // The query is used for all lookups of the fields. It is freed when leaving the
        // try block, also by an exception.
        XMQQuery *q = NULL;
        XMQStatus rc = xmqNewQuery(doc, NULL, &q);
        unique_ptr<XMQQuery, void(*)(XMQQuery*)> q_owner(q, xmqFreeQuery);
        if (rc != XMQ_OK)
        {
            warning("(driver) error in %s, cannot create a query, out of memory\n", file_name_.c_str());
            throw 1;
        }

        verbose("(driver) constructing driver %s from already loaded file %s\n",
                di.name().str().c_str(),
                fileName().c_str());

        const char *transform_payload_s = NULL;
        rc = xmqGetString(q, "/driver/transform_payload", &transform_payload_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, file_name_);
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

        SelectionOwner sel(NULL, xmqFreeSelection);
        XMQSelection *s = NULL;
        XMQNode *node = NULL;

        rc = xmqSelect(doc, "/driver/templates/template_field", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_template_field(q, node, this);

        rc = xmqSelect(doc, "/driver/library/use", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_use(q, node, this);

        rc = xmqSelect(doc, "/driver/fields/field", &s);
        sel.reset(s);
        if (rc != XMQ_OK) throw_driver_select_error(doc, s);
        while (xmqSelectionNext(s, &node)) add_field(doc, q, node, this);
        sel.reset();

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

void DriverDynamic::add_detect(XMQQuery *q, XMQNode *detect, DriverInfo *di)
{
    XMQStatus rc;
    const char *content_s = NULL;
    rc = xmqGetStringRel(q, ".", detect, &content_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    string mvt = content_s;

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
        return;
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
            return;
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
            return;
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
        return;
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
        return;
    }

    string mfct_flag = manufacturerFlag(mfct_code);
    debug("(driver) %s register detection from \"%s\" mvt=%s,%02lx,%02lx\n",
          di->name().str().c_str(),
          di->getDynamicFileName().c_str(),
          mfct_flag.c_str(),
          version,
          type);

    di->addMVT(mfct_code, version, type);
}

void DriverDynamic::add_compact_frame_format(XMQQuery *q, XMQNode *node, DriverInfo *di)
{
    XMQStatus rc;
    const char *difvif_s = NULL;
    rc = xmqGetStringRel(q, ".", node, &difvif_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());

    if (!difvif_s)
    {
        warning("(driver) error in %s, compact_frame_format requires difvif\n"
                "%s\n",
                di->getDynamicFileName().c_str(),
                line);
        return;
    }

    vector<uchar> difvif;
    hex2bin(difvif_s, &difvif);
    uint16_t sig = crc16_EN13757(difvif.data(), difvif.size());
    di->addCompactFrameFormat(sig, std::move(difvif));
}

void DriverDynamic::add_use(XMQQuery *q, XMQNode *field, DriverDynamic *dd)
{
    XMQStatus rc;
    const char *content_s = NULL;
    rc = xmqGetStringRel(q, ".", field, &content_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    string name = content_s;
    bool ok = dd->addOptionalLibraryFields(name);
    if (!ok)
    {
        warning("(driver) error in %s, unknown library field: %s \n",
                dd->fileName().c_str(),
                name.c_str());
    }
}

void DriverDynamic::add_template_field(XMQQuery *q, XMQNode *template_field, DriverDynamic *dd)
{
    XMQStatus rc;
    const char *name = NULL;
    rc = xmqGetStringRel(q, "name", template_field, &name);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!name)
    {
        warning("(driver) error in %s, a templates/template_field is missing its name\n",
                dd->fileName().c_str());
        return;
    }
    dd->templates_[name] = template_field;
}

void DriverDynamic::add_field(XMQDoc *doc, XMQQuery *q, XMQNode *field, DriverDynamic *dd)
{
    XMQStatus rc;
    // The field name must be supplied without a unit ie total (not total_m3) since units are managed by wmbusmeters.
    const char *name_s = NULL;
    rc = xmqGetStringRel(q, "name", field, &name_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    string name = check_field_name(name_s, dd);

    // The quantity ie Volume, gives the default unit (m3) for the field. The unit can be overriden with display_unit.
    const char *quantity_s = NULL;
    rc = xmqGetStringRel(q, "quantity", field, &quantity_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    Quantity quantity = check_field_quantity(quantity_s, dd);

    // The change is Sample, Net or Increasing. This setting provides extra knowledge about the field
    // which cannot be deduced from the difvif keys. We can guess though.
    const char *change_s = NULL;
    rc = xmqGetStringRel(q, "change", field, &change_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    Change change = check_field_change(quantity, change_s, dd);

    // Text and Hex fields are non-numeric string fields.
    // All other fields are numeric, ie they have a unit. This also includes date and datetime.
    bool is_numeric = !nonNumericQuantity(quantity);

    // For ixml parsing of mfct specific payloads, payloads that do not even bother with the 0x0f.
    const char *match_entire_payload_s = NULL;
    rc = xmqGetStringRel(q, "match_entire_payload", field, &match_entire_payload_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    bool match_entire_payload = check_boolean_property(match_entire_payload_s, "match_entire_payload", dd, false);

    if (is_numeric && match_entire_payload)
    {
        warning("(driver) error in %s, match_entire_payload can only be enabled for quantity=String.\n",
                dd->fileName().c_str());
        match_entire_payload = false;
    }

    // For ixml parsing using the full frame (including TPL header bytes like tpl_acc).
    const char *match_entire_frame_s = NULL;
    rc = xmqGetStringRel(q, "match_entire_frame", field, &match_entire_frame_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    bool match_entire_frame = check_field_match_entire_frame(match_entire_frame_s, dd);

    if (is_numeric && match_entire_frame)
    {
        warning("(driver) error in %s, match_entire_frame can only be enabled for quantity=String.\n",
                dd->fileName().c_str());
        match_entire_frame = false;
    }

    // The vif scaling is by default Auto but can be set to None for pesky fields.
    // Then the correct value can be calculated using a formula or with a force_scale.
    // Also setting override_vif_unit with change vif_scaling to None.
    const char *vif_scaling_s = NULL;
    rc = xmqGetStringRel(q, "vif_scaling", field, &vif_scaling_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    VifScaling vif_scaling = check_vif_scaling(vif_scaling_s, dd);

    // The dif signedness is by default Signed but can be overriden for pesky fields.
    const char *dif_signedness_s = NULL;
    rc = xmqGetStringRel(q, "dif_signedness", field, &dif_signedness_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    DifSignedness dif_signedness = check_dif_signedness(dif_signedness_s, dd);

    // The properties are by default empty but can be specified for specific fields.
    const char *attributes_s = NULL;
    rc = xmqGetStringRel(q, "attributes", field, &attributes_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    PrintProperties properties = check_print_properties(attributes_s, dd);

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

    const char *deprecated_by = NULL;
    rc = xmqGetStringRel(q, "deprecated_by", field, &deprecated_by);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());

    // Optional field action (e.g. ExtractAsTelegram).
    FieldAction field_action = FieldAction::None;
    const char *action_s = NULL;
    rc = xmqGetStringRel(q, "action", field, &action_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (action_s)
    {
        if (string(action_s) == "ExtractAsTelegram")
        {
            field_action = FieldAction::ExtractAsTelegram;
        }
        else
        {
            warning("(driver) error in %s, action cannot be %s\n"
                    "Allowed values are ExtractAsTelegram.\n",
                    dd->fileName().c_str(),
                    action_s);
            throw 1;
        }
    }

    // The info fields explains what the value is for. Ie. is storage 1 the previous day or month value etc.
    const char *info_s = NULL;
    rc = xmqGetStringRel(q, "info", field, &info_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    string info = check_field_info(info_s, dd);

    // Check if we override the readable string processing.
    const char *readable_string_s = NULL;
    rc = xmqGetStringRel(q, "readable_string", field, &readable_string_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    ReadableString rs = check_field_readable_string(readable_string_s, dd);

    // The ixml field can be used to decode mfct specific fields.
    const char *ixml_s = NULL;
    rc = xmqGetStringRel(q, "ixml", field, &ixml_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    string ixml = check_field_ixml(ixml_s, dd);

    // The calculate formula is optional.
    const char *calculate_s = NULL;
    rc = xmqGetStringRel(q, "calculate", field, &calculate_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    string calculate = check_calculate(calculate_s, dd);

    // The display unit is usually based on the quantity. But you can override it.
    const char *display_unit_s = NULL;
    rc = xmqGetStringRel(q, "display_unit", field, &display_unit_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    Unit display_unit = check_display_unit(display_unit_s, dd);

    // A field can force a scale factor. Defaults to 1.0 but you can override
    // with 1.123 or 1/32 or 0.33333 or 3.14/2.5
    const char *force_scale_s = NULL;
    rc = xmqGetStringRel(q, "force_scale", field, &force_scale_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    double force_scale = check_force_scale(force_scale_s, dd);

    // A field can force a unit to the found value. Normally the VIF is used to figure
    // out the unit, but if a meter uses a mfct specific unit we might need to override.
    const char *override_vif_unit_s = NULL;
    rc = xmqGetStringRel(q, "override_vif_unit", field, &override_vif_unit_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    Unit override_vif_unit = check_override_vif_unit(override_vif_unit_s, dd);

    if (override_vif_unit != Unit::Unknown)
    {
        vif_scaling = VifScaling::None;
    }

    // A field can declare a null value. When the extracted value equals this, it becomes null in output.
    const char *null_value_s = NULL;
    rc = xmqGetStringRel(q, "null_value", field, &null_value_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    double null_value = 0;
    bool has_null_value = false;
    if (null_value_s)
    {
        null_value = atof(null_value_s);
        has_null_value = true;
    }

    // A field can print more (or fewer) than the default 6 decimals, at most 15 significant digits.
    const char *decimals_s = NULL;
    rc = xmqGetStringRel(q, "decimals", field, &decimals_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    int decimals = check_decimals(decimals_s, dd);
    if (decimals_s && !is_numeric)
    {
        warning("(driver) error in %s, decimals can only be set for a numeric field, not for %s.\n",
                dd->fileName().c_str(), name.c_str());
        throw 1;
    }

    const char *transform_payload_s = NULL;
    rc = xmqGetStringRel(q, "transform_payload", field, &transform_payload_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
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
    const char *payload_offset_s = NULL;
    rc = xmqGetStringRel(q, "payload_offset", field, &payload_offset_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (payload_offset_s) payload_offset = atoi(payload_offset_s);
    }

    const char *payload_length_s = NULL;
    rc = xmqGetStringRel(q, "payload_length", field, &payload_length_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (payload_length_s) payload_length = atoi(payload_length_s);
    }

    const char *tpl_acc_offset_s = NULL;
    rc = xmqGetStringRel(q, "payload_tpl_acc_offset", field, &tpl_acc_offset_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (transform_payload_s == NULL || splitString(transform_payload_s, ',').size() == 1)
    {
        if (tpl_acc_offset_s) tpl_acc_offset = atoi(tpl_acc_offset_s);
    }

    // Now find all matchers.
    FieldMatcher match = FieldMatcher::build();
    dd->tmp_matcher_ = &match;
    XMQSelection *matches = NULL;
    rc = xmqSelectRel(doc, "match", field, &matches);
    SelectionOwner matches_owner(matches, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, matches);
    XMQNode *match_node = NULL;
    while (xmqSelectionNext(matches, &match_node)) add_match(doc, q, match_node, dd);
    size_t num_matches = xmqSelectionCount(matches);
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
    const char *template_name = NULL;
    rc = xmqGetStringRel(q, "template", field, &template_name);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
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

    XMQSelection *field_lookups = NULL;
    rc = xmqSelectRel(doc, "lookup", field, &field_lookups);
    SelectionOwner field_lookups_owner(field_lookups, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, field_lookups);

    // Without a template the selection is NULL, it has no nodes.
    XMQSelection *template_lookups = NULL;
    if (template_field_node)
    {
        rc = xmqSelectRel(doc, "lookup", template_field_node, &template_lookups);
    }
    SelectionOwner template_lookups_owner(template_lookups, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, template_lookups);

    size_t num_field_lookups = xmqSelectionCount(field_lookups);
    size_t num_template_lookups = xmqSelectionCount(template_lookups);
    size_t num_lookup_nodes = num_field_lookups > num_template_lookups ? num_field_lookups : num_template_lookups;

    for (size_t i = 0; i < num_lookup_nodes; ++i)
    {
        XMQNode *fl = xmqSelectionAt(field_lookups, i);
        XMQNode *tl = xmqSelectionAt(template_lookups, i);
        dd->tmp_template_lookup_ = tl;
        add_lookup(doc, q, fl ? fl : tl, dd);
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
            if (quantity == Quantity::Hex)
            {
                dd->lastAddedField()->setQuantity(Quantity::Hex);
            }
            if (field_action != FieldAction::None)
            {
                dd->lastAddedField()->setAction(field_action);
            }
        }
    }
    if (deprecated_by)
    {
        dd->lastAddedField()->markAsDeprecatedBy(deprecated_by);
    }
}

void DriverDynamic::add_match(XMQDoc *doc, XMQQuery *q, XMQNode *match, DriverDynamic *dd)
{
    XMQStatus rc;
    FieldMatcher *fm = dd->tmp_matcher_;

    const char *difvifkey_s = NULL;
    rc = xmqGetStringRel(q, "difvifkey", match, &difvifkey_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (checked_set_difvifkey(difvifkey_s, fm, dd)) return;

    const char *measurement_type_s = NULL;
    rc = xmqGetStringRel(q, "measurement_type", match, &measurement_type_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_measurement_type(measurement_type_s, fm, dd);

    const char *vif_range_s = NULL;
    rc = xmqGetStringRel(q, "vif_range", match, &vif_range_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_vif_range(vif_range_s, fm, dd);

    const char *index_nr_s = NULL;
    rc = xmqGetStringRel(q, "index_nr", match, &index_nr_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_indexnr(index_nr_s, fm, dd);
    const char *storage_nr_s = NULL;
    rc = xmqGetStringRel(q, "storage_nr", match, &storage_nr_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_storagenr_range(storage_nr_s, fm, dd);
    const char *tariff_nr_s = NULL;
    rc = xmqGetStringRel(q, "tariff_nr", match, &tariff_nr_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_tariffnr_range(tariff_nr_s, fm, dd);
    const char *subunit_nr_s = NULL;
    rc = xmqGetStringRel(q, "subunit_nr", match, &subunit_nr_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_set_subunitnr_range(subunit_nr_s, fm, dd);

    XMQSelection *s = NULL;
    XMQNode *node = NULL;

    rc = xmqSelectRel(doc, "add_combinable", match, &s);
    SelectionOwner combinables_owner(s, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, s);
    while (xmqSelectionNext(s, &node)) add_combinable(q, node, dd);

    rc = xmqSelectRel(doc, "add_combinable_raw", match, &s);
    SelectionOwner combinables_raw_owner(s, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, s);
    while (xmqSelectionNext(s, &node)) add_combinable_raw(q, node, dd);
}

void DriverDynamic::add_combinable(XMQQuery *q, XMQNode *match, DriverDynamic *dd)
{
    XMQStatus rc;
    FieldMatcher *fm = dd->tmp_matcher_;

    const char *content_s = NULL;
    rc = xmqGetStringRel(q, ".", match, &content_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_add_vif_combinable(content_s, fm, dd);
}

void DriverDynamic::add_combinable_raw(XMQQuery *q, XMQNode *match, DriverDynamic *dd)
{
    XMQStatus rc;
    FieldMatcher *fm = dd->tmp_matcher_;

    const char *content_s = NULL;
    rc = xmqGetStringRel(q, ".", match, &content_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    checked_add_vif_combinable_raw(content_s, fm, dd);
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
uint64_t checked_map_from(XMQQuery *q, XMQNode *map, DriverDynamic *dd)
{
    XMQStatus rc;
    const char *bit_s = NULL;
    rc = xmqGetStringRel(q, "bit", map, &bit_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (bit_s)
    {
        long v = check_long_property(bit_s, "bit", dd);
        return (uint64_t)1 << v;
    }
    const char *value_s = NULL;
    rc = xmqGetStringRel(q, "value", map, &value_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    return checked_value(value_s, dd);
}

void DriverDynamic::add_map(XMQQuery *q, XMQNode *map, DriverDynamic *dd)
{
    XMQStatus rc;
    const char *name_s = NULL;
    rc = xmqGetStringRel(q, "name", map, &name_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!name_s)
    {
        warning("(driver) error in %s, a map must have a flag name.\n",
                dd->driverInfo()->getDynamicFileName().c_str());
        return;
    }

    if (dd->driverInfo()->hasFlagsInDriver() &&
        dd->tmp_rule_->type == Translate::MapType::BitToString &&
        !dd->driverInfo()->hasFlag(name_s))
    {
        warning("(driver) error in %s, trying to use (%s) in a map but it is not declared in flags {...}.\n",
                dd->driverInfo()->getDynamicFileName().c_str(),
                name_s);
        return;
    }

    uint64_t value = checked_map_from(q, map, dd);
    const char *test_s = NULL;
    rc = xmqGetStringRel(q, "test", map, &test_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    TestBit test_type = checked_test_type(test_s, dd);

    dd->tmp_rule_->add(Translate::Map(value, name_s, test_type));
}

void DriverDynamic::add_inherited_map(XMQQuery *q, XMQNode *map, DriverDynamic *dd)
{
    XMQStatus rc;
    uint64_t value = checked_map_from(q, map, dd);

    for (Translate::Map &m : dd->tmp_rule_->map)
    {
        if (m.from == value)
        {
            // The field's own lookup already declares a map{} entry for this bit/value,
            // it wins over the template's.
            return;
        }
    }

    const char *name = NULL;
    rc = xmqGetStringRel(q, "name", map, &name);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    const char *test_s = NULL;
    rc = xmqGetStringRel(q, "test", map, &test_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    TestBit test_type = checked_test_type(test_s, dd);

    if (dd->driverInfo()->hasFlagsInDriver() &&
        dd->tmp_rule_->type == Translate::MapType::BitToString &&
        !dd->driverInfo()->hasFlag(name))
    {
        warning("(driver) error in %s, trying to use (%s) in a template map but it is not declared in flags {...}.\n",
                dd->driverInfo()->getDynamicFileName().c_str(),
                name);
        return;
    }

    dd->tmp_rule_->add(Translate::Map(value, name, test_type));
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
void DriverDynamic::add_lookup(XMQDoc *doc, XMQQuery *q, XMQNode *lookup, DriverDynamic *dd)
{
    XMQStatus rc;
    // If this lookup was paired with a template lookup (see add_field), any property
    // not declared on lookup itself is taken from the template instead. The template's
    // map{} entries are inherited and merged with the field's own (a field's own entry
    // for a given bit/value wins over the template's). NULL when there is no template
    // in play.
    XMQNode *fallback = dd->tmp_template_lookup_;

    const char *name = NULL;
    rc = xmqGetStringRel(q, "name", lookup, &name);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!name && fallback)
    {
        rc = xmqGetStringRel(q, "name", fallback, &name);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    }

    const char *map_type_s = NULL;
    rc = xmqGetStringRel(q, "map_type", lookup, &map_type_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!map_type_s && fallback)
    {
        rc = xmqGetStringRel(q, "map_type", fallback, &map_type_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    }
    Translate::MapType map_type = checked_map_type(map_type_s, dd);

    const char *mask_bits_s = NULL;
    rc = xmqGetStringRel(q, "mask_bits", lookup, &mask_bits_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!mask_bits_s && fallback)
    {
        rc = xmqGetStringRel(q, "mask_bits", fallback, &mask_bits_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    }
    uint64_t mask_bits = checked_mask_bits(mask_bits_s, dd);

    const char *pre_shift_right_s = NULL;
    rc = xmqGetStringRel(q, "pre_shift_right", lookup, &pre_shift_right_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!pre_shift_right_s && fallback)
    {
        rc = xmqGetStringRel(q, "pre_shift_right", fallback, &pre_shift_right_s);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    }

    const char *default_message = NULL;
    rc = xmqGetStringRel(q, "default_message", lookup, &default_message);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    if (!default_message && fallback)
    {
        rc = xmqGetStringRel(q, "default_message", fallback, &default_message);
        if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, dd->fileName());
    }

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

    XMQSelection *maps = NULL;
    rc = xmqSelectRel(doc, "map", lookup, &maps);
    SelectionOwner maps_owner(maps, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, maps);
    XMQNode *map = NULL;
    while (xmqSelectionNext(maps, &map)) add_map(q, map, dd);

    if (fallback)
    {
        // Inherit the template's map{} entries too, merging them with the field's own.
        // A field's own entry for a given bit/value wins over the template's.
        XMQSelection *inherited_maps = NULL;
        rc = xmqSelectRel(doc, "map", fallback, &inherited_maps);
        SelectionOwner inherited_maps_owner(inherited_maps, xmqFreeSelection);
        if (rc != XMQ_OK) throw_driver_select_error(doc, inherited_maps);
        while (xmqSelectionNext(inherited_maps, &map)) add_inherited_map(q, map, dd);
    }

    dd->tmp_lookup_->add(rule);
}

void DriverDynamic::add_mfct_tpl_status_map(XMQQuery *q, XMQNode *map, Translate::Rule *rule, DriverInfo *di)
{
    XMQStatus rc;
    const char *name = NULL;
    rc = xmqGetStringRel(q, "name", map, &name);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    const char *value_s = NULL;
    rc = xmqGetStringRel(q, "value", map, &value_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    const char *test_s = NULL;
    rc = xmqGetStringRel(q, "test", map, &test_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());

    if (!name || !value_s || !test_s) return;

    uint64_t value = strtoull(value_s, NULL, 0);
    TestBit test = (strcasecmp(test_s, "set") == 0) ? TestBit::Set : TestBit::NotSet;

    rule->add(Translate::Map(value, name, test));
}

void DriverDynamic::add_mfct_tpl_status(XMQDoc *doc, XMQQuery *q, XMQNode *node, DriverInfo *di)
{
    XMQStatus rc;
    const char *mask_bits_s = NULL;
    rc = xmqGetStringRel(q, "mask_bits", node, &mask_bits_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    const char *default_message = NULL;
    rc = xmqGetStringRel(q, "default_message", node, &default_message);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());

    uint64_t mask_bits = mask_bits_s ? strtoull(mask_bits_s, NULL, 0) : 0xff;
    if (!default_message) default_message = "OK";

    Translate::Rule rule("TPL_STS", Translate::MapType::BitToString);
    rule.set(MaskBits(mask_bits));
    rule.set(DefaultMessage(default_message));

    XMQSelection *maps = NULL;
    rc = xmqSelectRel(doc, "map", node, &maps);
    SelectionOwner maps_owner(maps, xmqFreeSelection);
    if (rc != XMQ_OK) throw_driver_select_error(doc, maps);
    XMQNode *map = NULL;
    while (xmqSelectionNext(maps, &map)) add_mfct_tpl_status_map(q, map, &rule, di);

    Translate::Lookup lookup;
    lookup.add(rule);
    di->mfctTPLStatusBits() = lookup;
}

void DriverDynamic::add_default_key(XMQQuery *q, XMQNode *node, DriverInfo *di)
{
    XMQStatus rc;
    const char *key_s = NULL;
    rc = xmqGetStringRel(q, ".", node, &key_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    if (!key_s) return;

    vector<uchar> key;
    if (!hex2bin(key_s, &key) || key.size() != 16)
    {
        warning("(driver) invalid default_key '%s' in %s (must be 32 hex chars)\n",
                key_s, di->getDynamicFileName().c_str());
        return;
    }
    di->addDefaultKey(key);
}

void DriverDynamic::add_flag(XMQQuery *q, XMQNode *node, DriverInfo *di)
{
    XMQStatus rc;
    di->markHasFlagsInDriver();

    const char *name_s = NULL;
    rc = xmqGetStringRel(q, "name", node, &name_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    if (!name_s)
    {
        warning("(driver) error in %s, a declared flag must have a name.\n",
                di->getDynamicFileName().c_str());
        return;
    }
    string name = name_s;
    const char *info_s = NULL; // Is optional.
    rc = xmqGetStringRel(q, "info", node, &info_s);
    if (rc != XMQ_OK && rc != XMQ_ERROR_NOT_FOUND) throw_driver_lookup_error(q, di->getDynamicFileName());
    if (!info_s) info_s = "";
    string info = info_s;

    if (di->hasFlag(name))
    {
        warning("(driver) error in %s, trying to declare flag %s twice.\n",
                di->getDynamicFileName().c_str(),
                name_s);
        return;
    }
    di->addFlag(name, info);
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
