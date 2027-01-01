/*
 Copyright (C) 2017-2026 Fredrik Öhrström (gpl-3.0-or-later)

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

#include"bus.h"
#include"config.h"
#include"drivers.h"
#include"driver_dynamic.h"
#include"manufacturer_specificities.h"
#include"meters.h"
#include"meters_common_implementation.h"
#include"units.h"
#include"utils/doc.h"
#include"wmbus.h"
#include"wmbus_utils.h"

#include"crypto/crc16.h"

#include"utils/download.h"
#include"utils/fs.h"

#include<assert.h>
#include<algorithm>
#include<cmath>
#include<limits>
#include<memory.h>
#include<numeric>
#include<stdexcept>
#include<time.h>

using namespace std;

map<string, DriverInfo> *registered_drivers_ = NULL;
vector<DriverInfo*> *registered_drivers_list_ = NULL;
map<string, string> removed_driver_explanation_;

void verifyDriverLookupCreated()
{
    if (registered_drivers_ == NULL)
    {
        registered_drivers_ = new map<string,DriverInfo>;
    }
    if (registered_drivers_list_ == NULL)
    {
        registered_drivers_list_ = new vector<DriverInfo*>;
    }
}

// This function should return NULL if the name is not found.
DriverInfo *lookupDriver(string name)
{
    verifyDriverLookupCreated();

    // Check if we have a compiled/loaded driver available.
    if (registered_drivers_->count(name) == 1)
    {
        return &(*registered_drivers_)[name];
    }

    // No, ok lets look for driver aliases.
    for (DriverInfo *di : *registered_drivers_list_)
    {
        for (DriverName &dn : di->nameAliases())
        {
            if (dn.str() == name)
            {
                return di;
            }
        }
    }

    return NULL;
}

vector<DriverInfo*> &allDrivers()
{
    verifyDriverLookupCreated();
    return *registered_drivers_list_;
}

void removeDriver(const string &name, string explanation)
{
    for (auto i = registered_drivers_list_->begin(); i != registered_drivers_list_->end(); i++)
    {
        if ((*i)->name().str() == name)
        {
            registered_drivers_list_->erase(i);
            break;
        }
    }

    registered_drivers_->erase(name);
    removeBuiltinDriver(name);
    removed_driver_explanation_[name] = explanation;
    assert(registered_drivers_->count(name) == 0);
}

string removedDriverExplanation(const string& name)
{
    if (removed_driver_explanation_.count(name) > 0)
    {
        return removed_driver_explanation_[name];
    }
    return "";
}

void addRegisteredDriver(DriverInfo di)
{
    verifyDriverLookupCreated();
    if (registered_drivers_->count(di.name().str()) != 0)
    {
        errorAndExit(EXIT_DRIVER_ERROR, "Two drivers trying to register the name \"%s\"\n", di.name().str().c_str());
    }

    (*registered_drivers_)[di.name().str()] = di;
    // The list elements points into the map.
    (*registered_drivers_list_).push_back(lookupDriver(di.name().str()));
}

bool DriverInfo::detect(uint16_t mfct, uchar version, uchar type)
{
    return detectRank(mfct, version, type) >= 0;
}

int DriverInfo::detectRank(uint16_t mfct, uchar version, uchar type)
{
    int best = -1;
    for (auto &dd : mvts_)
    {
        if (dd.mfct == 0 && dd.type == 0 && dd.version == 0) continue; // Ignore drivers with no detection.
        // Some weird meters (aptor08 and itronheat) send a mfct where the first character is lower case,
        // which results in mfct which are bigger than 32767, therefore restrict mfct to correct range
        // and the normal check will work.
        if ((dd.mfct & 0x7fff) != (mfct & 0x7fff)) continue;
        int rank = 0;
        if (dd.version != version)
        {
            if (dd.version != 0xff) continue;
            rank++;
        }
        if (dd.type != type)
        {
            if (dd.type != 0xff) continue;
            rank++;
        }
        if (best == -1 || rank < best) best = rank;
    }
    return best;
}

bool DriverInfo::hasMVT(uint16_t mfct, uchar version, uchar type)
{
    for (auto &dd : mvts_)
    {
        if ((dd.mfct & 0x7fff) == (mfct & 0x7fff) && dd.version == version && dd.type == type) return true;
    }
    return false;
}

void DriverInfo::setAliases(string a)
{
    if (a == "") return;

    auto as = splitString(a, ',');
    for (string& s : as)
    {
        addNameAlias(s);
    }
}

bool DriverInfo::isValidMedia(uchar type)
{
    for (auto &dd : mvts_)
    {
        if (dd.type == 0xff || dd.type == type) return true;
    }
    return false;
}

DriverInfo::~DriverInfo()
{
}

bool DriverInfo::isCloseEnoughMedia(uchar type)
{
    for (auto &dd : mvts_)
    {
        if (dd.type == 0xff || isCloseEnough(dd.type, type)) return true;
    }
    return false;
}

bool staticRegisterDriver(function<void(DriverInfo&)> setup)
{
    DriverInfo di;
    setup(di);

    // Check that the driver name has not been registered before!
    assert(lookupDriver(di.name().str()) == NULL);

    // Check that no other driver also triggers on the same detection values.
    for (auto &d : di.mvts())
    {
        for (DriverInfo *p : allDrivers())
        {
            bool foo = p->detect(d.mfct, d.version, d.type);
            if (foo)
            {
                errorAndExit(EXIT_DRIVER_ERROR, "Internal error: driver %s tried to register the same auto detect combo as driver %s alread has taken!\n",
                      di.name().str().c_str(), p->name().str().c_str());
            }
        }
    }

    // Everything looks, good install this driver.
    addRegisteredDriver(di);

    // This code is invoked from the static initializers of DriverInfos when starting
    // wmbusmeters. Thus we do not yet know if the user has supplied --debug or similar setting.
    // To debug this you have to uncomment the printf below.
    // fprintf(stderr, "(STATIC) added driver: %s\n", di.name().str().c_str());
    return true;
}

string loadDriver(const string &file, const char *content)
{
    bool loading_builtin = false;
    if (file != "")
    {
        debug("(driver) loading %s\n", file.c_str());
    }
    else
    {
        debug("(driver) loading builtin\n");
        loading_builtin = true;
    }

    DriverInfo di;
    // Populate the di struct with the loaded driver content.
    bool ok = DriverDynamic::load(&di, file, content);
    if (!ok)
    {
        errorAndExit(EXIT_DRIVER_ERROR, "Failed to load driver from file: %s\n", file.c_str());
    }

    for (auto &mvt : di.mvts())
    {
        for (auto &[sig, difvif] : di.compactFrameFormats())
        {
            registerCompactFormatForMVT(mvt, sig, difvif);
        }
    }

    // Check if the driver name has been registered before....
    DriverInfo *existing = lookupDriver(di.name().str());
    if (existing != NULL)
    {
        if (existing->getDynamicFileName() == file)
        {
            // The driver has already been loaded, typically during analyze.
            return di.name().str();
        }
        else if (existing->getDynamicFileName() == "builtin")
        {
            // We found a builtin xmq driver
            string exp = tostrprintf("new driver %s (%s) triggered a removal of the builtin driver with the same name.",
                                     di.name().str().c_str(),
                                     di.getDynamicFileName().c_str());
            debug("(driver) %s\n", exp.c_str());
            removeDriver(di.name().str(), exp);
        }
        else if (existing->getDynamicFileName() == "")
        {
            // We found a builtin c++ driver
            string exp = tostrprintf("new driver %s (%s) triggered a removal of the c++ driver with the same name.",
                                     di.name().str().c_str(),
                                     di.getDynamicFileName().c_str());
            debug("(driver) %s\n", exp.c_str());
            removeDriver(di.name().str(), exp);
        }
        else
        {
            // Ok, two xmq drivers in /etc/wmbusmeters.drivers.d that declare the same driver name are NOT ok.
            errorAndExit(EXIT_DRIVER_ERROR, "Conflicting driver names are not permitted. Plese change the driver name in file %s "
                  "to something that is different from %s since the existing driver file %s has already taken the name!\n",
                  file.c_str(), di.name().str().c_str(),
                  existing->getDynamicFileName().c_str());
        }
    }
    else if (!loading_builtin && hasBuiltinDriver(di.name().str()))
    {
        // We found a builtin xmq driver that is not yet loaded. Remove it, including its mvts,
        // otherwise auto detection would still find its mvts and use the new driver for them.
        string exp = tostrprintf("new driver %s (%s) triggered a removal of the (not yet loaded) builtin driver with the same name.",
                                 di.name().str().c_str(),
                                 di.getDynamicFileName().c_str());
        debug("(driver) %s\n", exp.c_str());
        removeDriver(di.name().str(), exp);
    }

    // For new drivers in xmq format from /etc/wmbusmeters.drivers.d check that no builtin mvt has been registered with the same mvt.
    if (!loading_builtin)
    {
        for (auto &d : di.mvts())
        {
            string mfct = manufacturerFlag(d.mfct);
            const char *old_name = findBuiltinDriverWithMVT(d.mfct, d.version, d.type);
            if (old_name != NULL)
            {
                string exp = tostrprintf("new driver %s (%s) triggered a removal of the (not yet loaded) builtin driver %s because of the same mvt=%s,%02x,%02x",
                      di.name().str().c_str(),
                      di.getDynamicFileName().c_str(),
                      old_name,
                      mfct.c_str(),
                      d.version,
                      d.type);
                debug("(driver) %s\n", exp.c_str());
                removeDriver(old_name, exp);
            }
        }
    }

    // Check that no other driver also triggers on the same detection values.
    // If there is another builtin or c++ driver which would trigger on the same mvt, then remove that driver entirely!
    // If another dynamically loaded driver has already taken the mvt, then the new driver does not get that mvt.
    vector<MVT> registered_mvts;
    for (auto &d : di.mvts())
    {
        // For each mvt triplet in the new driver.
        bool taken = false;
        for (DriverInfo *old : allDrivers())
        {
            // Only an identical mvt conflicts, an exact mvt and an overlapping wildcard mvt
            // can both be registered, auto detection prefers the exact one.
            bool detect = old->hasMVT(d.mfct, d.version, d.type);
            if (detect)
            {
                // Oups, the old driver as the same mvt as the new.
                string mfct = manufacturerFlag(d.mfct);
                if (old->getDynamicFileName() == "builtin")
                {
                    string exp = tostrprintf("new driver %s (%s) triggered a removal of the builtin driver %s because of the same mvt=%s,%02x,%02x",
                                             di.name().str().c_str(),
                                             di.getDynamicFileName().c_str(),
                                             old->name().str().c_str(),
                                             mfct.c_str(),
                                             d.version,
                                             d.type);
                    debug("(driver) %s\n", exp.c_str());
                    removeDriver(old->name().str(),exp);
                }
                else if (old->getDynamicFileName() == "")
                {
                    string exp = tostrprintf("new driver %s (%s) triggered a removal of the c++ driver %s because of the same mvt=%s,%02x,%02x",
                                             di.name().str().c_str(),
                                             di.getDynamicFileName().c_str(),
                                             old->name().str().c_str(),
                                             mfct.c_str(),
                                             d.version,
                                             d.type);
                    debug("(driver) %s\n", exp.c_str());
                    removeDriver(old->name().str(), exp);
                }
                else
                {
                    // It is not ok to override a previously dynamically loaded driver though!
                    warning("(driver) driver %s (%s) fails to register mvt=%s,%02x,%02x for auto detect "
                            "since driver %s (%s) has already taken it.\n",
                            di.name().str().c_str(),
                            di.getDynamicFileName().c_str(),
                            mfct.c_str(),
                            d.version,
                            d.type,
                            old->name().str().c_str(),
                            old->getDynamicFileName().c_str());
                    taken = true;
                    break;
                }
            }
        }
        if (!taken) registered_mvts.push_back(d);
    }
    di.mvts() = registered_mvts;

    // Everything looks, good install this driver.
    addRegisteredDriver(di);

    return di.name().str();
}

bool lookupDriverInfo(const string& driver_name, DriverInfo *out_di)
{
    // Lookup an already loaded driver, it might be compiled in as well.
    DriverInfo *di = lookupDriver(driver_name);
    if (di)
    {
        if (out_di) *out_di = *di;
        return true;
    }

    // Lookup a dynamic text driver that can be loaded from memory.
    if (loadBuiltinDriver(driver_name))
    {
        // It is loaded, lets fetch the DriverInfo.
        di = lookupDriver(driver_name);
        if (di)
        {
            if (out_di) *out_di = *di;
            return true;
        }
    }

    string file_name = driver_name;

    // The driver name could be prefixed with @ (eg @iperl)
    // try to download the driver from https://wmbusmeters.org/drivers/iperl.xmq.
    if (file_name.length() > 1 && file_name[0] == '@')
    {
        // Drop the @.
        file_name = file_name.substr(1);
        char local_file[256];
        snprintf(local_file, 256, "%s/%s.xmq", downloadDir(), file_name.c_str());

        int rc = download(".xmq", file_name.c_str(), local_file);
        // 200 is good, 304 is good since the file is already downloaded.
        if (rc != 200 && rc != 304)
        {
            if (rc != -1) verbose("(download) driver not found (%d)\n", rc);
            // Nope, give up.
            return false;
        }
        if (rc == 200)
        {
            verbose("(driver) %s downloaded and cached.\n", driver_name.c_str());
        }
        if (rc == 304)
        {
            verbose("(driver) %s was up to date.\n", driver_name.c_str());
        }
        if (rc == -1304)
        {
            verbose("(driver) %s was up to date.\n", driver_name.c_str());
        }
        file_name = local_file;
    }

    // Is this a dynamic text driver file?
    if (!endsWith(file_name, ".xmq") || !checkFileExists(file_name.c_str()))
    {
        // Nope, give up.
        return false;
    }

    // Load the driver from the file.
    string new_name = loadDriver(file_name, NULL);

    // Check again if it was registered.
    di = lookupDriver(new_name);
    if (di)
    {
        if (out_di) *out_di = *di;
        return true;
    }

    return false;
}

MeterCommonImplementation::MeterCommonImplementation(MeterInfo &mi,
                                                     DriverInfo &di) :
    type_(di.type()),
    driver_name_(di.name()),
    driver_info_(&di),
    bus_(mi.bus),
    name_(mi.name),
    mfct_tpl_status_bits_(di.mfctTPLStatusBits()),
    has_process_content_(di.hasProcessContent()),
    poll_response_("poll_response")
{
    address_expressions_ = mi.address_expressions;
    identity_mode_ = mi.identity_mode;
    link_modes_ = mi.link_modes;
    poll_interval_= mi.poll_interval;
    if (!mi.poll_on_start)
    {
        // Do not poll directly after startup, wait a full poll interval for the first poll.
        datetime_of_poll_ = time(NULL);
    }

    if (mi.key.length() > 0)
    {
        hex2bin(mi.key, &meter_keys_.confidentiality_key);
    }
    if (!meter_keys_.hasConfidentialityKey())
    {
        meter_keys_.default_keys = di.defaultKeys();
    }
    for (auto s : mi.shells)
    {
        addShellMeterUpdated(s);
    }
    for (auto s : mi.new_meter_shells)
    {
        addShellMeterAdded(s);
    }
    for (auto j : mi.extra_constant_fields)
    {
        addExtraConstantField(j);
    }

    link_modes_.unionLinkModeSet(di.linkModes());
    force_mfct_index_ = di.forceMfctIndex();
}

void MeterCommonImplementation::addShellMeterAdded(string cmdline)
{
    shell_cmdlines_added_.push_back(cmdline);
}

void MeterCommonImplementation::addShellMeterUpdated(string cmdline)
{
    shell_cmdlines_updated_.push_back(cmdline);
}

void MeterCommonImplementation::addExtraConstantField(string ecf)
{
    extra_constant_fields_.push_back(ecf);
}

void MeterCommonImplementation::addExtraCalculatedField(string ecf)
{
    verbose("(meter) Adding calculated field: %s\n", ecf.c_str());

    vector<string> parts = splitString(ecf, '=');

    if (parts.size() != 2)
    {
        warning("Invalid formula for calculated field. %s\n", ecf.c_str());
        return;
    }

    string vname;
    Unit unit;

    bool ok = extractUnit(parts[0], &vname, &unit);
    if (!ok)
    {
        warning("Could not extract a valid unit from calculated field name %s\n", parts[0].c_str());
        return;
    }

    Quantity quantity = toQuantity(unit);

    FieldInfo *existing = findFieldInfo(vname, quantity);
    if (existing != NULL)
    {
        if (!canConvert(unit, existing->displayUnit()))
        {
            warning("Warning! Cannot add the calculated field: %s since it would conflict with the already declared field %s for quantity %s.\n",
                    parts[0].c_str(), vname.c_str(), toString(quantity));
            return;
        }
    }

    addNumericFieldWithCalculator(
        vname,
        "Calculated: "+ecf,
        DEFAULT_PRINT_PROPERTIES,
        quantity,
        parts[1],
        unit
        );
}

vector<string> &MeterCommonImplementation::shellCmdlinesMeterAdded()
{
    return shell_cmdlines_added_;
}

vector<string> &MeterCommonImplementation::shellCmdlinesMeterUpdated()
{
    return shell_cmdlines_updated_;
}

vector<string> &MeterCommonImplementation::meterExtraConstantFields()
{
    return extra_constant_fields_;
}

DriverName MeterCommonImplementation::driverName()
{
    return driver_name_;
}

DriverInfo *MeterCommonImplementation::driverInfo()
{
    return driver_info_;
}

void MeterCommonImplementation::setMeterType(MeterType mt)
{
    type_ = mt;
}

void MeterCommonImplementation::addLinkMode(LinkMode lm)
{
    link_modes_.addLinkMode(lm);
}

void MeterCommonImplementation::setMfctTPLStatusBits(Translate::Lookup &lookup)
{
    mfct_tpl_status_bits_ = lookup;
}

void MeterCommonImplementation::markLastFieldAsLibrary()
{
    field_infos_.back().markAsLibrary();
    num_driver_fields_--;
}


FieldInfo *MeterCommonImplementation::lastAddedField()
{
    return &field_infos_.back();
}

void MeterCommonImplementation::addNumericFieldWithExtractor(string vname,
                                                             string help,
                                                             PrintProperties print_properties,
                                                             Quantity vquantity,
                                                             VifScaling vif_scaling,
                                                             DifSignedness dif_signedness,
                                                             FieldMatcher matcher,
                                                             Unit display_unit,
                                                             double scale,
                                                             Unit override_vif_unit)
{
    size_t index = num_driver_fields_++;
    field_infos_.emplace_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  display_unit == Unit::Unknown ? defaultUnitForQuantity(vquantity) : display_unit,
                  override_vif_unit,
                  vif_scaling,
                  dif_signedness,
                  scale,
                  matcher,
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  NoLookup, /* Lookup table */
                  NULL, /* Formula */
                  this /* Meter */
            ));
}

