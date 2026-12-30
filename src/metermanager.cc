/*
 Copyright (C) 2017-2024 Fredrik Öhrström (gpl-3.0-or-later)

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
#include"meters.h"
#include"meters_common_implementation.h"
#include"units.h"
#include"utils/doc.h"
#include"wmbus.h"
#include"wmbus_utils.h"

#include<assert.h>
#include<algorithm>
#include<chrono>
#include<cmath>
#include<limits>
#include<memory.h>
#include<numeric>
#include<stdexcept>
#include<time.h>

using namespace std;

struct MeterManagerImplementation : public MeterManager
{
private:
    bool is_daemon_ {};
    bool should_analyze_ {};
    int should_profile_ {};
    OutputFormat analyze_format_ {};
    string analyze_driver_;
    string analyze_key_;
    bool analyze_verbose_;
    vector<MeterInfo> meter_templates_;
    struct TemplateUpdates
    {
        bool received {};
        vector<bool> addresses;
    };
    vector<TemplateUpdates> template_updates_;
    // The meters are added by the receiving thread (when a template creates a meter)
    // while the timer thread polls them. Always take this lock when touching meters_,
    // and iterate over a snapshot so that the lock is not held during slow bus I/O.
    vector<shared_ptr<Meter>> meters_;
    RecursiveMutex meters_mutex_;
#define LOCK_METERS(where) WITH(meters_mutex_, meters_mutex, where)
    vector<function<bool(AboutTelegram&,vector<uchar>)>> telegram_listeners_;
    function<void(Telegram*t,Meter*)> on_meter_updated_;

public:
    void addMeterTemplate(MeterInfo &mi)
    {
        meter_templates_.push_back(mi);
        template_updates_.push_back({false, vector<bool>(mi.address_expressions.size(), false)});
    }

    // Return a copy of the meters, which can be iterated without holding the lock.
    vector<shared_ptr<Meter>> snapshot()
    {
        LOCK_METERS(snapshot);
        return meters_;
    }

    void addMeter(shared_ptr<Meter> meter)
    {
        LOCK_METERS(addMeter);
        meters_.push_back(meter);
        meter->setIndex(meters_.size());
        meter->onUpdate(on_meter_updated_);
        meter->setMeterManager(this);
    }

    Meter *lastAddedMeter()
    {
        LOCK_METERS(lastAddedMeter);
        return meters_.back().get();
    }

    void removeAllMeters()
    {
        LOCK_METERS(removeAllMeters);
        meters_.clear();
        for (auto &updates : template_updates_)
        {
            updates.received = false;
            fill(updates.addresses.begin(), updates.addresses.end(), false);
        }
    }

    void forEachMeter(std::function<void(Meter*)> cb)
    {
        for (auto &meter : snapshot())
        {
            cb(meter.get());
        }
    }

    bool allTemplatesUpdated()
    {
        LOCK_METERS(allTemplatesUpdated);
        for (size_t i = 0; i < meter_templates_.size(); ++i)
        {
            auto &updates = template_updates_[i];
            if (!updates.received) return false;
            auto &expressions = meter_templates_[i].address_expressions;
            for (size_t j = 0; j < expressions.size(); ++j)
            {
                auto &expression = expressions[j];
                // Wildcards cannot enumerate every meter; keep waiting for one match
                // per template, but require every explicitly listed meter address.
                if (!expression.has_wildcard && !expression.filter_out && !expression.required &&
                    !updates.addresses[j]) return false;
            }
        }
        return true;
    }

    bool hasAllMetersReceivedATelegram()
    {
        if (!allTemplatesUpdated()) return false;
        vector<shared_ptr<Meter>> meters = snapshot();

        for (auto &meter : meters)
        {
            if (meter->numUpdates() == 0) return false;
        }

        return true;
    }

    bool hasMeters()
    {
        LOCK_METERS(hasMeters);
        return meters_.size() != 0 || meter_templates_.size() != 0;
    }

    void warnForUnknownDriver(string name, Telegram *t)
    {
        int mfct = t->dll_mfct;
        int media = t->dll_type;
        int version = t->dll_version;
        uchar *id_b = t->dll_id_b;

        if (t->tpl_id_found)
        {
            mfct = t->tpl_mfct;
            media = t->tpl_type;
            version = t->tpl_version;
            id_b = t->tpl_id_b;
        }

        warning("(meter) %s: meter detection could not find driver for "
                "id: %02x%02x%02x%02x mfct: (%s) %s (0x%02x) type: %s (0x%02x) ver: 0x%02x\n",
                name.c_str(),
                id_b[3], id_b[2], id_b[1], id_b[0],
                manufacturerFlag(mfct).c_str(),
                manufacturer(mfct).c_str(),
                mfct,
                mediaType(media, mfct).c_str(), media,
                version);


        warning("(meter) please consider opening an issue at https://github.com/wmbusmeters/wmbusmeters/\n");
        warning("(meter) to add support for this unknown mfct,media,version combination\n");
    }

    bool handleTelegram(AboutTelegram &about, vector<uchar> input_frame, bool simulated)
    {
        if (should_analyze_)
        {
            analyzeTelegram(about, input_frame, simulated);
            return true;
        }

        bool handled = false;
        bool exact_id_match = false;
        string verbose_info;

        vector<Address> addresses;
        for (auto &m : snapshot())
        {
            bool h = m->handleTelegram(about, input_frame, simulated, &addresses, &exact_id_match);
            if (h) handled = true;
        }

        // If not properly handled, and there was no exact id match.
        // then lets check if there is a template that can create a meter for it.
        if (!handled && !exact_id_match)
        {
            debug("(meter) no meter handled %s checking %zu templates.\n",
                    Address::concat(addresses).c_str(), meter_templates_.size());
            // Not handled, maybe we have a template to create a new meter instance for this telegram?
            Telegram t;
            t.about = about;
            bool ok = t.parseHeader(input_frame);
            if (simulated) t.markAsSimulated();

            if (ok)
            {
                for (size_t template_index = 0; template_index < meter_templates_.size(); ++template_index)
                {
                    auto &mi = meter_templates_[template_index];
                    if (MeterCommonImplementation::isTelegramForMeter(&t, NULL, &mi))
                    {
                        // We found a match, make a copy of the meter info.
                        MeterInfo meter_info = mi;
                        // Append the identity to the address expressions.
                        // The identity is by default the highest level id found.
                        // I.e. often the tpl_id. This is the last element in t->addresses.
                        //
                        // When instantiating a meter from a template we
                        // make sure the meter triggers exactly on this identity.
                        // So we append the identity to the address expressions.
                        //
                        // E.g. if the template address expression is 12*.M=PII and the meter
                        // 12345678 is received then the meters address expressions
                        // will be: 12*.M=PII,12345678
                        //
                        // The default type of identity can be changed.
                        // identitymode=id
                        // identitymode=id-mfct
                        // identitymode=full
                        // identitymode=none
                        AddressExpression identity_expression;
                        AddressExpression::appendIdentity(mi.identity_mode,
                                                          &identity_expression,
                                                          t.addresses,
                                                          meter_info.address_expressions);

                        if (meter_info.driverName().str() == "auto")
                        {
                            // Look up the proper meter driver!
                            DriverInfo di = pickMeterDriver(&t);
                            if (di.name().str() == "")
                            {
                                if (should_analyze_ == false)
                                {
                                    // We are not analyzing, so warn here.
                                    warnForUnknownDriver(mi.name, &t);
                                }
                            }
                            else
                            {
                                meter_info.driver_name = di.name();
                            }
                        }
                        // Now build a meter object with for this exact id.
                        auto meter = createMeter(&meter_info);
                        // Record successful updates before the application's oneshot check.
                        meter->onUpdate([this, template_index](Telegram *telegram, Meter *) {
                            LOCK_METERS(recordUpdate);
                            auto &updates = template_updates_[template_index];
                            updates.received = true;
                            auto &expressions = meter_templates_[template_index].address_expressions;
                            for (size_t i = 0; i < expressions.size(); ++i)
                            {
                                for (auto &address : telegram->addresses)
                                {
                                    if (expressions[i].match(address.id, address.mfct,
                                                             address.version, address.type))
                                    {
                                        updates.addresses[i] = true;
                                    }
                                }
                            }
                        });
                        addMeter(meter);
                        verbose("(meter) used meter template %s %s %s to match %s\n",
                                mi.name.c_str(),
                                AddressExpression::concat(mi.address_expressions).c_str(),
                                mi.driverName().str().c_str(),
                                Address::concat(t.addresses).c_str());

                        if (is_daemon_)
                        {
                            string mi_idsc = AddressExpression::concat(mi.address_expressions);
                            notice("(wmbusmeters) started meter %d (%s %s %s) identity mode: %s %s\n",
                                   meter->index(),
                                   mi.name.c_str(),
                                   mi_idsc.c_str(),
                                   mi.driverName().str().c_str(),
                                   toString(mi.identity_mode),
                                   identity_expression.str().c_str());
                        }
                        else
                        {
                            verbose("(meter) started meter %d (%s %s %s) identity mode: %s %s\n",
                                    meter->index(),
                                    mi.name.c_str(),
                                    AddressExpression::concat(mi.address_expressions).c_str(),
                                    mi.driverName().str().c_str(),
                                    toString(mi.identity_mode),
                                    identity_expression.str().c_str());
                        }

                        bool match = false;
                        bool h = meter->handleTelegram(about, input_frame, simulated, &addresses, &match);
                        if (!match)
                        {
                            string aesc = AddressExpression::concat(meter->addressExpressions());
                            // Oups, we added a new meter object tailored for this telegram
                            // but it still did not match! This is probably an error in wmbusmeters!
                            warning("(meter) newly created meter (%s %s %s) did not match telegram! "
                                    "Please open an issue at https://github.com/wmbusmeters/wmbusmeters/\n",
                                    meter->name().c_str(), aesc.c_str(), meter->driverName().str().c_str());
                        }
                        else if (!h)
                        {
                            string aesc = AddressExpression::concat(meter->addressExpressions());
                            // Oups, we added a new meter object tailored for this telegram
                            // but it still did not handle it! This can happen if the wrong
                            // decryption key was used.
                            warning("(meter) newly created meter (%s %s %s) did not handle telegram!\n",
                                    meter->name().c_str(), aesc.c_str(), meter->driverName().str().c_str());
                        }
                        else
                        {
                            handled = true;
                        }
                    }
                }
            }
        }
        if (!handled && !exact_id_match && about.extract_depth < 4)
        {
            Telegram t;
            t.about = about;
            if (t.parseHeader(input_frame))
            {
                DriverInfo di = pickMeterDriver(&t);
                if (di.name().str() != "" && di.hasExtractAsTelegram())
                {
                    // Tell the listeners about the outer telegram before the inner telegram is extracted.
                    // Only the inner telegram is logged for replay, otherwise a replay would see it twice.
                    AboutTelegram outer_about = about;
                    outer_about.suppress_replay_log = true;
                    for (auto f : telegram_listeners_)
                    {
                        f(outer_about, input_frame);
                    }

                    MeterInfo mi;
                    mi.name = di.name().str();
                    mi.driver_name = di.name();
                    AddressExpression ae;
                    ae.id = "*";
                    mi.address_expressions.push_back(ae);
                    auto extractor = createMeter(&mi);
                    extractor->setMeterManager(this);
                    AboutTelegram ext_about = about;
                    ext_about.suppress_replay_log = true;
                    ext_about.replay_logged = false;
                    vector<Address> ext_addresses;
                    bool ext_match = false;
                    bool ext_handled = extractor->handleTelegram(ext_about, input_frame, simulated, &ext_addresses, &ext_match);
                    // The listeners have already been invoked, do not fall through to them.
                    return ext_match && ext_handled;
                }
            }
        }
        for (auto f : telegram_listeners_)
        {
            f(about, input_frame);
        }
        if (!handled)
        {
            verbose("(wmbus) telegram from %s ignored by all configured meters!\n", "TODO");
        }
        return handled;
    }

    void onTelegram(function<bool(AboutTelegram &about, vector<uchar>)> cb)
    {
        telegram_listeners_.push_back(cb);
    }

    void whenMeterUpdated(std::function<void(Telegram*t,Meter*)> cb)
    {
        on_meter_updated_ = cb;
    }

    void pollMeters(shared_ptr<BusManager> bus)
    {
        for (auto &m : snapshot())
        {
            m->poll(bus);
        }
    }

    void analyzeEnabled(bool b, OutputFormat f, string force_driver, string key, bool verbose, int profile)
    {
        should_analyze_ = b;
        should_profile_ = profile;
        analyze_format_ = f;
        if (force_driver != "auto")
        {
            analyze_driver_ = force_driver;
        }
        analyze_key_ = key;
        analyze_verbose_ = verbose;
    }

    string findBestNewStyleDriver(Address &address,
                                  int *best_length,
                                  int *best_understood,
                                  Telegram &t,
                                  AboutTelegram &about,
                                  vector<uchar> &input_frame,
                                  bool simulated,
                                  string only)
    {
        string best_driver = "";

        if (only != "")
        {
            DriverInfo di;
            if (!lookupDriverInfo(only, &di))
            {
                errorAndExit(EXIT_DRIVER_ERROR, "No such driver %s\n", only.c_str());
            }
            only = di.name().str();
        }

        for (DriverInfo *ndr : allDrivers())
        {
            string driver_name = toString(*ndr);
            // When only one driver is requested, analyze the telegram with that driver alone.
            if (only != "" && driver_name != only) continue;

            if (only == "" &&
                !isMeterDriverReasonableForMedia(driver_name, t.dll_type) &&
                !isMeterDriverReasonableForMedia(driver_name, t.tpl_type))
            {
                // Sanity check, skip this driver since it is not relevant for this media.
                continue;
            }

            debug("Testing driver %s...\n", driver_name.c_str());
            auto meter = createMeterForAddress(address, analyze_key_, driver_name);

            bool match = false;
            vector<Address> addresses;
            bool h = meter->handleTelegram(about, input_frame, simulated, &addresses, &match, &t);

            if (!match)
            {
                debug("no match!\n");
            }
            else if (!h)
            {
                string aesc = AddressExpression::concat(meter->addressExpressions());
                // Oups, we added a new meter object tailored for this telegram
                // but it still did not handle it! This can happen if the wrong
                // decryption key was used. But it is ok if analyzing....
                debug("Newly created meter (%s %s %s) did not handle telegram!\n",
                      meter->name().c_str(), aesc.c_str(), meter->driverName().str().c_str());
            }
            else
            {
                int l = 0;
                int u = 0;
                t.analyzeParse(OutputFormat::NONE, &l, &u);
                if (only != "")
                {
                    *best_understood = u;
                    *best_length = l;
                    return driver_name;
                }
                if (analyze_verbose_) printf("(verbose) new %02d/%02d %s\n", u, l, driver_name.c_str());
                if (u > *best_understood)
                {
                    *best_understood = u;
                    *best_length = l;
                    best_driver = ndr->name().str();
                    if (analyze_verbose_) printf("(verbose) new best so far: %s %02d/%02d\n", best_driver.c_str(), u, l);
                }
            }
        }
        // The requested driver is used even if it did not handle the telegram, eg with a wrong key.
        if (only != "") return only;
        return best_driver;
    }

    void analyzeTelegram(AboutTelegram &about, vector<uchar> &input_frame, bool simulated)
    {
        Telegram t;
        t.about = about;

        bool ok = t.parseHeader(input_frame);
        if (simulated) t.markAsSimulated();
        t.markAsBeingAnalyzed();

        if (!ok)
        {
            printf("Could not even analyze header, giving up.\n");
            return;
        }

        if (meter_templates_.size() > 0)
        {
            errorAndExit(EXIT_USAGE_ERROR, "You cannot specify a meter quadruple when analyzing.\n"
                  "Instead use --analyze=<format>:<driver>:<key>\n"
                  "where <formt> <driver> <key> are all optional.\n"
                  "E.g.        --analyze=terminal:multical21:001122334455667788001122334455667788\n"
                  "            --analyze=001122334455667788001122334455667788\n"
                  "            --analyze\n");
        }

        Address address = t.addresses.back();

        // This will be the driver that will actually decode and print with.
        string using_driver;
        int using_length = 0;
        int using_understood = 0;

        // Driver that understands most of the telegram content.
        int best_length = 0;
        int best_understood = 0;
        string best_driver = findBestNewStyleDriver(address, &best_length, &best_understood, t, about, input_frame, simulated, "");

        if (best_driver == "") best_driver = "unknown";

        // Default to best driver....
        using_driver = best_driver;
        using_length = best_length;
        using_understood = best_understood;

        // Unless the existing mapping from mfct/media/version to driver overrides best.
        DriverInfo auto_di = pickMeterDriver(&t);
        string auto_driver = auto_di.name().str();

        // Will be non-empty if an explicit driver has been selected.
        string force_driver = analyze_driver_;
        int force_length = 0;
        int force_understood = 0;

        // If an auto driver is found and no other driver has been forced, use the auto driver.
        if (force_driver == "" && auto_driver != "")
        {
            force_driver = auto_driver;
        }

        if (force_driver != "")
        {
            using_driver = findBestNewStyleDriver(address, &force_length, &force_understood, t, about, input_frame, simulated,
                                                  force_driver);
            using_length = force_length;
            using_understood = force_understood;
        }

        auto meter = createMeterForAddress(address, analyze_key_, using_driver);

        assert(meter != NULL);

        bool match = false;

        if (should_profile_ > 0)
        {
            size_t start_peak_rss = getPeakRSS();
            size_t start_curr_rss = getCurrentRSS();
            string start_peak_prss = humanReadableTwoDecimals(start_peak_rss);

            notice("Profiling %d rounds memory rss %zu peak %s\n", should_profile_, start_curr_rss, start_peak_prss.c_str());

            chrono::milliseconds start = chrono::duration_cast< chrono::milliseconds >(chrono::system_clock::now().time_since_epoch());

            for (int k=0; k<should_profile_; ++k)
            {
                vector<Address> addresses;
                meter->handleTelegram(about, input_frame, simulated, &addresses, &match, &t);
                string hr, fields, json;
                vector<string> envs, more_json, selected_fields;

                XMQDoc *doc = NULL;
                XMQStatus rc = xmqNewDoc(&doc);
                assert(rc == XMQ_OK);
                meter->printMeter(&t, &hr, &fields, '\t', &envs, &more_json, &selected_fields, doc);
                json = docToString(doc, XMQ_CONTENT_JSON, true);
                xmqFreeDoc(doc);
                if (k % 100 == 0) fprintf(stderr, ".");
            }

            chrono::milliseconds end = chrono::duration_cast< chrono::milliseconds >(chrono::system_clock::now().time_since_epoch());

            size_t end_peak_rss = getPeakRSS();
            size_t end_curr_rss = getCurrentRSS();
            string end_peak_prss = humanReadableTwoDecimals(end_peak_rss);

            std::chrono::duration<double> diff_s(end-start);

            double speed_ms = 1000.0 * (diff_s.count()) / should_profile_;

            notice("\nDone profiling after %g s which gives %g ms/telegram memory rss %zu peak %s\n",
                   diff_s.count(),
                   speed_ms,
                   end_curr_rss,
                   end_peak_prss.c_str());
            return;
        }

        vector<Address> addresses;
        meter->handleTelegram(about, input_frame, simulated, &addresses, &match, &t);

        int u = 0;
        int l = 0;

        string output = t.analyzeParse(analyze_format_, &u, &l);

        string hr, fields, json;
        vector<string> envs, more_json, selected_fields;
        XMQDoc *doc = NULL;
        XMQStatus rc = xmqNewDoc(&doc);
        assert(rc == XMQ_OK);
        meter->printMeter(&t, &hr, &fields, '\t', &envs, &more_json, &selected_fields, doc);
        json = docToString(doc, XMQ_CONTENT_JSON, true);
        xmqFreeDoc(doc);

        if (auto_driver == "")
        {
            auto_driver = "not found!";
        }

        if (analyze_format_ != OutputFormat::JSON)
        {
            printf("Auto driver    : %s\n", auto_driver.c_str());
            printf("Similar driver : %s %02d/%02d\n", best_driver.c_str(), best_understood, best_length);
            printf("Using driver   : %s %02d/%02d\n", using_driver.c_str(), using_understood, using_length);
        }
        printf("%s\n", output.c_str());
        if (analyze_format_ != OutputFormat::JSON)
        {
            printf("%s\n", json.c_str());
        }
    }

    MeterManagerImplementation(bool daemon) : is_daemon_(daemon), meters_mutex_("meters_mutex") {}
    ~MeterManagerImplementation() {}
};

shared_ptr<MeterManager> createMeterManager(bool daemon)
{
    return shared_ptr<MeterManager>(new MeterManagerImplementation(daemon));
}
