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

#ifndef DRIVERS_H_
#define DRIVERS_H_

#include "always.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>

struct BuiltinDriver
{
    const char *name;
    const char *aliases;
    const char *content;
    bool loaded;
};

struct MVT
{
    uint16_t mfct;
    uchar version;
    uchar type;
};

struct MapToDriver {
    MVT mvt;
    const char *name;
};

struct Configuration;

void prepareBuiltinDrivers();
void loadDriversFromDir(std::string dir);
bool loadBuiltinDriver(std::string driver_name);
// True if there is a builtin driver (loaded or not) with this name.
bool hasBuiltinDriver(std::string driver_name);
// The builtin driver that has exactly this mvt (a wildcard only equals a wildcard), or NULL.
const char *findBuiltinDriverWithMVT(uint16_t mfct, uchar ver, uchar type);
// Add the names of all builtin drivers that detect this mvt, including the wildcard matches.
// Add the builtin drivers that detect this mvt to ranks, with the number of wildcards (0-2) of
// their matching mvt, unless the driver is already there with a better (lower) rank.
void findBuiltinDrivers(uint16_t mfct, uchar ver, uchar type, std::map<std::string,int> *ranks);
void removeBuiltinDriver(std::string driver_name);
// Builtin drivers are normally loaded on demand when the first telegram arrives.
// The function below wastes a lot of time, use it only for list_drivers and when
// starting a long running socket server.
void forceLoadAllDrivers(Configuration *config);

#endif