void MeterCommonImplementation::addNumericFieldWithCalculator(string vname,
                                                              string help,
                                                              PrintProperties print_properties,
                                                              Quantity vquantity,
                                                              string formula,
                                                              Unit display_unit)
{
    Formula *f = newFormula();
    bool ok = f->parse(this, formula);
    if (!ok)
    {
        string err = f->errors();
        warning("Warning! Ignoring calculated field %s because parse failed:\n%s",
                vname.c_str(),
                err.c_str());
        delete f;
        return;
    }
    assert(ok);

    size_t index = num_driver_fields_++;
    field_infos_.push_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  display_unit == Unit::Unknown ? defaultUnitForQuantity(vquantity) : display_unit,
                  Unit::Unknown,
                  VifScaling::Auto,
                  DifSignedness::Signed,
                  1.0,
                  FieldMatcher::noMatcher(),
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  NoLookup, /* Lookup table */
                  f, /* Formula */
                  this /* Meter */
            ));
}

void MeterCommonImplementation::addNumericFieldWithCalculatorAndMatcher(string vname,
                                                                        string help,
                                                                        PrintProperties print_properties,
                                                                        Quantity vquantity,
                                                                        string formula,
                                                                        FieldMatcher matcher,
                                                                        Unit display_unit)
{
    Formula *f = newFormula();
    bool ok = f->parse(this, formula);
    if (!ok)
    {
        string err = f->errors();
        warning("Warning! Ignoring calculated field %s because parse failed:\n%s",
                vname.c_str(),
                err.c_str());
        delete f;
        return;
    }
    assert(ok);

    size_t index = num_driver_fields_++;
    field_infos_.push_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  display_unit == Unit::Unknown ? defaultUnitForQuantity(vquantity) : display_unit,
                  Unit::Unknown, // No force unit.
                  VifScaling::Auto,
                  DifSignedness::Signed,
                  1.0,
                  matcher,
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  NoLookup, /* Lookup table */
                  f, /* Formula */
                  this /* Meter */
            ));
}


void MeterCommonImplementation::addNumericField(
    string vname,
    Quantity vquantity,
    PrintProperties print_properties,
    string help,
    Unit display_unit)
{
    size_t index = num_driver_fields_++;
    field_infos_.emplace_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  display_unit == Unit::Unknown ? defaultUnitForQuantity(vquantity) : display_unit,
                  Unit::Unknown, // No forced unit
                  VifScaling::None,
                  DifSignedness::Signed,
                  1.0,
                  FieldMatcher::noMatcher(),
                  help,
                  print_properties,
                  NULL, // getValueFunc,
                  NULL,
                  NULL, // setValueFunc
                  NULL,
                  NoLookup, /* Lookup table */
                  NULL, /* Formula */
                  this /* Meter */
            ));
}

void MeterCommonImplementation::addStringFieldWithExtractor(string vname,
                                                            string help,
                                                            PrintProperties print_properties,
                                                            FieldMatcher matcher,
                                                            string ixml,
                                                            bool match_entire_payload,
                                                            Quantity vquantity)
{
    size_t index = num_driver_fields_++;
    field_infos_.emplace_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  defaultUnitForQuantity(vquantity),
                  Unit::Unknown, // Do not override VIF unit.
                  VifScaling::None,
                  DifSignedness::Signed,
                  1.0,
                  matcher,
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  NoLookup, /* Lookup table */
                  NULL, /* Formula */
                  this /* Meter */
            ));
    if (ixml != "")
    {
        field_infos_.back().useIXML(ixml);
    }
    if (match_entire_payload)
    {
        field_infos_.back().matchEntirePayload(true);
    }
}

void MeterCommonImplementation::addStringFieldWithExtractorAndLookup(string vname,
                                                                     string help,
                                                                     PrintProperties print_properties,
                                                                     FieldMatcher matcher,
                                                                     Translate::Lookup lookup,
                                                                     Quantity vquantity)
{
    size_t index = num_driver_fields_++;
    field_infos_.emplace_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  defaultUnitForQuantity(vquantity),
                  Unit::Unknown, // No forced unit.
                  VifScaling::None,
                  DifSignedness::Signed,
                  1.0,
                  matcher,
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  lookup,
                  NULL, /* Formula */
                  this /* Meter */
            ));
}

void MeterCommonImplementation::addStringField(string vname,
                                               string help,
                                               PrintProperties print_properties,
                                               Quantity vquantity)
{
    size_t index = num_driver_fields_++;
    field_infos_.emplace_back(
        FieldInfo(index,
                  vname,
                  vquantity,
                  defaultUnitForQuantity(vquantity),
                  Unit::Unknown, // No forced unit.
                  VifScaling::None,
                  DifSignedness::Signed,
                  1.0,
                  FieldMatcher(),
                  help,
                  print_properties,
                  NULL,
                  NULL,
                  NULL,
                  NULL,
                  NoLookup, /* Lookup table */
                  NULL, /* Formula */
                  this /* Meter */
            ));
}

bool send_primary_poll(Meter *m, BusDevice *bus_device, AddressExpression *ae, bool next_telegram, uchar fcb)
{
    const char *again;

    again = "";
    if (next_telegram) again = "again ";

    int idnum = atoi(ae->id.c_str()+1);

    if (idnum < 0 || idnum > 250)
    {
        warning("(meter) not polling from bad id \"%s\"\n", ae->id.c_str());
        return false;
    }

    vector<uchar> buf;
    buf.resize(5);
    buf[0] = 0x10; // Start
    if (fcb == 0) buf[1] = 0x5b; // REQ_UD2 fcb==0
    else          buf[1] = 0x7b; // REQ_UD2 fcb==1
    buf[2] = idnum & 0xff;
    uchar cs = 0;
    for (int i=1; i<3; ++i) cs += buf[i];
    buf[3] = cs; // checksum
    buf[4] = 0x16; // Stop

    verbose("(meter) polling %s%s %s (primary) with req ud2 fcb=%u on bus %s\n",
            again,
            m->name().c_str(),
            ae->id.c_str(),
            fcb,
            bus_device->busAlias().c_str());
    bus_device->serial()->send(buf);

    return true;
}

bool send_secondary_poll(Meter *m, BusDevice *bus_device, AddressExpression *ae, bool next_telegram, uchar fcb)
{
    // A full secondary address 12345678 was specified.
    const char *again;

    again = "";
    if (next_telegram) again = "again ";

    if (!next_telegram)
    {
        // Only send the setup secondary address for the first UD_REQ2.
        vector<uchar> idhex;
        bool ok = hex2bin(ae->id, &idhex);

        if (!ok || idhex.size() != 4)
        {
            warning("(meter) not polling from bad id \"%s\"\n", ae->id.c_str());
            return false;
        }

        vector<uchar> buf;
        buf.resize(17);
        buf[0] = 0x68;
        buf[1] = 0x0b;
        buf[2] = 0x0b;
        buf[3] = 0x68;
        buf[4] = 0x73; // SND_UD
        buf[5] = 0xfd; // address 253
        buf[6] = 0x52; // ci 52
        // Assuming we send id 12345678
        buf[7] = idhex[3]; // id 78
        buf[8] = idhex[2]; // id 56
        buf[9] = idhex[1]; // id 34
        buf[10] = idhex[0]; // id 12
        buf[11] = ae->mfct & 0xff; // mfct
        buf[12] = (ae->mfct >> 8) & 0xff; // use 0xff as a wildcard
        buf[13] = ae->version; // version/generation
        buf[14] = ae->type; // type/media/device

        uchar cs = 0;
        for (int i=4; i<15; ++i) cs += buf[i];
        buf[15] = cs; // checksum
        buf[16] = 0x16; // Stop

        debug("(meter) secondary addressing bus %s to address %s\n",
              bus_device->busAlias().c_str(),
              ae->id.c_str());
        bus_device->serial()->send(buf);

        usleep(1000*500);
    }

    vector<uchar> buf;
    buf.resize(5);
    buf[0] = 0x10; // Start
    if (fcb == 0) buf[1] = 0x5b; // REQ_UD2 fcb==0
    else          buf[1] = 0x7b; // REQ_UD2 fcb==1
    buf[2] = 0xfd; // Address 253 previously primed with the secondary address.
    uchar cs = 0;
    for (int i=1; i<3; ++i) cs += buf[i];
    buf[3] = cs; // checksum
    buf[4] = 0x16; // Stop

    verbose("(meter) polling %s%s %s (secondary) with req ud2 fcb=%u bus %s\n",
            again,
            m->name().c_str(),
            ae->id.c_str(),
            fcb,
            bus_device->busAlias().c_str());
    bus_device->serial()->send(buf);

    return true;
}

void MeterCommonImplementation::poll(shared_ptr<BusManager> bus_manager)
{
    if (!usesPolling()) return;

    // An valid poll interval must have been set!
    if (pollInterval() <= 0) return;

    time_t now = time(NULL);
    time_t next_poll_time = datetime_of_poll_+pollInterval();
    if (now < next_poll_time)
    {
        // Not yet time to poll this meter.
        return;
    }

    BusDevice *bus_device = bus_manager->findBus(bus());

    if (!bus_device)
    {
        string aesc = AddressExpression::concat(addressExpressions());
        warning("(meter) warning! no bus specified for meter %s %s\n", name().c_str(), aesc.c_str());
        return;
    }

    if (addressExpressions().size() == 0)
    {
        warning("(meter) not polling from \"%s\" since no valid id\n", name().c_str());
        return;
    }

    AddressExpression &ae = addressExpressions().back();
    if (ae.has_wildcard)
    {
        warning("(meter) not polling from id \"%s\" since poll id must not have a wildcard\n", ae.id.c_str());
        return;
    }

    // Reading the mbus spec:
    // https://m-bus.com/documentation-wired/05-data-link-layer
    // https://m-bus.com/documentation-wired/07-network-layer
    // A valid secondary selection command will force the fcb bit in the meter to 0.
    // The next fcb bit should therefore be 1 to make sure we send a fresh telegram.
    uchar fcb = 1;
    bool next_telegram = false;
    int num_repolls = 0;
    for (;;)
    {
        // Expect the response before sending, so that a fast response is not lost.
        poll_response_.expect();
        if (ae.mbus_primary)
        {
            bool ok = send_primary_poll(this, bus_device, &ae, next_telegram, fcb);
            if (!ok) return;
        }
        else
        {
            bool ok = send_secondary_poll(this, bus_device, &ae, next_telegram, fcb);
            if (!ok) return;
        }

        int more_records_follow = 0;
        bool ok = poll_response_.wait(5000, &more_records_follow);
        if (!ok)
        {
            warning("(meter) %s %s did not send a response!\n", name().c_str(), ae.id.c_str());
            break;
        }
        if (!more_records_follow) break;
        next_telegram = true;
        // Toggle fcb
        if (fcb == 0) fcb = 1;
        else          fcb = 0;
        num_repolls++;
        debug("(meter) found 0x1f record, polling again (%d) with fcb=%u for more data\n",
              num_repolls,
              fcb);

        if (num_repolls > 10)
        {
            warning("(meter) repolling more than 10 times and no 0x0f found yet! Giving up!\n");
            break;
        }
        // Sleep 50ms before polling for the next telegram.
        usleep(1000*50);
    }
}

vector<AddressExpression>& MeterCommonImplementation::addressExpressions()
{
    return address_expressions_;
}

IdentityMode MeterCommonImplementation::identityMode()
{
    return identity_mode_;
}

vector<FieldInfo> &MeterCommonImplementation::fieldInfos()
{
    return field_infos_;
}

vector<string> &MeterCommonImplementation::extraConstantFields()
{
    return extra_constant_fields_;
}

string MeterCommonImplementation::name()
{
    return name_;
}

void MeterCommonImplementation::onUpdate(function<void(Telegram*,Meter*)> cb)
{
    on_update_.push_back(cb);
}

int MeterCommonImplementation::numUpdates()
{
    return num_updates_;
}

