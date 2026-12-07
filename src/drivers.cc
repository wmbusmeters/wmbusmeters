/*
 Copyright (C) 2024 Fredrik Öhrström (gpl-3.0-or-later)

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

#include<vector>
#include<string>
#include<map>

#include"always.h"
#include"config.h"
#include"drivers.h"
#include"log.h"
#include"meters.h"
#include"util.h"

#include "utils/fs.h"

using namespace std;

void loadDriversFromDir(std::string dir)
{
    if (!checkIfDirExists(dir.c_str()))
    {
        debug("(drivers) dir did not exist: %s\n", dir.c_str());
        return;
    }

    verbose("(drivers) scanning dir %s\n", dir.c_str());

    vector<string> drivers;
    listFiles(dir, &drivers);

    for (string &file : drivers)
    {
        string file_name = dir+"/"+file;
        string s = loadDriver(file_name, NULL);
    }
}

#include"generated_database.cc"

map<uint32_t,const char*> builtins_mvt_lookup_;
map<string,BuiltinDriver*> builtins_name_lookup_;

bool hasBuiltinDriver(string driver_name)
{
    return builtins_name_lookup_.count(driver_name) > 0;
}

bool loadBuiltinDriver(string driver_name)
{
    // Check that there is such a builtin driver.
    if (builtins_name_lookup_.count(driver_name) == 0) return false;

    if (lookupDriver(driver_name))
    {
        // A driver has already been loaded! Skip loading the builtin driver.
        return true;
    }

    BuiltinDriver *driver = builtins_name_lookup_[driver_name];
    if (driver->loaded) return true;

    string name = loadDriver("", driver->content);
    driver->loaded = true;

    return true;
}

const char *findBuiltinDriver(uint16_t mfct, uchar ver, uchar type)
{
    auto find = [&](uint16_t m, uchar v, uchar t) -> const char*
    {
        uint32_t key = m << 16 | v << 8 | t;
        if (builtins_mvt_lookup_.count(key)) return builtins_mvt_lookup_[key];
        return NULL;
    };

    uint16_t normalized_mfct = mfct & 0x7fff;
    uint16_t mfcts[] = { mfct, normalized_mfct };
    uchar versions[] = { ver, 0xff };
    uchar types[] = { type, 0xff };

    for (uint16_t m : mfcts)
    {
        for (uchar v : versions)
        {
            for (uchar t : types)
            {
                const char *name = find(m, v, t);
                if (name) return name;
            }
        }
    }
    return NULL;
}

void findBuiltinDrivers(uint16_t mfct, uchar ver, uchar type, set<string> *drivers)
{
    uint16_t normalized_mfct = mfct & 0x7fff;
    uint16_t mfcts[] = { mfct, normalized_mfct };
    uchar versions[] = { ver, 0xff };
    uchar types[] = { type, 0xff };

    for (uint16_t m : mfcts)
    {
        for (uchar v : versions)
        {
            for (uchar t : types)
            {
                uint32_t key = m << 16 | v << 8 | t;
                auto i = builtins_mvt_lookup_.find(key);
                if (i != builtins_mvt_lookup_.end()) drivers->insert(i->second);
            }
        }
    }
}

void removeBuiltinDriver(string name)
{
    builtins_name_lookup_.erase(name);
    debug("(drivers) removed builtin driver %s\n", name.c_str());

    size_t num_mvts = sizeof(builtins_mvts_) / sizeof(MapToDriver);

    for (size_t i = 0; i < num_mvts; ++i)
    {
        uint32_t key = builtins_mvts_[i].mvt.mfct << 16 |
            builtins_mvts_[i].mvt.version << 8 |
            builtins_mvts_[i].mvt.type;
        if (name == builtins_mvts_[i].name)
        {
            builtins_mvt_lookup_.erase(key);
        }
    }
}

void prepareBuiltinDrivers()
{
    size_t num_mvts = sizeof(builtins_mvts_) / sizeof(MapToDriver);
    size_t num_drivers = sizeof(builtins_) / sizeof(BuiltinDriver);

    for (size_t i = 0; i < num_drivers; ++i)
    {
        builtins_name_lookup_[builtins_[i].name] = &builtins_[i];
        debug("(drivers) added builtin driver %s\n", builtins_[i].name);
        vector<string> aliases = splitString(builtins_[i].aliases, ',');
        for (string& a : aliases)
        {
            builtins_name_lookup_[a] = &builtins_[i];
            debug("(drivers) added alias %s to driver %s\n", a.c_str(),builtins_[i].name);
        }
    }

    for (size_t i = 0; i < num_mvts; ++i)
    {
        uint32_t key = builtins_mvts_[i].mvt.mfct << 16 |
            builtins_mvts_[i].mvt.version << 8 |
            builtins_mvts_[i].mvt.type;
        builtins_mvt_lookup_[key] = builtins_mvts_[i].name;
    }
}

void forceLoadAllDrivers(Configuration *config)
{
    for (auto &p : builtins_name_lookup_)
    {
        if (!p.second->loaded)
        {
            loadBuiltinDriver(p.first);
            p.second->loaded = true;
        }
    }

    // You can specify another drivers dir with --driversdir=/foo/bar/drivers
    string dir = config->drivers_dir;
    if (dir == "") dir = "/etc/wmbusmeters.drivers.d";
    // This will load any xmq files from this dir and potentially override the builtin drivers.
    loadDriversFromDir(dir);
}
