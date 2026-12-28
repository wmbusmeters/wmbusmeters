// Copyright (C) 2026 Fredrik Öhrström (gpl-3.0-or-later)
//
// Clang + libFuzzer in-process harness over the meter decode path, built with
// AddressSanitizer + UndefinedBehaviorSanitizer.
//
// src/fuzz_telegram.cc stops after Telegram::parse. This harness continues like
// --analyze does: the driver is picked from the mvt of the telegram, a meter is
// created and handles the telegram, then the meter is printed. So the field
// extraction, the lookups, the formulas and the ixml payload parsing of the
// drivers are fuzzed too. The telegram is not encrypted (no key).
//
//   make build_fuzz_clang
//   build/<host>/fuzz_clang/fuzzmeter CORPUS_DIR SEED_DIR

#include"drivers.h"
#include"meters.h"
#include"wmbus.h"
#include"xmq.h"

#include<stddef.h>
#include<stdint.h>
#include<vector>

using namespace std;

// Build the mvt index of the builtin drivers once, like main does.
extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    prepareBuiltinDrivers();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0 || size > 4096) return 0;

    vector<uchar> frame(data, data + size);

    MeterKeys mk;
    Telegram t;
    t.parse(frame, &mk, false);
    if (t.addresses.empty()) return 0;

    DriverInfo di = pickMeterDriver(&t);
    string driver = di.name().str();
    if (driver == "") return 0;

    shared_ptr<Meter> meter = createMeterForAddress(t.addresses.back(), "", driver);
    if (!meter) return 0;

    AboutTelegram about("", 0, LinkMode::UNKNOWN, FrameType::WMBUS);
    vector<Address> addresses;
    bool id_match = false;
    Telegram out;
    meter->handleTelegram(about, frame, true, &addresses, &id_match, &out);

    string hr, fields;
    vector<string> envs, more_json, selected_fields;
    XMQDoc *doc = NULL;
    if (xmqNewDoc(&doc) != XMQ_OK) return 0;
    meter->printMeter(&out, &hr, &fields, '\t', &envs, &more_json, &selected_fields, doc);
    xmqFreeDoc(doc);

    return 0;
}