string MeterCommonImplementation::datetimeOfUpdateHumanReadable()
{
    char datetime[40];
    memset(datetime, 0, sizeof(datetime));
    strftime(datetime, 20, "%Y-%m-%d %H:%M:%S", localtime(&datetime_of_update_));
    return string(datetime);
}

string MeterCommonImplementation::datetimeOfUpdateRobot()
{
    char datetime[40];
    memset(datetime, 0, sizeof(datetime));
    // This is the date time in the Greenwich timezone (Zulu time), dont get surprised!
    time_t d = datetime_of_update_;
    struct tm ts;
    gmtime_r(&d, &ts);
    strftime(datetime, sizeof(datetime), "%FT%TZ", &ts);
    return string(datetime);
}

string MeterCommonImplementation::unixTimestampOfUpdate()
{
    char ut[40];
    memset(ut, 0, sizeof(ut));
    snprintf(ut, sizeof(ut)-1, "%lld", (long long)datetime_of_update_);
    return string(ut);
}

time_t MeterCommonImplementation::timestampLastUpdate()
{
    return datetime_of_update_;
}

void MeterCommonImplementation::setPollInterval(time_t interval)
{
    poll_interval_ = interval;
    if (usesPolling() && poll_interval_ == 0)
    {
        string aesc = AddressExpression::concat(addressExpressions());
        warning("(meter) %s %s needs polling but has no pollinterval set!\n",
                name().c_str(),
                aesc.c_str());
    }
}

time_t MeterCommonImplementation::pollInterval()
{
    return poll_interval_;
}

bool MeterCommonImplementation::usesPolling()
{
    return link_modes_.has(LinkMode::MBUS) ||
        link_modes_.has(LinkMode::C2) ||
        link_modes_.has(LinkMode::T2) ||
        link_modes_.has(LinkMode::S2);
}

bool driverNeedsPolling(DriverName& dn)
{
    DriverInfo *di = lookupDriver(dn.str());

    if (di == NULL) return false;

    // Return true for MBUS,S2,C2,T2 meters. Currently only mbus is implemented.
    return di->linkModes().has(LinkMode::MBUS) ||
        di->linkModes().has(LinkMode::C2) ||
        di->linkModes().has(LinkMode::T2) ||
        di->linkModes().has(LinkMode::S2);
}

const char *toString(MeterType type)
{
#define X(tname,desc) if (type == MeterType::tname) return #tname;
LIST_OF_METER_TYPES
#undef X
    return "unknown";
}

MeterType toMeterType(string type)
{
#define X(tname,desc) if (type == #tname) return MeterType::tname;
LIST_OF_METER_TYPES
#undef X
    return MeterType::UnknownMeter;
}

const char *defaultMeterTypeText(MeterType type)
{
#define X(tname,desc) if (type == MeterType::tname) return desc;
LIST_OF_METER_TYPES
#undef X
    return "";
}

const char *toString(ReadableString rs)
{
    if (rs == ReadableString::Unknown) return "Unknown";
    if (rs == ReadableString::Normal) return "Normal";
    if (rs == ReadableString::Reversed) return "Reversedl";

    return "unknown";
}

ReadableString toReadableString(string rs)
{
    if (rs == "Normal") return ReadableString::Normal;
    if (rs == "Reversed") return ReadableString::Reversed;
    return ReadableString::Unknown;
}

string toString(DriverInfo &di)
{
    return di.name().str();
}

bool MeterCommonImplementation::isTelegramForMeter(Telegram *t, Meter *meter, MeterInfo *mi)
{
    string name;
    vector<AddressExpression> address_expressions;
    string driver_name;

    assert((meter && !mi) ||
           (!meter && mi));

    if (meter)
    {
        name = meter->name();
        address_expressions = meter->addressExpressions();
        driver_name = meter->driverName().str();
    }
    else
    {
        name = mi->name;
        address_expressions = mi->address_expressions;
        driver_name = mi->driver_name.str();
    }

    debug(
        "(meter) %s: for me? %s in %s\n",
        name.c_str(),
        // Telegram addresses
        Address::concat(t->addresses).c_str(),
        // Meter/MeterInfo address expressions
        AddressExpression::concat(address_expressions).c_str()
    );

    bool used_wildcard = false;
    bool match = doesTelegramMatchExpressions(t->addresses,
                                              address_expressions,
                                              &used_wildcard);

    if (!match)
    {
        // The id must match.
        debug("(meter) %s: not for me: no match\n", name.c_str());
        return false;
    }

    debug("(meter) %s: yes for me\n", name.c_str());
    t->meter = meter;
    return true;
}

// Warn once per id when the driver of this meter does not detect the dll or the tpl mvt of
// the telegram, ie auto detection would not pick this driver. The telegram is still decoded,
// since a user can force a driver, eg the old driver for a new version of a meter.
// A meter with a wildcard id listens to many meters, so it is not warned for.
void MeterCommonImplementation::warnIfDriverDoesNotDetect(Telegram *t)
{
    string driver = driverName().str();
    if (driver == "" || driver == "auto" || driver == "unknown") return;

    for (AddressExpression &ae : address_expressions_)
    {
        if (ae.has_wildcard) return;
    }

    DriverInfo *di = lookupDriver(driver);
    if (di == NULL) return;

    if (di->detect(t->dll_mfct, t->dll_version, t->dll_type)) return;
    if (t->tpl_id_found && di->detect(t->tpl_mfct, t->tpl_version, t->tpl_type)) return;

    if (!isVerboseEnabled() && !isDebugEnabled() && warned_for_telegram_before(t, t->dll_a)) return;

    string possible_drivers = t->autoDetectPossibleDrivers();
    warning("(meter) %s: meter detection did not match the selected driver %s! correct driver is: %s\n"
            "(meter) Not printing this warning again for id: %02x%02x%02x%02x mfct: (%s) %s (0x%02x) type: %s (0x%02x) ver: 0x%02x\n",
            name().c_str(),
            driver.c_str(),
            possible_drivers.c_str(),
            t->dll_id_b[3], t->dll_id_b[2], t->dll_id_b[1], t->dll_id_b[0],
            manufacturerFlag(t->dll_mfct).c_str(),
            manufacturer(t->dll_mfct).c_str(),
            t->dll_mfct,
            mediaType(t->dll_type, t->dll_mfct).c_str(), t->dll_type,
            t->dll_version);

    if (possible_drivers == "unknown!")
    {
        warning("(meter) please consider opening an issue at https://github.com/wmbusmeters/wmbusmeters/\n");
        warning("(meter) to add support for this unknown mfct,media,version combination\n");
    }
}

MeterKeys *MeterCommonImplementation::meterKeys()
{
    return &meter_keys_;
}

int MeterCommonImplementation::index()
{
    return index_;
}

void MeterCommonImplementation::setIndex(int i)
{
    index_ = i;
}

string MeterCommonImplementation::bus()
{
    return bus_;
}

void MeterCommonImplementation::triggerUpdate(Telegram *t)
{
    // Check if processContent has discarded this telegram.
    if (t->discard) return;

    time_t now = time(NULL);
    datetime_of_poll_ = now;
    datetime_of_update_ = t->about.timestamp ? t->about.timestamp : now;
    num_updates_++;
    for (auto &cb : on_update_) if (cb) cb(t, this);
    t->handled = true;
}

string findField(string key, vector<string> *extra_constant_fields)
{
    key = key+"=";
    for (string ecf : *extra_constant_fields)
    {
        if (startsWith(ecf, key))
        {
            return ecf.substr(key.length());
        }
    }
    return "";
}

string build_id(Address &a, IdentityMode im)
{
    string id = a.id;
    if (im == IdentityMode::ID_MFCT ||
        im == IdentityMode::FULL)
    {
        id += string(".M=")+manufacturerFlag(a.mfct);
    }
    if (im == IdentityMode::FULL)
    {
        id += tostrprintf(".V=%02x.T=%02x", a.version, a.type);
    }
    return id;
}

// Is the desired field one of the fields common to all meters and telegrams?
bool checkCommonField(string *buf, string desired_field, Meter *m, Telegram *t, char c, bool human_readable)
{
    if (desired_field == "name")
    {
        *buf += m->name() + c;
        return true;
    }
    if (desired_field == "id")
    {
        string id = build_id(t->addresses.back(), m->identityMode());
        *buf += id + c;
        return true;
    }
    if (desired_field == "timestamp")
    {
        *buf += m->datetimeOfUpdateHumanReadable() + c;
        return true;
    }
    if (desired_field == "timestamp_lt")
    {
        *buf += m->datetimeOfUpdateHumanReadable() + c;
        return true;
    }
    if (desired_field == "timestamp_utc")
    {
        *buf += m->datetimeOfUpdateRobot() + c;
        return true;
    }
    if (desired_field == "timestamp_ut")
    {
        *buf += m->unixTimestampOfUpdate() + c;
        return true;
    }
    if (desired_field == "device")
    {
        *buf += t->about.device + c;
        return true;
    }
    if (desired_field == "rssi_dbm" && t->about.hasRssi())
    {
        *buf += to_string(t->about.rssi_dbm) + c;
        return true;
    }

    return false;
}

// Helper to match expanded template field names for CSV.
static bool tryExpandedTemplateField(string *buf,
                                     string desired_field,
                                     Meter *m,
                                     char c,
                                     bool human_readable)
{
    string base; Unit u;
    if (!extractUnit(desired_field, &base, &u)) return false;

    double v = m->getNumericValue(base, u);
    if (std::isnan(v)) return false;

    if (u == Unit::DateLT)
    {
        *buf += strdate(v);
    }
    else if (u == Unit::DateTimeLT)
    {
        *buf += strdatetime(v);
    }
    else if (u == Unit::DateTimeUTC)
    {
        *buf += strTimestampUTC(v);
    }
    else
    {
        FieldInfo *fi = m->getNumericFieldInfo(base, u);
        *buf += valueToString(v, u, fi ? fi->decimals() : DEFAULT_DECIMALS);
        if (human_readable)
        {
            *buf += " ";
            *buf += unitToStringHR(u);
        }
    }
    *buf += c;
    return true;
}

// Is the desired field one of the meter printable fields?
bool checkPrintableField(string *buf, string desired_field, Meter *m, Telegram *t, char c,
                         vector<FieldInfo> &fields, bool human_readable)
{
    // First try expanded template (history/target etc) names.
    if (tryExpandedTemplateField(buf, desired_field, m, c, human_readable))
    {
        return true;
    }

    for (FieldInfo &fi : fields)
    {
        if (nonNumericQuantity(fi.xuantity()))
        {
            // Strings are simply just print them.
            if (desired_field == fi.vname())
            {
                // Unless it is the status field...
                if (fi.printProperties().hasSTATUS())
                {
                    string s = ((MeterCommonImplementation*)m)->getStatusFlags(&fi);
                    if (t->decoding_errors != "")
                    {
                        s = joinStatusOKStrings(s, t->decoding_errors);
                    }
                    *buf += s + c;
                    return true;
                }
                else
                {
                    // Strings are simple.
                    *buf += m->getStringValue(&fi) + c;
                    return true;
                }
            }
        }
        else
        {
            string display_unit_s = unitToStringLowerCase(fi.displayUnit());
            string var = fi.vname()+"_"+display_unit_s;
            if (desired_field != var) continue;

            // We have the correc field.
            if (fi.displayUnit() == Unit::DateLT)
            {
                double d = m->getNumericValue(&fi, Unit::DateLT);
                *buf += strdate(d);
                *buf += c;
                return true;
            }
            else if (fi.displayUnit() == Unit::DateTimeLT)
            {
                double d = m->getNumericValue(&fi, Unit::DateTimeLT);
                *buf += strdatetime(d);
                *buf += c;
                return true;
            }
            else if (fi.displayUnit() == Unit::DateTimeUTC)
            {
                double d = m->getNumericValue(&fi, Unit::DateTimeUTC);
                *buf += strTimestampUTC(d);
                *buf += c;
                return true;
            }
            else
            {
                // Default unit.
                *buf += valueToString(m->getNumericValue(&fi, fi.displayUnit()), fi.displayUnit(), fi.decimals());
                if (human_readable)
                {
                    *buf += " ";
                    *buf += unitToStringHR(fi.displayUnit());
                }
                *buf += c;
                return true;
            }
        }
    }

    return false;
}

// Is the desired field one of the constant fields?
bool checkConstantField(string *buf, string field, char c, vector<string> *extra_constant_fields)
{
    // Ok, lets look for extra constant fields and print any such static information.
    string v = findField(field, extra_constant_fields);
    if (v != "")
    {
        *buf += v + c;
        return true;
    }

    return false;
}

string concatFields(Meter *m, Telegram *t, char c, vector<FieldInfo> &prints, bool human_readable,
                    vector<string> *selected_fields, vector<string> *extra_constant_fields)
{
    if (selected_fields == NULL || selected_fields->size() == 0)
    {
        selected_fields = &m->selectedFields();
    }

    string buf = "";

    for (string field : *selected_fields)
    {
        bool handled = checkCommonField(&buf, field, m, t, c, human_readable);
        if (handled) continue;

        handled = checkPrintableField(&buf, field, m, t, c, prints, human_readable);
        if (handled) continue;

        handled = checkConstantField(&buf, field, c, extra_constant_fields);
        if (handled) continue;

        if (field == "rssi_dbm")
        {
            buf += string("null")+c;
            continue;
        }

        if (!handled)
        {
            buf += "?"+field+"?"+c;
        }
    }
    if (buf.back() == c) buf.pop_back();
    return buf;
}

string extractMVTs(Telegram *t);

string extractMVTs(Telegram *t)
{
    string s;
    if (t->tpl_id_found)
    {
        s = manufacturerFlag(t->tpl_mfct)+tostrprintf(",%02x,%02x", t->tpl_version, t->tpl_type);
    }
    else if (t->ell_id_found)
    {
        s = manufacturerFlag(t->ell_mfct)+tostrprintf(",%02x,%02x", t->ell_version, t->ell_type);
    }
    else
    {
        s = manufacturerFlag(t->dll_mfct)+tostrprintf(",%02x,%02x", t->dll_version, t->dll_type);
    }
    return s;
}

void MeterCommonImplementation::buildOutputDoc(XMQDoc *doc,
                                               string id,
                                               string media,
                                               Telegram *t,
                                               vector<FieldInfo> &prints,
                                               vector<string> *extra_constant_fields,
                                               bool fields_added)
{
    XMQNode *telegram = NULL;
    XMQStatus rc = xmqAddRootElement(doc, "telegram", NS_NONE, &telegram);
    assert(rc == XMQ_OK);

    if (driverInfo()->hasError())
    {
        string e = driverInfo()->errorInDriverMsg();
        trimWhitespace(&e);
        xmqAddKeyValue(doc, telegram, "driver_error", e.c_str(), NS_PARENT);
    }

    xmqAddKeyValue(doc, telegram, "media", media.c_str(), NS_PARENT);
    xmqAddKeyValue(doc, telegram, "driver", driverName().str().c_str(), NS_PARENT);
    if (driverInfo()->deprecatedBy().length() > 0)
    {
        xmqAddKeyValue(doc, telegram, "driver_deprecated_by", driverInfo()->deprecatedBy().c_str(), NS_PARENT);
    }

    xmqAddKeyValue(doc, telegram, "name", name().c_str(), NS_PARENT);
    xmqAddKeyValueWithAttrs(doc, telegram, "id", id.c_str(), NS_PARENT,
                            XMQ_ATTRS( {"S", "" })); // S means id will be a string in json, even though
                                                      // it looks like a number.

    // /details hold meta-data about the telegram
    XMQNode *details = NULL;
    // /details/fields hold the meta-data about the fields.
    XMQNode *details_fields = NULL;
    // /structured holds the same json data but structured in a way that
    XMQNode *structured = NULL;

    if (getTelegramDetails() == TelegramDetails::ALWAYS ||
        (fields_added && getTelegramDetails() == TelegramDetails::ONCHANGE))
    {
        xmqAddElementOut(doc, telegram, "details", NS_PARENT, &details);
        xmqAddElementOut(doc, details, "fields", NS_PARENT, &details_fields);

        string mvts = extractMVTs(t);
        xmqAddKeyValue(doc, details, "mvt", mvts.c_str(), NS_PARENT);

        string info = t->meter->driverInfo()->getInfo();
        if (info == "") {
            info = defaultMeterTypeText(t->meter->driverInfo()->getMeterType());
        }
        xmqAddKeyValue(doc, details, "info", info.c_str(), NS_PARENT);

        XMQNode *flags = NULL;
        rc = xmqAddElementOut(doc, details, "flags", NS_PARENT, &flags);
        assert(rc == XMQ_OK);

        vector<string> sorted_flags = driverInfo()->sortedFlags();
        for (string s : sorted_flags)
        {
            string info = driverInfo()->getFlagInfo(s);
            xmqAddKeyValue(doc, flags, s.c_str(), info.c_str(), NS_PARENT);
        }
    }

    if (getAddTelegramStructured())
    {
        xmqAddElementOut(doc, telegram, "structured", NS_PARENT, &structured);
    }

    if (getAddTelegramHex())
    {
        string hex = bin2hex(t->frame);
        xmqAddKeyValue(doc, telegram, "hex", hex.c_str(), NS_PARENT);
    }

    // Iterate over the meter field infos...
    map<FieldInfo*,set<DVEntry*>> founds; // Multiple dventries can match to a single field info.
    set<string> found_vnames;

    for (auto &p : numeric_values_)
    {
        string vname = p.first.first;
        NumericField& nf = p.second;
        if (nf.field_info->printProperties().hasHIDE()) continue;

        nf.field_info->insertNumericValueIntoDoc(vname, this, &nf.dv_entry, doc, telegram, details_fields, structured);
    }

    for (auto &p : string_values_)
    {
        string vname = p.first;
        StringField& sf = p.second;

        if (sf.field_info->printProperties().hasHIDE()) continue;

        sf.field_info->insertStringValueIntoDoc(vname, sf.value, this, t, &sf.dv_entry, doc, telegram, details_fields, structured);
    }
    xmqAddKeyValue(doc, telegram, "timestamp", datetimeOfUpdateRobot().c_str(), NS_PARENT);

    if (t->about.device != "")
    {
        xmqAddKeyValue(doc, telegram, "device", t->about.device.c_str(), NS_PARENT);
        if (t->about.hasRssi())
        {
            xmqAddKeyValue(doc, telegram, "rssi_dbm", to_string(t->about.rssi_dbm).c_str(), NS_PARENT);
        }
    }
    for (string extra_field : meterExtraConstantFields())
    {
        string k, v;
        extractKeyValue(extra_field, &k, &v);
        xmqAddKeyValueWithAttrs(doc, telegram, k.c_str(), v.c_str(), NS_PARENT,
                                XMQ_ATTRS( { "S", "" } )); // S marks this as a json string.
    }
    for (string extra_field : *extra_constant_fields)
    {
        string k, v;
        extractKeyValue(extra_field, &k, &v);
        xmqAddKeyValueWithAttrs(doc, telegram, k.c_str(), v.c_str(), NS_PARENT,
                                XMQ_ATTRS( { "S", "" } )); // S marks this as a json string.
    }

    if (structured)
    {
        xmqMoveElement(doc, telegram, structured, doc, telegram, XMQ_MOVE_LAST, NULL);
    }
    if (details)
    {
        xmqMoveElement(doc, telegram, details, doc, telegram, XMQ_MOVE_LAST, NULL);
    }
}

bool MeterCommonImplementation::handleTelegram(AboutTelegram &about, vector<uchar> input_frame,
                                               bool simulated, vector<Address> *addresses,
                                               bool *id_match, Telegram *out_analyzed)
{
    Telegram t;
    t.about = about;
    bool ok = t.parseHeader(input_frame);

    if (simulated) t.markAsSimulated();
    if (out_analyzed != NULL) t.markAsBeingAnalyzed();

    *addresses = t.addresses;

    if (!ok || !isTelegramForMeter(&t, this, NULL))
    {
        // This telegram is not intended for this meter.
        return false;
    }

    *id_match = true;
    verbose("(meter) %s(%d) %s  handling telegram from %s\n",
            name().c_str(),
            index(),
            driverName().str().c_str(),
            t.addresses.back().str().c_str());

    debug("(meter) %s %s \"%s\"\n", name().c_str(), t.addresses.back().str().c_str(), bin2hex(input_frame).c_str());

    if (!t.beingAnalyzed())
    {
        warnIfDriverDoesNotDetect(&t);
    }

    // For older meters with manufacturer specific data without a nice 0f dif marker.
    if (force_mfct_index_ != -1)
    {
        t.force_mfct_index = force_mfct_index_;
    }

    if (buggy_sanxing_609b_decode_)
    {
        t.permit_sanxing_609b_bug = true;
    }

    ok = t.parse(input_frame, &meter_keys_, true);
    if (!ok)
    {
        if (out_analyzed != NULL) *out_analyzed = t;
        // Ignoring telegram since it could not be parsed.
        return false;
    }

    // When only extracting, a listener might already have logged this telegram.
    if (!about.only_extract || !about.logged)
    {
        char log_prefix[256];
        snprintf(log_prefix, 255, "(%s) log", driverName().str().c_str());
        logTelegram(t.original, t.frame, t.header_size, t.suffix_size);
        about.logged = true;
    }

    if (usesPolling())
    {
        // Did the parser find a 0x1b record? If so, then we should poll again for the next
        // telegram using REQ_UD2 0x7b instead of 0x5b.
        poll_response_.respond(t.mfct_1f_index != -1 ? 1 : 0);
    }

    // Reset the detection boolean, so that we can easily detect if the telegram has more fields than before.
    // It cannot detect lost fields, which is not interesting anyway right now.
    clearNewFieldDetector();

    // Decode Diehl PRIOS payload and inject SAP_PRIOS string fields before ixml runs.
    diehl_prios_combined_hex_ = "";
    if (diehl_prios_decode_)
    {
        vector<uchar> frame;
        t.extractFrame(&frame);
        vector<uchar> origin = t.original.empty() ? frame : t.original;

        vector<uint32_t> keys;
        initializeDiehlDefaultKeySupport(meterKeys()->confidentiality_key, keys);

        vector<uchar> decoded;
        for (auto& key : keys)
        {
            decoded = decodeDiehlLfsr(origin, frame, key, DiehlLfsrCheckMethod::HEADER_1_BYTE, 0x4B);
            if (!decoded.empty()) break;
        }

        if (!decoded.empty())
        {
            int hs = t.header_size;
            vector<uchar> combined(frame.begin()+hs, frame.begin()+min(hs+4, (int)frame.size()));
            combined.insert(combined.end(), decoded.begin(), decoded.end());
            diehl_prios_combined_hex_ = bin2hex(combined);

            if (detectDiehlFrameInterpretation(frame) == DiehlFrameInterpretation::SAP_PRIOS)
            {
                string digits = to_string(((uint32_t)(origin[7] & 0x03) << 24) | ((uint32_t)origin[6] << 16) | ((uint32_t)origin[5] << 8) | (uint32_t)origin[4]);
                digits = tostrprintf("%08d", atoi(digits.c_str()));
                uint8_t yy = atoi(digits.substr(0, 2).c_str());
                int manufacture_y = yy > 70 ? (1900 + yy) : (2000 + yy);
                uint32_t serial_number = atoi(digits.substr(2, digits.size()).c_str());
                uchar supplier_code = '@' + (((origin[9] & 0x0F) << 1) | (origin[8] >> 7));
                uchar meter_type = '@' + ((origin[8] & 0x7C) >> 2);
                uchar diameter = '@' + (((origin[8] & 0x03) << 3) | (origin[7] >> 5));
                string prefix = tostrprintf("%c%02d%c%c", supplier_code, yy, meter_type, diameter);
                setStringValue("prefix", prefix, NULL);
                setStringValue("serial_number", tostrprintf("%06d", serial_number), NULL);
                setStringValue("manufacture_y", tostrprintf("%d", manufacture_y), NULL);
            }
        }
        else
        {
            // Without the decoded payload, the ixml fields would read the encrypted bytes as values.
            t.decryption_failed = true;
            if (out_analyzed != NULL) *out_analyzed = t;
            if (!t.beingAnalyzed()) warning("(izar) Decoding PRIOS data failed. Ignoring telegram.\n");
            return false;
        }
    }

    // The field values are remembered between telegrams, since a meter can send different fields in different
    // telegrams. But a field with action=ExtractAsTelegram contains a whole telegram and must only be extracted
    // from the telegram that carried it. If the current telegram lacks the field, eg because the ixml grammar did
    // not match, then a remembered value would be extracted again and an old reading would be reported with a new
    // timestamp. The duplicate check only hides this until its time limit has passed. Therefore forget the old value.
    for (FieldInfo &fi : field_infos_)
    {
        if (fi.action() == FieldAction::ExtractAsTelegram) string_values_.erase(fi.vname());
    }

    // Invoke ixml extractors!
    processFieldIXMLs(&t);

    // Invoke standardized field extractors!
    processFieldExtractors(&t);
    if (hasProcessContent())
    {
        // Invoke tailor made meter specific parsing!
        processContent(&t);
    }
    // Invoke any calculators working on the extracted fields.
    processFieldCalculators();

    // Re-inject any fields marked with action=ExtractAsTelegram back into the
    // telegram handling loop.
    bool extracted_any = false;
    bool extracted_handled = false;
    if (meter_manager_ && about.extract_depth < 4)
    {
        for (FieldInfo &fi : field_infos_)
        {
            if (fi.action() != FieldAction::ExtractAsTelegram || !hasStringValue(&fi))
            {
                continue;
            }
            string hex = getStringValue(&fi);
            vector<uchar> inner;
            if (!hex2bin(hex, &inner) || inner.size() < 10)
            {
                continue;
            }
            if ((size_t)inner[0] + 1u != inner.size() || !isValidWMBusCField(inner[1]) || inner[1] == 0xc4)
            {
                continue;
            }
            extracted_any = true;
            AboutTelegram inner_about = about;
            inner_about.logged = false;
            inner_about.only_extract = false;
            inner_about.extract_depth = about.extract_depth + 1;
            // Show that the inner telegram was extracted from another telegram and not received directly,
            // eg "lse_bridge 00406057.M=LSE.V=f0.T=db via im871a[12345678]". A telegram inside a telegram
            // inside a telegram, adds another via.
            inner_about.device = driverName().str()+" "+t.addresses.back().str();
            if (about.device != "") inner_about.device += " via "+about.device;
            debug("(wmbus) %s %s: extracting inner telegram id %02x%02x%02x%02x (%zu bytes).\n",
                  driverName().str().c_str(),
                  t.addresses.back().str().c_str(),
                  inner[7], inner[6], inner[5], inner[4], inner.size());
            // The same inner telegram can also be received directly, or through another bridge,
            // or be found on its own in a log where both the outer and the inner telegram were logged.
            if (isDuplicateTelegram(inner_about, inner))
            {
                extracted_handled = true;
                continue;
            }
            // This meter can itself match the inner telegram, eg when its id is *, and then handles it (and forgets
            // the field, see above) inside this call. Restore the field so that it is printed for the outer telegram.
            StringField extracted = string_values_[fi.vname()];
            bool ih = meter_manager_->handleTelegram(inner_about, inner, simulated);
            string_values_[fi.vname()] = extracted;
            if (!inner_about.logged) logTelegram(inner, inner, 0, 0);
            if (ih) extracted_handled = true;
        }
    }

    if (about.only_extract)
    {
        if (out_analyzed != NULL) *out_analyzed = t;
        return extracted_any ? extracted_handled : false;
    }

    // All done....

    if (isDebugEnabled())
    {
        char log_prefix[256];
        snprintf(log_prefix, 255, "(%s)", driverName().str().c_str());
        t.explainParse(log_prefix, 0);
    }

    triggerUpdate(&t);

    if (out_analyzed != NULL) *out_analyzed = t;
    return true;
}

void MeterCommonImplementation::processFieldIXMLs(Telegram *t)
{
    // Iterate over the fields with IXMLs.
    for (FieldInfo &fi : field_infos_)
    {
        if (fi.hasIXML())
        {
            if (fi.matchEntireFrame())
            {
                // Pass the full frame (including TPL header) to ixml so grammars can access bytes like tpl_acc.
                vector<uchar> frame;
                t->extractFrame(&frame);
                string value = bin2hex(frame);
                debug("(ixml) parsing entire frame %s\n", value.c_str());
                bool ok = parseWithIXML(t, 0, value, fi.ixmlGrammar(), &t->dv_entries);
                if (!ok)
                {
                    if (fi.printProperties().hasREQUIRED())
                    {
                        t->decoding_errors = joinStatusEmptyStrings(t->decoding_errors,
                                                                    string("DECODING_ERROR_")+fi.vname());
                        if (!t->beingAnalyzed())
                        {
                            warning("(meters) meter: %s failed to decode ixml field: %s over entire frame\n"
                                    "Please open an issue at https://github.com/wmbusmeters/wmbusmeters/\n"
                                    "and report this telegram: %s\n",
                                    name().c_str(),
                                    fi.vname().c_str(),
                                    value.c_str());
                        }
                    }
                }
                continue;
            }

            if (fi.matchEntirePayload())
            {
                // Special case for mfct specific meters not compliant with difvif parsing.
                string value;
                if (diehl_prios_decode_ && !diehl_prios_combined_hex_.empty())
                {
                    value = diehl_prios_combined_hex_;
                }
                else
                {
                    vector<uchar> content;
                    t->extractPayload(&content);
                    if (!fi.transformPayload(t, &content))
                    {
                        vector<uchar> frame;
                        t->extractFrame(&frame);
                        string hex = bin2hex(frame);

                        warning("(meters) meter: %s failed to transform entire payload for ixml field: %s\n"
                                "Please open an issue at https://github.com/wmbusmeters/wmbusmeters/\n"
                                "and report this telegram: %s\n",
                                name().c_str(),
                                fi.vname().c_str(),
                                hex.c_str());
                        continue;
                    }
                    value = bin2hex(content);
                }

                debug("(ixml) parsing entire payload %s\n", value.c_str());
                bool ok = parseWithIXML(t, t->header_size, value, fi.ixmlGrammar(), &t->dv_entries);
                if (!ok)
                {
                    vector<uchar> frame;
                    t->extractFrame(&frame);
                    string hex = bin2hex(frame);
                    if (fi.printProperties().hasREQUIRED())
                    {
                        t->decoding_errors = joinStatusEmptyStrings(t->decoding_errors,
                                                                    string("DECODING_ERROR_")+fi.vname());
                        if (!t->beingAnalyzed())
                        {
                            warning("(meters) meter: %s failed to decode ixml field: %s over entire payload\n"
                                    "Please open an issue at https://github.com/wmbusmeters/wmbusmeters/\n"
                                    "and report this telegram: %s\n",
                                    name().c_str(),
                                    fi.vname().c_str(),
                                    hex.c_str());
                        }
                    }
                }
                continue;
            }

            if (!fi.hasMatcher())
            {
                debug("(meters) skipping IXML field without matcher %s(%s)[%d]...\n",
                      fi.vname().c_str(),
                      toString(fi.xuantity()),
                      fi.index());
                continue;
            }

            debug("(meters) IXML extracting for field %s(%s)[%d]\n",
                  fi.vname().c_str(),
                  toString(fi.xuantity()),
                  fi.index());

            for (auto &p : t->dv_entries)
            {
                DVEntry *dve = &p.second.second;
                if (fi.matches(dve))
                {
                    // Simpler match for ixml fields right now.
                    // No index test.
                    debug("(meters) IXML using field info %s(%s)[%d] to extract %s at offset %d\n",
                          fi.vname().c_str(),
                          toString(fi.xuantity()),
                          fi.index(),
                          dve->dif_vif_key.str().c_str(),
                          dve->offset);

                    dve->addFieldInfo(&fi);
                    fi.performExtraction(this, t, dve);
                    string value = getStringValue(&fi);
                    bool extra_decode = false;
                    if (try_qundis_decode_)
                    {
                        // The Qundis WalkByDataSet block (difvifkey 0DFF5F) is AES-128-CBC
                        // encrypted on the 2026 Q water/heat/caloric 5.5 when header byte[4]
                        // == 0x35 (plaintext frames have 0x00 there, see issue #1916/#2025).
                        // The cipher is standard EN 13757-7 Mode 5 with the configured meter
                        // key and the Mode-5 IV (M-field + A-field + ACC*8). CI=0x78 frames
                        // have no TPL header, so the ACC is the block's own rolling counter
                        // (header byte[2]), not the TPL access number. Decode bytes[5..]
                        // here so the existing ixml grammar parses the plaintext layout.
                        extra_decode = tryDecodeQundisWalkByAes(t, &value);
                    }
                    debug("(ixml) parsing field content at offset %d: %s%s\n", dve->offset, value.c_str(),
                          extra_decode ? " (mfct-aes-decoded)" : "");
                    bool ok = parseWithIXML(t, dve->offset, value, fi.ixmlGrammar(), &t->dv_entries);
                    if (!ok)
                    {
                        if (extra_decode)
                        {
                            // The decrypted WalkByDataSet did not match the ixml grammar.
                            // AES-CBC has no integrity check, so a wrong meter key still
                            // "decrypts" the block, but into garbage that the grammar
                            // rejects. Warn once per meter (unless verbose, debug or
                            // analyze), like the no key warning, see issue #2051.
                            t->decoding_errors = joinStatusOKStrings(t->decoding_errors, "FAILED_DECODE");
                            if (isVerboseEnabled() || isDebugEnabled() ||
                                t->dll_a.size() != 6 ||
                                !warned_for_telegram_before(t, t->dll_a))
                            {
                                // Print this warning only once! Unless you are using verbose or debug.
                                warning("(qds) WARNING! failed to decode the encrypted WalkByDataSet! "
                                        "Did you use the correct decryption key for id: %02x%02x%02x%02x\n",
                                        t->dll_id_b[3], t->dll_id_b[2], t->dll_id_b[1], t->dll_id_b[0]);
                            }
                        }
                        vector<uchar> frame;
                        t->extractFrame(&frame);
                        string hex = bin2hex(frame);
                        if (fi.printProperties().hasREQUIRED())
                        {
                            t->decoding_errors = joinStatusEmptyStrings(t->decoding_errors,
                                                                        string("DECODING_ERROR_")+fi.vname());
                            if (!t->beingAnalyzed())
                            {
                                warning("(meters) meter: %s failed to decode ixml field: %s\n"
                                        "Please open an issue at https://github.com/wmbusmeters/wmbusmeters/\n"
                                        "and report this telegram: %s\n",
                                        name().c_str(),
                                        fi.vname().c_str(),
                                        hex.c_str());
                            }
                        }
                    }
                }
            }
        }
    }
}

void MeterCommonImplementation::processFieldExtractors(Telegram *t)
{
    // Multiple dventries can be matched against a single wildcard FieldInfo.
    map<FieldInfo*,set<DVEntry*>> founds;

    // Sort the dv_entries based on their offset in the telegram.
    // I.e. restore the ordering that was implicit in the telegram.
    vector<DVEntry*> sorted_entries;

    for (auto &p : t->dv_entries)
    {
        sorted_entries.push_back(&p.second.second);
    }
    sort(sorted_entries.begin(), sorted_entries.end(),
         [](const DVEntry* a, const DVEntry *b) -> bool { return a->offset < b->offset; });

    // Now go through each field_info defined by the driver.
    for (FieldInfo &fi : field_infos_)
    {
        if (fi.hasIXML()) continue; // The IXML fields have already been handled.

        int current_match_nr = 0;

        if (!fi.hasMatcher())
        {
            debug("(meters) skipping field without matcher %s(%s)[%d]...\n",
                  fi.vname().c_str(),
                  toString(fi.xuantity()),
                  fi.index());
            continue;
        }

        debug("(meters) trying field info %s(%s)[%d]...\n",
              fi.vname().c_str(),
              toString(fi.xuantity()),
              fi.index());

        // Iterate through dv_entries in the telegram in the same order the telegram presented them.
        for (DVEntry *dve : sorted_entries)
        {
            if (fi.hasMatcher() && fi.matches(dve))
            {
                current_match_nr++;
                if (fi.matcher().index_nr != IndexNr(current_match_nr) &&
                    !fi.matcher().expectedToMatchAgainstMultipleEntries())
                {
                    // This field info did match, but requires another index nr!
                    // Increment the current index nr and look for the next match.
                }
                else if (founds[&fi].count(dve) == 0 || fi.matcher().expectedToMatchAgainstMultipleEntries())
                {
                    debug("(meters) using field info %s(%s)[%d] to extract %s at offset %d\n",
                          fi.vname().c_str(),
                          toString(fi.xuantity()),
                          fi.index(),
                          dve->dif_vif_key.str().c_str(),
                          dve->offset);

                    dve->addFieldInfo(&fi);
                    fi.performExtraction(this, t, dve);
                    founds[&fi].insert(dve);
                }
                else
                {
                    if (isVerboseEnabled())
                    {
                        set<DVEntry*> old = founds[&fi];
                        string olds;
                        for (DVEntry *dve : old)
                        {
                            olds += to_string(dve->offset)+",";
                        }
                        olds.pop_back();

                        verbose("(meter) while processing field extractors ignoring dventry %s at offset %d matching since "
                                "field %s was already matched against offsets %s !\n",
                                dve->dif_vif_key.str().c_str(),
                                dve->offset,
                                fi.vname().c_str(),
                                olds.c_str());
                    }
                }
            }
        }
    }

    // Iterate over the fields that has no matcher rule. Ie the field
    // itself does the searching and matching.
    for (FieldInfo &fi : field_infos_)
    {
        if (!fi.hasMatcher())
        {
            fi.performExtraction(this, t, NULL);
        }
        else if (founds.count(&fi) == 0 && fi.printProperties().hasINCLUDETPLSTATUS())
        {
            // This is a status field and it joins the tpl status but it also
            // has a potential dve match, which did not trigger. Now
            // force extraction to get the tpl status.
            fi.performExtraction(this, t, NULL);
        }
    }
}

void MeterCommonImplementation::processFieldCalculators()
{
    // Iterate over the fields with formulas but no matcher.
    for (FieldInfo &fi : field_infos_)
    {
        if (fi.hasFormula() && !fi.hasMatcher())
        {
            debug("(meters) calculating field %s(%s)[%d]\n",
                  fi.vname().c_str(),
                  toString(fi.xuantity()),
                  fi.index());
            fi.performCalculation(this);
        }
    }
}

string MeterCommonImplementation::getStatusFlags(FieldInfo *fi)
{
    string field_name_no_unit = fi->vname();
    if (string_values_.count(field_name_no_unit) == 0)
    {
        return "null"; // This is translated to a real(non-string) null in the json.
    }
    StringField &sf = string_values_[field_name_no_unit];
    string value = sf.value;

    // This is >THE< status field, only one is allowed.
    // Look for other fields with the INJECT_INTO_STATUS marker.
    // These other fields will not be printed, instead
    // joined into this status field.
    for (FieldInfo &f : field_infos_)
    {
        if (f.printProperties().hasINJECTINTOSTATUS())
        {
            string more = getStringValue(&f);
            string joined = joinStatusOKStrings(value, more);
            value = joined;
        }
    }
    // Sort all found flags and remove any duplicates. A well designed meter decoder
    // should not be able to generate duplicates.
    value = sortStatusString(value);
    // If it is empty, then translate to OK!
    if (value == "") value = "OK";
    return value;
}

void MeterCommonImplementation::processContent(Telegram *t)
{
}

bool MeterCommonImplementation::hasProcessContent()
{
    return has_process_content_;
}

void MeterCommonImplementation::setNumericValue(FieldInfo *fi, DVEntry *dve, Unit u, double v)
{
    string field_name_no_unit;

    if (dve == NULL)
    {
        string field_name_no_unit = fi->vname();
        pair<string,Unit> key(field_name_no_unit, fi->displayUnit());
        if (numeric_values_.count(key) == 0) new_field_detected_ = true;
        numeric_values_[key] = NumericField(u, v, fi);
    }
    else
    {
        field_name_no_unit = fi->generateFieldNameNoUnit(this, dve);
        pair<string,Unit> key(field_name_no_unit, fi->displayUnit());
        if (numeric_values_.count(key) == 0) new_field_detected_ = true;
        numeric_values_[key] = NumericField(u, v, fi, *dve);
    }
}

void MeterCommonImplementation::setNumericValue(string vname, Unit u, double v)
{
    Quantity q = toQuantity(u);
    FieldInfo *fi = findFieldInfo(vname, q);

    if (fi == NULL)
    {
        warning("(meter) cannot set numeric value %g %s for non-existant field \"%s\" %s\n", v, unitToStringLowerCase(u).c_str(), vname.c_str(), toString(q));
        return;
    }
    setNumericValue(fi, NULL, u, v);
}

bool MeterCommonImplementation::hasValue(FieldInfo *fi)
{
    return hasStringValue(fi) || hasNumericValue(fi);
}

bool MeterCommonImplementation::hasNumericValue(FieldInfo *fi)
{
    pair<string,Unit> key(fi->vname(),fi->displayUnit());

    return numeric_values_.count(key) != 0;
}

bool MeterCommonImplementation::hasStringValue(FieldInfo *fi)
{
    return string_values_.count(fi->vname()) != 0;
}

double MeterCommonImplementation::getNumericValue(FieldInfo *fi, Unit to)
{
    string field_name_no_unit = fi->vname();
    pair<string,Unit> key(field_name_no_unit,fi->displayUnit());
    if (numeric_values_.count(key) == 0)
    {
        return std::numeric_limits<double>::quiet_NaN(); // This is translated into a null in the json.
    }
    NumericField &nf = numeric_values_[key];
    return convert(nf.value, nf.unit, to);
}

double MeterCommonImplementation::getNumericValue(string vname, Unit to)
{
    pair<string,Unit> key(vname,to);
    if (numeric_values_.count(key) == 0)
    {
        return std::numeric_limits<double>::quiet_NaN(); // This is translated into a null in the json.
    }
    NumericField &nf = numeric_values_[key];
    return convert(nf.value, nf.unit, to);
}

FieldInfo *MeterCommonImplementation::getNumericFieldInfo(string vname, Unit u)
{
    pair<string,Unit> key(vname,u);
    auto it = numeric_values_.find(key);
    if (it == numeric_values_.end()) return NULL;
    return it->second.field_info;
}

void MeterCommonImplementation::setStringValue(FieldInfo *fi, string v, DVEntry *dve)
{
    string field_name_no_unit;

    if (dve == NULL)
    {
        string field_name_no_unit = fi->vname();
        if (string_values_.count(field_name_no_unit) == 0) new_field_detected_ = true;
        string_values_[field_name_no_unit] = StringField(v, fi, dve);
    }
    else
    {
        field_name_no_unit = fi->generateFieldNameNoUnit(this, dve);
        if (string_values_.count(field_name_no_unit) == 0) new_field_detected_ = true;
        string_values_[field_name_no_unit] = StringField(v, fi, dve);
    }
}

void MeterCommonImplementation::setStringValue(string vname, string v, DVEntry *dve)
{
    FieldInfo *fi = findFieldInfo(vname, Quantity::Text);

    if (fi == NULL)
    {
        warning("(meter) cannot set string value %s for non-existant field \"%s\"\n", v.c_str(), vname.c_str());
        return;
    }
    setStringValue(fi, v, dve);
}

string MeterCommonImplementation::getStringValue(FieldInfo *fi)
{
    string field_name_no_unit = fi->vname();
    if (string_values_.count(field_name_no_unit) == 0)
    {
        return "null"; // This is translated to a real(non-string) null in the json.
    }
    StringField &sf = string_values_[field_name_no_unit];
    string value = sf.value;

    if (fi->printProperties().hasSTATUS())
    {
        // This is >THE< status field, only one is allowed.
        // Look for other fields with the INJECT_INTO_STATUS marker.
        // These other fields will not be printed, instead
        // joined into this status field.
        for (FieldInfo &f : field_infos_)
        {
            if (f.printProperties().hasINJECTINTOSTATUS())
            {
                string more = getStringValue(&f);
                string joined = joinStatusOKStrings(value, more);
                value = joined;
            }
        }
        // Sort all found flags and remove any duplicates. A well designed meter decoder
        // should not be able to generate duplicates.
        value = sortStatusString(value);
        // If it is empty, then translate to OK!
        if (value == "") value = "OK";
    }

    return value;
}

void MeterCommonImplementation::setFieldBits(FieldInfo *fi, uint64_t bits, DVEntry *dve)
{
    bits_values_[fi->vname()] = bits;
}

bool MeterCommonImplementation::getFieldBits(FieldInfo *fi, uint64_t *bits)
{
    auto i = bits_values_.find(fi->vname());
    if (i == bits_values_.end()) return false;
    *bits = i->second;
    return true;
}

static void mergeStatusObjectMembers(map<string,bool> &out, const map<string,bool> &in)
{
    for (const auto &e : in)
    {
        out[e.first] = out[e.first] || e.second;
    }
}

map<string,bool> MeterCommonImplementation::getStatusObjectMembers(FieldInfo *fi, Telegram *t)
{
    map<string,bool> out;

    uint64_t bits;
    if (getFieldBits(fi, &bits))
    {
        mergeStatusObjectMembers(out, fi->lookup().translateToObject(bits));
    }

    for (FieldInfo &f : field_infos_)
    {
        if (f.printProperties().hasINJECTINTOSTATUS())
        {
            uint64_t fbits;
            if (getFieldBits(&f, &fbits))
            {
                mergeStatusObjectMembers(out, f.lookup().translateToObject(fbits));
            }
        }
    }

    if (fi->printProperties().hasINCLUDETPLSTATUS())
    {
        uchar sts = t->tpl_sts;
        map<string,bool> tpl;
#define X(name,mask,value) tpl[toString(TPLStatusBit::name)] = (sts & mask) == value;
LIST_OF_TPL_STATUS_BITS
#undef X
        mergeStatusObjectMembers(out, tpl);

        if (mfct_tpl_status_bits_.hasLookups() && (sts & 0xe0) != 0)
        {
            mergeStatusObjectMembers(out, mfct_tpl_status_bits_.translateToObject(sts & 0xe0));
        }
    }

    // FIXME: these names are dynamic :(
    if (t->decoding_errors != "")
    {
        for (const string &w : splitString(t->decoding_errors, ' '))
        {
            if (!w.empty()) out[w] = true;
        }
    }

    return out;
}

static void mergeStatusLookupUnknowns(map<string,uint64_t> &out, const map<string,uint64_t> &in)
{
    for (const auto &e : in)
    {
        out[e.first] |= e.second;
    }
}

map<string,uint64_t> MeterCommonImplementation::getStatusLookupUnknowns(FieldInfo *fi, Telegram *t)
{
    map<string,uint64_t> out;

    uint64_t bits;
    if (getFieldBits(fi, &bits))
        mergeStatusLookupUnknowns(out, fi->lookup().unknownBits(bits));

    // Aggregate the INJECT_INTO_STATUS fields' unknowns, deduped per rule name.
    for (FieldInfo &f : field_infos_)
    {
        if (f.printProperties().hasINJECTINTOSTATUS())
        {
            uint64_t fbits;
            if (getFieldBits(&f, &fbits))
                mergeStatusLookupUnknowns(out, f.lookup().unknownBits(fbits));
        }
    }

    // A field with INCLUDE_TPL_STATUS always reports a TPL_STS entry (0 when the
    // vendor-specific bits are fully known), just like the other lookups. The
    // standard bits 0-4 are always named (BUSY/ERROR/ALARM/POWER_LOW/PERMANENT_ERROR/
    // TEMPORARY_ERROR) so they never contribute to the unknown bits.
    if (fi->printProperties().hasINCLUDETPLSTATUS())
    {
        uint64_t vendor = t->tpl_sts & 0xe0;
        out["TPL_STS"] |= (vendor & ~mfct_tpl_status_bits_.coveredBits());
    }

    return out;
}

vector<string> MeterCommonImplementation::getFieldFlags(FieldInfo *fi)
{
    // Use a set so the flag list is deterministic and a name appearing in several
    // lookups is only reported once.
    set<string> names;
    auto addFlags = [&names](const vector<string> &v)
    {
        for (const string &s : v)
            if (s != "") names.insert(s);
    };

    addFlags(fi->lookup().flagNames());

    // The STATUS field aggregates the lookups of all INJECT_INTO_STATUS fields.
    if (fi->printProperties().hasSTATUS())
    {
        for (FieldInfo &f : field_infos_)
        {
            if (f.printProperties().hasINJECTINTOSTATUS())
                addFlags(f.lookup().flagNames());
        }
    }

    // A field with INCLUDE_TPL_STATUS also carries the standard TPL status flags
    // and any manufacturer-specific TPL status flags.
    if (fi->printProperties().hasINCLUDETPLSTATUS())
    {
        vector<string> tpl;
#define X(name,mask,value) tpl.push_back(toString(TPLStatusBit::name));
LIST_OF_TPL_STATUS_BITS
#undef X
        addFlags(tpl);
        addFlags(mfct_tpl_status_bits_.flagNames());
    }

    vector<string> out(names.begin(), names.end());
    return out;
}

string MeterCommonImplementation::decodeTPLStatusByte(uchar sts)
{
    return ::decodeTPLStatusByteWithMfct(sts, mfct_tpl_status_bits_);
}

FieldInfo *MeterCommonImplementation::findFieldInfo(string vname, Quantity xuantity)
{
    FieldInfo *found = NULL;
    for (FieldInfo &p : field_infos_)
    {
        if (p.vname() == vname &&
            p.xuantity() == xuantity)
        {
            found = &p;
            break;
        }
    }

    return found;
}

string MeterCommonImplementation::renderJsonOnlyDefaultUnit(string vname, Quantity xuantity)
{
    FieldInfo *fi = findFieldInfo(vname, xuantity);

    if (fi == NULL) return "unknown field "+vname;
    return fi->renderJsonOnlyDefaultUnit(this);
}

string MeterCommonImplementation::debugValues()
{
    string s;

    for (auto &p : numeric_values_)
    {
        string vname = p.first.first;
        string us = unitToStringLowerCase(p.first.second);
        NumericField& nf = p.second;

        s += tostrprintf("%s_%s = %g\n", vname.c_str(), us.c_str(), nf.value);
    }

    for (auto &p : string_values_)
    {
        string vname = p.first;
        StringField& nf = p.second;

        s += tostrprintf("%s = \"%s\"\n", vname.c_str(), nf.value.c_str());
    }

    return s;
}

FieldInfo::~FieldInfo()
{
}

FieldInfo::FieldInfo(int index,
                     string vname,
                     Quantity xuantity,
                     Unit display_unit,
                     Unit override_vif_unit,
                     VifScaling vif_scaling,
                     DifSignedness dif_signedness,
                     double scale,
                     FieldMatcher matcher,
                     string help,
                     PrintProperties print_properties,
                     function<double(Unit)> get_numeric_value_override,
                     function<string()> get_string_value_override,
                     function<void(Unit,double)> set_numeric_value_override,
                     function<void(string)> set_string_value_override,
                     Translate::Lookup lookup,
                     Formula *formula,
                     Meter *m
        ) :
        index_(index),
        vname_(vname),
        xuantity_(xuantity),
        display_unit_(display_unit),
        override_vif_unit_(override_vif_unit),
        vif_scaling_(vif_scaling),
        dif_signedness_(dif_signedness),
        scale_(scale),
        matcher_(matcher),
        help_(help),
        print_properties_(print_properties),
        get_numeric_value_override_(get_numeric_value_override),
        get_string_value_override_(get_string_value_override),
        set_numeric_value_override_(set_numeric_value_override),
        set_string_value_override_(set_string_value_override),
        lookup_(lookup),
        formula_(formula),
        field_name_(newStringInterpolator()),
        valid_field_name_(field_name_->parse(m, vname))
{
    if (!valid_field_name_)
    {
        warning("(meter) field template \"%s\" could not be parsed!\n", vname.c_str());
    }
}

string FieldInfo::renderJsonOnlyDefaultUnit(Meter *m)
{
    return renderJson(m, NULL);
}

string FieldInfo::renderJsonText(Meter *m, DVEntry *dve)
{
    return renderJson(m, dve);
}

string FieldInfo::generateFieldNameNoUnit(Meter *m, DVEntry *dve)
{
    if (!valid_field_name_) return "bad_field_name";

    return field_name_->apply(m, dve);
}

string FieldInfo::generateFieldNameWithUnit(Meter *m, DVEntry *dve)
{
    if (!valid_field_name_) return "bad_field_name";

    if (nonNumericQuantity(xuantity_))
    {
        return field_name_->apply(m, dve);
    }

    string display_unit_s = unitToStringLowerCase(displayUnit());
    string var = field_name_->apply(m, dve);

    return var+"_"+display_unit_s;
}

bool FieldInfo::transformPayload(Telegram *t, vector<uchar> *content)
{
    if (!has_tpl_aes_cbc_iv_payload_transform_) return true;

    if (payload_offset_ < 0 || payload_length_ < 0 || tpl_acc_offset_ < 0)
    {
        warning("(field) invalid payload transform configuration for field %s\n", vname().c_str());
        return false;
    }
    if ((size_t)tpl_acc_offset_ >= content->size() || (size_t)payload_offset_ >= content->size())
    {
        warning("(field) payload transform offset outside payload for field %s\n", vname().c_str());
        return false;
    }

    size_t payload_end = content->size();
    if (payload_length_ > 0)
    {
        payload_end = payload_offset_ + payload_length_;
        if (payload_end > content->size())
        {
            warning("(field) payload transform length outside payload for field %s\n", vname().c_str());
            return false;
        }
    }

    Meter *meter = t->meter;
    MeterKeys *keys = meter ? meter->meterKeys() : NULL;
    if (keys == NULL || keys->confidentiality_key.size() != 16)
    {
        warning("(field) payload transform requires a 16-byte meter key for field %s\n", vname().c_str());
        return false;
    }

    t->tpl_acc = (*content)[tpl_acc_offset_];

    vector<uchar> frame(content->begin() + payload_offset_, content->begin() + payload_end);
    vector<uchar>::iterator pos = frame.begin();
    vector<uchar> aes_key = keys->confidentiality_key;
    int num_encrypted_bytes = 0;
    int num_not_encrypted_at_end = 0;

    bool ok = decrypt_TPL_AES_CBC_IV(t, frame, pos, aes_key, &num_encrypted_bytes, &num_not_encrypted_at_end);
    if (!ok) return false;

    *content = frame;
    return true;
}

string FieldInfo::renderJson(Meter *m, DVEntry *dve)
{
    string s;

    string display_unit_s = unitToStringLowerCase(displayUnit());
    string field_name = generateFieldNameNoUnit(m, dve);

    if (nonNumericQuantity(xuantity()))
    {
        string v = m->getStringValue(this);
        if (v == "null")
        {
            // Yes, right now a meter cannot send a string value "something":"null" it will
            // be translated into "something":null in the json, indicating that there is no value.
            // This should not be a problem for now. Lets deal with it when a meter decides to send "null"
            // as its version string for example.
            s += "\""+field_name+"\":null";
        }
        else
        {
            // Normally the string values are quoted in json. TODO quote the value properly.
            // A well crafted meter could send a version string with " and break the json format.
            s += "\""+field_name+"\":\""+v+"\"";
        }
    }
    else
    {
        string key = "\""+field_name+"_"+display_unit_s+"\":";
        if (displayUnit() == Unit::DateLT)
        {
            double t = m->getNumericValue(field_name, Unit::DateLT);
            if (isnan(t)) s += key + "null";
            else s += key+"\""+strdate(t)+"\"";
        }
        else if (displayUnit() == Unit::DateTimeLT)
        {
            double t = m->getNumericValue(field_name, Unit::DateTimeLT);
            if (isnan(t)) s+= key + "null";
            else s += key+"\""+strdatetime(t)+"\"";
        }
        else if (displayUnit() == Unit::DateTimeUTC)
        {
            double t = m->getNumericValue(field_name, Unit::DateTimeUTC);
            if (isnan(t)) s += key + "null";
            else s += key+"\""+strTimestampUTC(t)+"\"";
        }
        else
        {
            // All numeric values.
            s += key+valueToString(m->getNumericValue(field_name, displayUnit()), displayUnit(), decimals());
        }
    }

    return s;
}

void FieldInfo::insertNumericValueIntoDoc(string vname, Meter *m, DVEntry *dve, XMQDoc *doc, XMQNode *telegram, XMQNode *details_fields, XMQNode *structured)
{
    string display_unit_s = unitToStringLowerCase(displayUnit());
    string field_name = generateFieldNameNoUnit(m, dve);

    if (nonNumericQuantity(xuantity()))
    {
        // Should we even get here? A numerical value cannot be text right?
        string v = m->getStringValue(this);
        if (v == "null")
        {
            // Yes, right now a meter cannot send a string value "something":"null" it will
            // be translated into "something":null in the json, indicating that there is no value.
            // This should not be a problem for now. Lets deal with it when a meter decides to send "null"
            // as its version string for example.
            xmqAddKeyValue(doc, telegram, field_name.c_str(), "null", NS_PARENT);
        }
        else
        {
            // Normally the string values are quoted in json. TODO quote the value properly.
            // A well crafted meter could send a version string with " and break the json format.
            xmqAddKeyValue(doc, telegram, field_name.c_str(), v.c_str(), NS_PARENT);
        }
    }
    else
    {
        string key = field_name+"_"+display_unit_s;
        string val = "";

        if (displayUnit() == Unit::DateLT)
        {
            double t = m->getNumericValue(field_name, Unit::DateLT);
            if (isnan(t)) val = "null";
            else val = strdate(t);
        }
        else if (displayUnit() == Unit::DateTimeLT)
        {
            double t = m->getNumericValue(field_name, Unit::DateTimeLT);
            if (isnan(t)) val = "null";
            else val = strdatetime(t);
        }
        else if (displayUnit() == Unit::DateTimeUTC)
        {
            double t = m->getNumericValue(field_name, Unit::DateTimeUTC);
            if (isnan(t)) val = "null";
            else val = strTimestampUTC(t);
        }
        else
        {
            // All numeric values.
            val = valueToString(m->getNumericValue(field_name, displayUnit()), displayUnit(), decimals());
        }
        xmqAddKeyValue(doc, telegram, key.c_str(), val.c_str(), NS_PARENT);
        if (deprecatedBy().length() > 0)
        {
            string k = key+"_deprecated_by";
            xmqAddKeyValue(doc, telegram, k.c_str(), deprecatedBy().c_str(), NS_PARENT);
        }
        if (details_fields)
        {
            XMQNode *info = NULL;
            xmqAddElementOut(doc, details_fields, key.c_str(), NS_PARENT, &info);
            xmqAddKeyValue(doc, info, "quantity", toString(xuantity()), NS_PARENT);
            xmqAddKeyValue(doc, info, "unit", display_unit_s.c_str(), NS_PARENT);
            xmqAddKeyValue(doc, info, "change", toString(getChange()), NS_PARENT);
            xmqAddKeyValue(doc, info, "info", help().c_str(), NS_PARENT);
            if (deprecatedBy().length() > 0)
            {
                xmqAddKeyValue(doc, info, "deprecated_by", deprecatedBy().c_str(), NS_PARENT);
            }
        }
    }
}

void FieldInfo::insertStringValueIntoDoc(const string &vname, const string &value, Meter *m, Telegram *t, DVEntry *dve, XMQDoc *doc, XMQNode *telegram, XMQNode *details_fields, XMQNode *structured)
{
    if (this->printProperties().hasSTATUS())
    {
        string in = m->getStatusFlags(this);
        if (t->decoding_errors != "")
        {
            in = joinStatusOKStrings(in, t->decoding_errors);
        }
        xmqAddKeyValueWithAttrs(doc, telegram, vname.c_str(), in.c_str(), NS_PARENT,
                                XMQ_ATTRS( { "S", "" } )); // S marks this as a json string.
    }
    else
    {
        if (value == "null")
        {
            // The string "null" translates to actual json null.
            xmqAddKeyValue(doc, telegram, vname.c_str(), "null", NS_PARENT);
        }
        else
        {
            xmqAddKeyValueWithAttrs(doc, telegram, vname.c_str(), value.c_str(), NS_PARENT,
                                    XMQ_ATTRS( { "S", "" } )); // S marks this as a json string.
        }
    }

    if (this->xuantity() == Quantity::Flags && structured)
    {
        string vname_flags = vname+"_flags";
        XMQNode *status_object = NULL;
        xmqAddElementOut(doc, structured, vname_flags.c_str(), NS_PARENT, &status_object);
        for (auto &member : m->getStatusObjectMembers(this, t))
        {
            xmqAddKeyValue(doc, status_object, member.first.c_str(), member.second ? "true" : "false", NS_PARENT);
        }

        // Sibling to status_flags: the bits that were set in the input value but have no
        // map entry, per BitToString lookup rule name. Always present; a rule reports 0
        // when all of its set bits are mapped.
        string vname_unknowns = vname+"_lookups_unknowns";
        XMQNode *unknowns_object = NULL;
        xmqAddElementOut(doc, structured, vname_unknowns.c_str(), NS_PARENT, &unknowns_object);
        for (auto &kv : m->getStatusLookupUnknowns(this, t))
        {
            xmqAddKeyValue(doc, unknowns_object, kv.first.c_str(), to_string(kv.second).c_str(), NS_PARENT);
        }
    }
    if (deprecatedBy().length() > 0)
    {
        string k = vname+"_deprecated_by";
        xmqAddKeyValue(doc, telegram, k.c_str(), deprecatedBy().c_str(), NS_PARENT);
    }
    if (details_fields)
    {
        XMQNode *info = NULL;
        xmqAddElementOut(doc, details_fields, vname.c_str(), NS_PARENT, &info);
        xmqAddKeyValue(doc, info, "quantity", toString(xuantity()), NS_PARENT);
        xmqAddKeyValue(doc, info, "info", this->help().c_str(), NS_PARENT);
        if (deprecatedBy().length() > 0)
        {
            xmqAddKeyValue(doc, info, "deprecated_by", deprecatedBy().c_str(), NS_PARENT);
        }
        // For Flags quantity fields (STATUS and INJECT_INTO_STATUS) list all the
        // possible flag names. Only reported when non-empty.
        if (this->xuantity() == Quantity::Flags)
        {
            auto fl = m->getFieldFlags(this);
            if (fl.size() > 0)
            {
                XMQNode *flags_array = NULL;
                xmqAddElementWithAttrsOut(doc, info, "flags", NS_PARENT,
                                          XMQ_ATTRS( { "A", "" } ), &flags_array);
                for (string s : fl)
                {
                    xmqAddKeyValue(doc, flags_array, "", s.c_str(), NS_PARENT);
                }
            }
        }
    }
}

void MeterCommonImplementation::createMeterEnv(string id,
                                               vector<string> *envs,
                                               vector<string> *extra_constant_fields)
{
    envs->push_back(string("METER_ID="+id));
    envs->push_back(string("METER_NAME=")+name());
    envs->push_back(string("METER_TYPE=")+driverName().str());
    envs->push_back(string("METER_DRIVER=")+driver_info_->getDynamicSource());

    // If the configuration has supplied json_address=Roodroad 123
    // then the env variable METER_address will available and have the content "Roodroad 123"
    for (string add_json : meterExtraConstantFields())
    {
        envs->push_back(string("METER_")+add_json);
    }
    for (string extra_field : *extra_constant_fields)
    {
        envs->push_back(string("METER_")+extra_field);
    }
}

void MeterCommonImplementation::printMeter(Telegram *t,
                                           string *human_readable,
                                           string *fields,
                                           char separator,
                                           vector<string> *envs,
                                           vector<string> *extra_constant_fields,
                                           vector<string> *selected_fields,
                                           XMQDoc *doc)
{
    bool new_fields_detected = t->meter->detectedNewFields();
    string id = "";
    if (t->addresses.size() > 0)
    {
        // Normally the id is just the number, but sometimes a meter
        // needs to be discerned with the full mvt as well. The identity mode sets this.
        // Only use the highest level id, at the end of the found addresses, this is
        // makes us pick the tpl id over the dll id.
        id = build_id(t->addresses.back(), identityMode());
    }
    // Now find the media for the highest level media type, pick tpl media over dll media.
    string media;
    if (driverInfo()->mediaType() != "")
    {
        media = driverInfo()->mediaType();
    }
    else if (t->tpl_id_found)
    {
        media = mediaTypeJSON(t->tpl_type, t->tpl_mfct);
    }
    else if (t->ell_id_found)
    {
        media = mediaTypeJSON(t->ell_type, t->ell_mfct);
    }
    else
    {
        media = mediaTypeJSON(t->dll_type, t->dll_mfct);
    }

    *human_readable = concatFields(this, t, '\t', field_infos_, true, selected_fields, extra_constant_fields);
    *fields = concatFields(this, t, separator, field_infos_, false, selected_fields, extra_constant_fields);

    buildOutputDoc(doc, id, media, t, field_infos_, extra_constant_fields, new_fields_detected);

    createMeterEnv(id, envs, extra_constant_fields);

    string json = docToString(doc, XMQ_CONTENT_JSON, false);

    envs->push_back(string("METER_JSON=")+json);
    envs->push_back(string("METER_DRIVER=")+driverInfo()->getDynamicSource());
    envs->push_back(string("METER_MEDIA=")+media);
    envs->push_back(string("METER_TIMESTAMP=")+datetimeOfUpdateRobot());
    envs->push_back(string("METER_TIMESTAMP_UTC=")+datetimeOfUpdateRobot());
    envs->push_back(string("METER_TIMESTAMP_UT=")+unixTimestampOfUpdate());
    envs->push_back(string("METER_TIMESTAMP_LT=")+datetimeOfUpdateHumanReadable());

    for (FieldInfo& fi : field_infos_)
    {
        if (fi.printProperties().hasHIDE()) continue;

        string display_unit_s = unitToStringUpperCase(fi.displayUnit());
        string var = fi.vname();
        std::transform(var.begin(), var.end(), var.begin(), ::toupper);
        if (nonNumericQuantity(fi.xuantity()))
        {
            string envvar = "METER_"+var+"="+getStringValue(&fi);
            envs->push_back(envvar);
        }
        else
        {
            string envvar = "METER_"+var+"_"+display_unit_s+"="+valueToString(getNumericValue(&fi, fi.displayUnit()), fi.displayUnit(), fi.decimals());
            envs->push_back(envvar);
        }
    }

    if (t->about.device != "")
    {
        envs->push_back(string("METER_DEVICE=")+t->about.device);
        if (t->about.hasRssi())
        {
            envs->push_back(string("METER_RSSI_DBM=")+to_string(t->about.rssi_dbm));
        }
    }

}

void MeterCommonImplementation::setExpectedTPLSecurityMode(TPLSecurityMode tsm)
{
    expected_tpl_sec_mode_ = tsm;
}

void MeterCommonImplementation::setExpectedELLSecurityMode(ELLSecurityMode dsm)
{
    expected_ell_sec_mode_ = dsm;
}

TPLSecurityMode MeterCommonImplementation::expectedTPLSecurityMode()
{
    return expected_tpl_sec_mode_;
}

ELLSecurityMode MeterCommonImplementation::expectedELLSecurityMode()
{
    return expected_ell_sec_mode_;
}

// Find all loaded drivers and all not yet loaded builtin drivers that detect this mvt.
// The candidates are sorted with the best first: an exact mvt before a wildcard mvt,
// then alphabetically.
static vector<string> findDriverCandidates(int manufacturer, int version, int type)
{
    map<string,int> ranks;
    for (DriverInfo *p : allDrivers())
    {
        int rank = p->detectRank(manufacturer, version, type);
        if (rank >= 0) ranks[p->name().str()] = rank;
    }
    findBuiltinDrivers(manufacturer, version, type, &ranks);

    vector<pair<int,string>> sorted;
    for (auto &p : ranks) sorted.push_back({ p.second, p.first });
    sort(sorted.begin(), sorted.end());

    vector<string> candidates;
    for (auto &p : sorted) candidates.push_back(p.second);
    return candidates;
}

void detectMeterDrivers(int manufacturer, int version, int type, vector<string> *drivers)
{
    for (const string &name : findDriverCandidates(manufacturer, version, type))
    {
        if (find(drivers->begin(), drivers->end(), name) == drivers->end()) drivers->push_back(name);
    }
}

bool isMeterDriverReasonableForMedia(string driver_name, int media)
{
    if (media == 0x37) return false;  // Skip converter meter side since they do not give any useful information.

    for (DriverInfo *p : allDrivers())
    {
        if (p->name().str() == driver_name && p->isValidMedia(media))
        {
            return true;
        }
    }

    return false;
}

DriverInfo driver_unknown_;

DriverInfo pickMeterDriver(Telegram *t)
{
    // A match on the dll mvt trumps a match on the tpl mvt.
    // If several drivers match on the same level, an exact mvt beats a wildcard mvt,
    // then pick the first one alphabetically.
    vector<string> candidates = findDriverCandidates(t->dll_mfct, t->dll_version, t->dll_type);
    if (candidates.empty() && t->tpl_id_found)
    {
        candidates = findDriverCandidates(t->tpl_mfct, t->tpl_version, t->tpl_type);
    }
    if (candidates.empty()) return driver_unknown_;

    const string &name = candidates.front();
    DriverInfo *di = lookupDriver(name);
    if (di == NULL && loadBuiltinDriver(name))
    {
        di = lookupDriver(name);
    }
    if (di == NULL) return driver_unknown_;

    return *di;
}

shared_ptr<Meter> createMeter(MeterInfo *mi)
{
    const char *keymsg = (mi->key[0] == 0) ? "not-encrypted" : "encrypted";

    DriverInfo *di = lookupDriver(mi->driver_name.str());

    assert(di != NULL);

    shared_ptr<Meter> newm = di->construct(*mi);
    for (string &j : mi->extra_calculated_fields)
    {
        newm->addExtraCalculatedField(j);
    }
    newm->setPollInterval(mi->poll_interval);
    if (mi->selected_fields.size() > 0)
    {
        newm->setSelectedFields(mi->selected_fields);
    }
    else
    {
        newm->setSelectedFields(di->defaultFields());
    }
    verbose("(meter) created %s %s %s %s\n",
            mi->name.c_str(),
            di->name().str().c_str(),
            AddressExpression::concat(mi->address_expressions).c_str(),
            keymsg);
    return newm;
}

shared_ptr<Meter> createMeterForAddress(Address &address, const string &key, const string &driver_name)
{
    if (!lookupDriverInfo(driver_name)) return NULL;

    MeterInfo mi;
    mi.key = key;
    mi.address_expressions.push_back(AddressExpression(address));
    mi.driver_name = DriverName(driver_name);
    mi.poll_interval = 1000*1000*1000;  // Fake a high value to silence warning about poll interval.
    return createMeter(&mi);
}

bool is_driver_and_extras(const string& t, DriverName *out_driver_name, string *out_extras)
{
    // piigth(jump=foo)
    // multical21
    DriverInfo di;
    size_t ps = t.find('(');
    size_t pe = t.find(')');

    size_t te = 0; // Position after type end.

    bool found_parentheses = (ps != string::npos && pe != string::npos);

    if (!found_parentheses)
    {
        if (lookupDriverInfo(t, &di))
        {
            *out_driver_name = di.name();
            // We found a registered driver.
            *out_extras = "";
            return true;
        }
        else
        {
            errorAndExit(EXIT_DRIVER_ERROR, "No such driver %s %s\n", t.c_str(), removedDriverExplanation(t).c_str());
        }
        *out_extras = "";
        return true;
    }

    // Parentheses must be last.
    if (! (ps > 0 && ps < pe && pe == t.length()-1)) return false;
    te = ps;

    string type = t.substr(0, te);

    bool found = lookupDriverInfo(type, &di);

    if (found)
    {
        *out_driver_name = di.name();
    }
    else
    {
        errorAndExit(EXIT_DRIVER_ERROR, "No such driver %s %s\n", type.c_str(), removedDriverExplanation(type).c_str());
    }

    string extras = t.substr(ps+1, pe-ps-1);
    *out_extras = extras;

    return true;
}

string MeterInfo::str()
{
    string r;
    r += driver_name.str();
    if (extras != "")
    {
        r += "("+extras+")";
    }
    r += ":";
    if (bus != "") r += bus+":";
    if (bps != 0) r += to_string(bps)+":";
    if (!link_modes.empty()) r += link_modes.hr()+":";
    if (r.size() > 0) r.pop_back();

    return r;
}

bool MeterInfo::parse(string n, string d, string aes, string k)
{
    clear();

    name = n;
    address_expressions = splitAddressExpressions(aes);
    key = k;
    bool driverextras_checked = false;
    bool bus_checked = false;
    bool bps_checked = false;
    bool link_modes_checked = false;

    // The : colon is forbidden inside the parts.
    vector<string> parts = splitString(d, ':');

    // Example piigth:MAIN:2400 // it is an mbus meter.
    //         c5isf:MAIN:2400:mbus // attached to mbus instead of t1
    //         multical21:c1
    //         telco:BUS2:c2
    //         @iperl:t1
    // driver ( extras ) : bus_alias : bps : linkmodes

    for (auto& p : parts)
    {
        if (!driverextras_checked && is_driver_and_extras(p, &driver_name, &extras))
        {
            driverextras_checked = true;
        }
        else if (!bus_checked && isValidAlias(p) && !isValidBps(p) && !isValidLinkModes(p))
        {
            driverextras_checked = true;
            bus_checked = true;
            bus = p;
        }
        else if (!bps_checked && isValidBps(p) && !isValidLinkModes(p))
        {
            driverextras_checked = true;
            bus_checked = true;
            bps_checked = true;
            bps = atoi(p.c_str());
        }
        else if (!link_modes_checked && isValidLinkModes(p))
        {
            driverextras_checked = true;
            bus_checked = true;
            bps_checked = true;
            link_modes_checked = true;
            link_modes = parseLinkModes(p);
        }
        else
        {
            // Unknown part....
            return false;
        }
    }

    if (!link_modes_checked)
    {
        // No explicit link mode set, set to the default link modes
        // that the meter can transmit on.
        // link_modes = toMeterLinkModeSet(driver);
    }

    return true;
}

bool MeterInfo::usesPolling()
{
    return link_modes.has(LinkMode::MBUS) ||
        link_modes.has(LinkMode::C2) ||
        link_modes.has(LinkMode::T2) ||
        link_modes.has(LinkMode::S2);
}

bool isValidKey(const string& key, MeterInfo &mi)
{
    if (key.length() == 0) return true;
    if (key == "NOKEY") {
        return true;
    }
    if (
        mi.driver_name.str() == "izar" ||
        mi.driver_name.str() == "izarv2" ||
        mi.driver_name.str() == "hydrus"
    )
    {
        // These meters can either be OMS compatible 128 bit key (32 hex).
        // Or using an older proprietary encryption with 64 bit keys (16 hex)
        if (key.length() != 16 && key.length() != 32) return false;
    }
    else
    {
        // Deprecated DES length for key.
        if (key.length() == 16) return true;
        // Otherwise OMS compliant meters must have 128 bit AES keys (32 hex).
        if (key.length() != 32) return false;
    }
    vector<uchar> tmp;
    return hex2bin(key, &tmp);
}

void FieldInfo::performExtraction(Meter *m, Telegram *t, DVEntry *dve)
{
    if (nonNumericQuantity(xuantity_))
    {
        // Extract a string.
        extractString(m, t, dve);
    }
    else if (hasFormula())
    {
        double value = formula_->calculate(displayUnit(), dve, m);
        m->setNumericValue(this, dve, displayUnit(), value);
    }
    else
    {
        // Extract a numeric.
        extractNumeric(m, t, dve);
    }
}

void FieldInfo::performCalculation(Meter *m)
{
    assert(hasFormula());

    double value = formula_->calculate(displayUnit());
    m->setNumericValue(this, NULL, displayUnit(), value);
}

bool FieldInfo::hasMatcher()
{
    return matcher_.active == true;
}

bool FieldInfo::hasFormula()
{
    return formula_ != NULL;
}

bool FieldInfo::hasIXML()
{
    return ixml_grammar_.get() != NULL;
}

bool FieldInfo::matches(DVEntry *dve)
{
    return matcher_.matches(*dve);
}

string FieldInfo::str()
{
    string decimals;
    if (decimals_ != DEFAULT_DECIMALS) decimals = tostrprintf(" decimals=%d", decimals_);
    return tostrprintf("%d %s_%s (%s) %s%s [%s] \"%s\"",
                       index_,
                       vname_.c_str(),
                       unitToStringLowerCase(display_unit_).c_str(),
                       toString(xuantity_),
                       toString(vif_scaling_),
                       decimals.c_str(),
                       matcher_.str().c_str(),
                       help_.c_str());
}

void FieldInfo::useIXML(const string& ixml)
{
    XMQDoc *g = NULL;
    XMQStatus rc = xmqNewDoc(&g);
    assert(rc == XMQ_OK);
    bool b = xmqParseBufferWithType(g, ixml.c_str(), NULL, NULL, XMQ_CONTENT_IXML, 0) == XMQ_OK;
    if (!b) {
        warning("(field) field %s failed to parse ixml grammar:\n--------------\n %s\n--------------\n", vname().c_str(), ixml.c_str());
        xmqFreeDoc(g);
        return;
    }
    ixml_grammar_ = shared_ptr<XMQDoc>(g, [](XMQDoc* d) { if (d) xmqFreeDoc(d); } );
}

DriverName MeterInfo::driverName()
{
    return driver_name;
}

bool FieldInfo::extractNumeric(Meter *m, Telegram *t, DVEntry *dve)
{
    bool found = false;
    string key = matcher_.dif_vif_key.str();

    if (dve == NULL)
    {
        if (key == "")
        {
            // Search for key.
            bool ok = findKeyWithNr(matcher_.measurement_type,
                                    matcher_.vif_range,
                                    matcher_.storage_nr_from.uint64Value(),
                                    matcher_.tariff_nr_from.intValue(),
                                    matcher_.index_nr.intValue(),
                                    &key,
                                    &t->dv_entries);
            // No entry was found.
            if (!ok) return false;
        }
        // No entry with this key was found.
        if (t->dv_entries.count(key) == 0) return false;
        dve = &t->dv_entries[key].second;
    }
    assert(dve != NULL);
    assert(key == "" || dve->dif_vif_key.str() == key);

    string field_name;
    if (isDebugEnabled())
    {
        field_name = generateFieldNameWithUnit(m, dve);
    }

    double extracted_double_value = NAN;

    // Normally the vif describes the scale factor (Auto). This can be disabled (None).
    bool auto_vif_scaling = vifScaling() == VifScaling::Auto;
    // Normally the data value is signed (Signed) but this can be override (Unsigned).
    bool force_unsigned = difSignedness() == DifSignedness::Unsigned;

    if (dve->extractDouble(&extracted_double_value, auto_vif_scaling, force_unsigned))
    {
        Unit decoded_unit = displayUnit();
        if (matcher_.vif_range == VIFRange::DateTime)
        {
            struct tm datetime;
            if (dve->extractDate(&datetime))
            {
                time_t tmp = mktime(&datetime);
                extracted_double_value = tmp;
            }
            else if (dve->isTypeM())
            {
                // A relative Type M date/time, extractDouble already gave its duration in seconds.
                decoded_unit = Unit::Second;
            }
            else
            {
                extracted_double_value = NAN;
            }
        }
        else if (matcher_.vif_range == VIFRange::Date)
        {
            struct tm date;
            if (dve->extractDate(&date))
            {
                time_t tmp = mktime(&date);
                extracted_double_value = tmp;
            }
            else
            {
                extracted_double_value = NAN;
            }
        }
        else if (matcher_.vif_range == VIFRange::AnyEnergyVIF ||
                 matcher_.vif_range == VIFRange::AnyVolumeVIF ||
                 matcher_.vif_range == VIFRange::AnyPowerVIF)
        {
            // Find the actual unit used in the telegram.
            decoded_unit = toDefaultUnit(dve->vif);
        }
        else if (matcher_.vif_range != VIFRange::Any &&
                 matcher_.vif_range != VIFRange::None)
        {
            // Pick the default unit for this range.
            decoded_unit = toDefaultUnit(matcher_.vif_range);
        }

        // Normally the vif unit is used. But for mfct specific vifs, we can override/force the vif unit.
        Unit override_vif_unit = overrideVifUnit();

        if (override_vif_unit != Unit::Unknown)
        {
            decoded_unit = override_vif_unit;
        }

        debug("(meter) %s %s decoded %s default %s value %g (scale %g)\n",
              toString(matcher_.vif_range),
              field_name.c_str(),
              unitToStringLowerCase(decoded_unit).c_str(),
              unitToStringLowerCase(display_unit_).c_str(),
              extracted_double_value,
              scale());

        if (scale() != 1.0)
        {
            // Hardcoded scale factor for this field used for manufacturer specific values without vif units.
            extracted_double_value *= scale();
        }
        if (overrideConversion(decoded_unit, display_unit_))
        {
            // Special case! Transform the decoded unit into the display unit. I.e. kwh was replaced with kvarh.
            decoded_unit = display_unit_;
        }
        if (!canConvert(decoded_unit, display_unit_))
        {
            // Eg an AnyEnergyVIF field displayed as kvarh receives MJ.
            warning("(meter) cannot convert %s to %s for field %s, value ignored.\n",
                    unitToStringLowerCase(decoded_unit).c_str(),
                    unitToStringLowerCase(display_unit_).c_str(),
                    vname().c_str());
            return false;
        }
        double final_value = convert(extracted_double_value, decoded_unit, display_unit_);
        if (hasNullValue() && final_value == nullValue())
        {
            final_value = NAN;
        }
        m->setNumericValue(this, dve, display_unit_, final_value);
        t->addMoreExplanation(dve->offset, renderJson(m, dve));
        found = true;
    }
    return found;
}

static string add_tpl_status(string existing_status, Meter *m, Telegram *t)
{
    string status = m->decodeTPLStatusByte(t->tpl_sts);
    t->addMoreExplanation(t->tpl_sts_offset, "(%s)", status.c_str());
    if (status != "OK")
    {
        if (existing_status != "OK")
        {
            // Join the statuses.
            if (existing_status != "")
            {
                existing_status += " ";
            }
            existing_status += status;
        }
        else
        {
            // Overwrite OK.
            existing_status = status;
        }
    }
    else
    {
        // No change to the existing_status
    }

    return existing_status;
}

bool FieldInfo::extractString(Meter *m, Telegram *t, DVEntry *dve)
{
    bool found = false;
    string key = matcher_.dif_vif_key.str();

    if (dve == NULL)
    {
        if (key == "")
        {
            if (!hasMatcher())
            {
                // There is no matcher, only use case is to capture JOIN_TPL_STATUS.
                if (print_properties_.hasINCLUDETPLSTATUS())
                {
                    string status = add_tpl_status("OK", m, t);
                    m->setStringValue(this, status, dve);
                    return true;
                }
            }
            else
            {
                // Search for key.
                bool ok = findKeyWithNr(matcher_.measurement_type,
                                        matcher_.vif_range,
                                        matcher_.storage_nr_from.uint64Value(),
                                        matcher_.tariff_nr_from.intValue(),
                                        matcher_.index_nr.intValue(),
                                        &key,
                                        &t->dv_entries);
                // No entry was found.
                if (!ok) {
                    // Nothing found, however check if capturing JOIN_TPL_STATUS.
                    if (print_properties_.hasINCLUDETPLSTATUS())
                    {
                        string status = add_tpl_status("OK", m, t);
                        m->setStringValue(this, status, dve);
                        return true;
                    }
                    return false;
                }
            }
        }
        // No entry with this key was found.
        if (t->dv_entries.count(key) == 0)
        {
            // Nothing found, however check if capturing JOIN_TPL_STATUS.
            if (print_properties_.hasINCLUDETPLSTATUS())
            {
                string status = add_tpl_status("OK", m, t);
                m->setStringValue(this, status, dve);
                return true;
            }
            return false;
        }
        dve = &t->dv_entries[key].second;
    }
    assert(dve != NULL);
    assert(key == "" || dve->dif_vif_key.str() == key);

    // Generate the json field name:
    string field_name = generateFieldNameNoUnit(m, dve);

    uint64_t extracted_bits {};
    if (lookup_.hasLookups() || (print_properties_.hasINCLUDETPLSTATUS()))
    {
        string translated_bits = "";
        // The field has lookups, or the print property JOIN_TPL_STATUS is set,
        // this means that we should create a string.
        if (lookup_.hasLookups() && dve->extractLong(&extracted_bits))
        {
            translated_bits = lookup().translate(extracted_bits);
            m->setFieldBits(this, extracted_bits, dve);
            found = true;
        }

        if (print_properties_.hasINCLUDETPLSTATUS())
        {
            translated_bits = add_tpl_status(translated_bits, m, t);
        }

        if (found)
        {
            m->setStringValue(this, translated_bits, dve);
            t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        }
    }
    else if (matcher_.vif_range == VIFRange::DateTime)
    {
        struct tm datetime;
        string extracted_device_date_time;
        if (dve->extractDate(&datetime))
        {
            if (dve->value.size() == 12)
            {
                // A long date time sec + timezone field. TODO add timezone data.
                extracted_device_date_time = strdatetimesec(&datetime);
            }
            else
            {
                extracted_device_date_time = strdatetime(&datetime);
            }
        }
        else
        {
            extracted_device_date_time = "";
        }
        m->setStringValue(this, extracted_device_date_time, dve);
        t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        found = true;
    }
    else if (matcher_.vif_range == VIFRange::Date)
    {
        struct tm date;
        string extracted_device_date;
        if (dve->extractDate(&date))
        {
            extracted_device_date = strdate(&date);
        }
        else
        {
            extracted_device_date = "";
        }
        m->setStringValue(this, extracted_device_date, dve);
        t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        found = true;
    }
    else if (readable_string_ == ReadableString::Unknown &&
             ((matcher_.vif_range == VIFRange::Manufacturer && (dve->dif_vif_key.dif() & 0xf) == 0x2) ||
              (matcher_.vif_range == VIFRange::Medium && (dve->dif_vif_key.dif() & 0xf) == 0x1)))
    {
        // The manufacturer (FD0A) and medium (FD09) are binary coded "as in fixed header",
        // ie a 16 bit manufacturer code (eg 0x145A = EBZ) and an 8 bit device type.
        // Some meters instead send them as text using a variable length dif, these are handled below.
        uint64_t v = 0;
        string extracted;
        if (dve->extractLong(&v))
        {
            if (matcher_.vif_range == VIFRange::Manufacturer) extracted = manufacturerFlag((int)v);
            else extracted = mediaTypeJSON((int)v, 0);
        }
        m->setStringValue(this, extracted, dve);
        t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        found = true;
    }
    else if (readable_string_ != ReadableString::Unknown ||
             matcher_.vif_range == VIFRange::EnhancedIdentification ||
             matcher_.vif_range == VIFRange::FabricationNo ||
             matcher_.vif_range == VIFRange::HardwareVersion ||
             matcher_.vif_range == VIFRange::FirmwareVersion ||
             matcher_.vif_range == VIFRange::Medium ||
             matcher_.vif_range == VIFRange::Manufacturer ||
             matcher_.vif_range == VIFRange::ModelVersion ||
             matcher_.vif_range == VIFRange::SoftwareVersion ||
             matcher_.vif_range == VIFRange::Customer ||
             matcher_.vif_range == VIFRange::Location ||
             matcher_.vif_range == VIFRange::SpecialSupplierInformation ||
             matcher_.vif_range == VIFRange::ParameterSet)
    {
        string extracted;
        if (readable_string_ == ReadableString::Reversed)
        {
            dve->extractReadableStringReversed(&extracted);
        }
        else
        {
            dve->extractReadableString(&extracted);
        }
        m->setStringValue(this, extracted, dve);
        t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        found = true;
    }
    else
    {
        string extracted;
        dve->extractHexString(&extracted);
        m->setStringValue(this, extracted, dve);
        if (!hasIXML()) t->addMoreExplanation(dve->offset, renderJsonText(m, dve));
        found = true;
    }
    return found;
}

const char *toString(VifScaling s)
{
    switch (s)
    {
    case VifScaling::Auto: return "Auto";
    case VifScaling::None: return "None";
    case VifScaling::Unknown: return "Unknown";
    }
    return "?";
}

VifScaling toVifScaling(const char *s)
{
    if (!s) return VifScaling::Unknown;
    if (!strcmp(s, "Auto")) return VifScaling::Auto;
    if (!strcmp(s, "None")) return VifScaling::None;
    if (!strcmp(s, "Unknown")) return VifScaling::Unknown;
    return VifScaling::Unknown;
}

const char *toString(DifSignedness s)
{
    switch (s)
    {
    case DifSignedness::Signed: return "Signed";
    case DifSignedness::Unsigned: return "Unsigned";
    case DifSignedness::Unknown: return "Unknown";
    }
    return "?";
}

DifSignedness toDifSignedness(const char *s)
{
    if (!s) return DifSignedness::Unknown;
    if (!strcmp(s, "Signed")) return DifSignedness::Signed;
    if (!strcmp(s, "Unsigned")) return DifSignedness::Unsigned;
    if (!strcmp(s, "Unknown")) return DifSignedness::Unknown;
    return DifSignedness::Unknown;
}

const char* toString(PrintProperty p)
{
    switch(p)
    {
    case PrintProperty::REQUIRED: return "REQUIRED";
    case PrintProperty::STATUS: return "STATUS";
    case PrintProperty::INCLUDE_TPL_STATUS: return "INCLUDE_TPL_STATUS";
    case PrintProperty::INJECT_INTO_STATUS: return "INJECT_INTO_STATUS";
    case PrintProperty::HIDE: return "HIDE";
    case PrintProperty::Unknown: return "Unknown";
    }

    return "Unknown";
}

PrintProperty toPrintProperty(const char *s)
{
    if (!strcmp(s, "REQUIRED")) return PrintProperty::REQUIRED;
    if (!strcmp(s, "STATUS")) return PrintProperty::STATUS;
    if (!strcmp(s, "INCLUDE_TPL_STATUS")) return PrintProperty::INCLUDE_TPL_STATUS;
    if (!strcmp(s, "INJECT_INTO_STATUS")) return PrintProperty::INJECT_INTO_STATUS;
    if (!strcmp(s, "HIDE")) return PrintProperty::HIDE;
    if (!strcmp(s, "Unknown")) return PrintProperty::Unknown;

    return PrintProperty::Unknown;
}

PrintProperties toPrintProperties(string s)
{
    auto fields = splitString(s, ',');

    int bits = 0;
    for (auto p : fields)
    {
        bits |= toPrintProperty(p.c_str());
    }

    return bits;
}

char available_meter_types_[2048];

const char *availableMeterTypes()
{
    if (available_meter_types_[0]) return available_meter_types_;

#define X(m,desc) if (MeterType::m != MeterType::AutoMeter && MeterType::m != MeterType::UnknownMeter) { \
        strcat(available_meter_types_, #m); strcat(available_meter_types_, "\n"); \
        assert(strlen(available_meter_types_) < 1024); }
LIST_OF_METER_TYPES
#undef X

    // Remove last ,
    available_meter_types_[strlen(available_meter_types_)-1] = 0;
    return available_meter_types_;
}

void MeterCommonImplementation::setMeterManager(MeterManager *mm)
{
    meter_manager_ = mm;
}

MeterManager *MeterCommonImplementation::meterManager()
{
    return meter_manager_;
}

vector<string> DriverInfo::sortedFlags()
{
    std::vector<std::string> sorted_flags;
    for (auto &p : flags_)
    {
        sorted_flags.push_back(p.first);
    }
    sort(sorted_flags.begin(), sorted_flags.end());
    return sorted_flags;
}
