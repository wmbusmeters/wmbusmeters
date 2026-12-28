/*
 Copyright (C) 2026 Fredrik Öhrström (gpl-3.0-or-later)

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

// The Würth Elektronik Metis-e is a receive only (gateway role) or transmit only
// (meter role) wmbus module. It does not speak the protocol of the older
// Amber/Metis-II (amb8465): frames start with 0x02, have a two byte length and
// carry their content as options. After power up the module is in the meter role
// and idle, so we set the gateway role and the receive mode in the volatile
// runtime settings (no flash writes) and then start the reception.

#include"always.h"
#include"log.h"
#include"wmbus.h"
#include"wmbus_common_implementation.h"
#include"wmbus_metise.h"
#include"serial.h"
#include"threads.h"
#include"util.h"

#include<assert.h>
#include<unistd.h>
#include<sys/time.h>

using namespace std;

// The largest data option is 255 bytes, together with the other options of a
// CMD_DATAEX_IND the payload stays well below this limit. A larger length means
// that we are out of sync.
#define METISE_MAX_PAYLOAD 320

uchar metiseChecksum(const vector<uchar> &data, size_t offset, size_t len)
{
    assert(data.size() >= offset+len);
    uchar cs = 0;
    for (size_t i = offset; i < offset+len; ++i)
    {
        cs ^= data[i];
    }
    return cs;
}

void buildMetisERequest(uchar cmd, const vector<uchar> &options, vector<uchar> &request)
{
    request.clear();
    request.push_back(METISE_STX);
    request.push_back(cmd);
    request.push_back(options.size() & 0xff);
    request.push_back((options.size() >> 8) & 0xff);
    request.insert(request.end(), options.begin(), options.end());
    request.push_back(metiseChecksum(request, 0, request.size()));
}

static bool isMetisECommandFromModule(int cmd)
{
    switch (cmd)
    {
    case METISE_CMD_DATAEX_REQ|METISE_CNF:
    case METISE_CMD_DATARX_START_REQ|METISE_CNF:
    case METISE_CMD_DATARX_STOP_REQ|METISE_CNF:
    case METISE_CMD_SET_REQ|METISE_CNF:
    case METISE_CMD_GET_REQ|METISE_CNF:
    case METISE_CMD_RESET_REQ|METISE_CNF:
    case METISE_CMD_STANDBY_REQ|METISE_CNF:
    case METISE_CMD_SHUTDOWN_REQ|METISE_CNF:
    case METISE_CMD_FACTORYRESET_REQ|METISE_CNF:
    case METISE_CMD_SETRAM_REQ|METISE_CNF:
    case METISE_CMD_GETRAM_REQ|METISE_CNF:
    case METISE_CMD_DATAEX_IND:
    case METISE_CMD_RESET_IND:
    case METISE_CMD_STANDBY_IND:
        return true;
    }
    return false;
}

FrameStatus checkMetisEFrame(const vector<uchar> &data,
                             size_t *skipped,
                             size_t *frame_length,
                             int *cmd,
                             vector<uchar> &payload)
{
    *skipped = 0;
    *frame_length = 0;
    *cmd = 0;
    payload.clear();

    size_t i = 0;
    for (;;)
    {
        while (i < data.size() && data[i] != METISE_STX) i++;
        *skipped = i;

        if (data.size()-i < 4) return PartialFrame;

        size_t len = data[i+2] | (data[i+3] << 8);
        if (len > METISE_MAX_PAYLOAD || !isMetisECommandFromModule(data[i+1]))
        {
            // This 0x02 cannot start a frame, look for the next one.
            i++;
            continue;
        }
        size_t fl = len+METISE_FRAME_OVERHEAD;
        if (data.size()-i < fl) return PartialFrame;

        uchar cs = metiseChecksum(data, i, fl-1);
        if (cs != data[i+fl-1])
        {
            debug("(metise) checksum error %02x (should be %02x) skipping byte\n", data[i+fl-1], cs);
            i++;
            continue;
        }

        *cmd = data[i+1];
        *frame_length = fl;
        payload.insert(payload.end(), data.begin()+i+4, data.begin()+i+4+len);
        return FullFrame;
    }
}

bool findMetisEOption(const vector<uchar> &options, uchar option, vector<uchar> *value)
{
    size_t i = 0;
    while (i+2 <= options.size())
    {
        uchar o = options[i];
        size_t len = options[i+1];
        if (i+2+len > options.size()) return false;
        if (o == option)
        {
            if (value) value->assign(options.begin()+i+2, options.begin()+i+2+len);
            return true;
        }
        i += 2+len;
    }
    return false;
}

bool decodeMetisEDataInd(const vector<uchar> &options,
                         vector<uchar> &frame,
                         int *rssi_dbm,
                         LinkMode *link_mode)
{
    frame.clear();
    *rssi_dbm = 0;
    *link_mode = LinkMode::UNKNOWN;

    vector<uchar> data;
    // The shortest wmbus telegram is C M M A A A A V T CI.
    if (!findMetisEOption(options, METISE_OPT_DATA, &data) || data.size() < 10) return false;

    // The module has removed the L-field and the dll crcs. For frame format A the
    // data length equals the old L-field. For frame format B the old L-field also
    // counted the crcs, but since they are gone we always prepend the length of
    // what remains, which is a correct L-field for a frame without crcs.
    frame.push_back((uchar)data.size());
    frame.insert(frame.end(), data.begin(), data.end());

    vector<uchar> v;
    if (findMetisEOption(options, METISE_OPT_RSSI, &v) && v.size() == 1)
    {
        // Two's complement dBm.
        *rssi_dbm = (int)(signed char)v[0];
    }
    if (findMetisEOption(options, METISE_OPT_RXMODE, &v) && v.size() == 1)
    {
        switch (v[0])
        {
        case METISE_RXMODE_S: *link_mode = LinkMode::S1; break;
        case METISE_RXMODE_T: *link_mode = LinkMode::T1; break;
        case METISE_RXMODE_C: *link_mode = LinkMode::C1; break;
        }
    }
    return true;
}

int metisERxMode(LinkModeSet lms)
{
    bool s = lms.has(LinkMode::S1) || lms.has(LinkMode::S1m);
    bool t = lms.has(LinkMode::T1);
    bool c = lms.has(LinkMode::C1);
    int n = countSetBits(lms.asBits());

    if (s && !t && !c && n <= 2) return METISE_RXMODE_S;
    if (c && t && n == 2) return METISE_RXMODE_CT;
    if (c && n == 1) return METISE_RXMODE_C;
    if (t && n == 1) return METISE_RXMODE_T;
    return -1;
}

struct WMBusMetisE : public BusDeviceCommonImplementation
{
    bool ping() { return true; }
    string getDeviceId();
    string getDeviceUniqueId();
    LinkModeSet getLinkModes();
    bool deviceSetLinkModes(LinkModeSet lms);
    void deviceReset();
    LinkModeSet supportedLinkModes()
    {
        return C1_bit | S1_bit | S1m_bit | T1_bit;
    }
    int numConcurrentLinkModes() { return 1; }
    bool canSetLinkModes(LinkModeSet desired_modes)
    {
        if (desired_modes.empty()) return false;
        if (!supportedLinkModes().supports(desired_modes)) return false;
        return metisERxMode(desired_modes) != -1;
    }
    void processSerialData();
    void simulate() { }

    WMBusMetisE(string alias, shared_ptr<SerialDevice> serial, shared_ptr<SerialCommunicationManager> manager);
    ~WMBusMetisE() {
        manager_->onDisappear(this->serial(), NULL);
    }

private:
    vector<uchar> read_buffer_; // Must be protected by LOCK_WMBUS_RECEIVING_BUFFER(where)
    vector<uchar> request_;
    vector<uchar> response_;

    LinkModeSet link_modes_ {};
    bool receiving_ {};
    struct timeval timestamp_last_rx_ {};

    // Send a request and wait for its confirmation. Return the status byte of
    // the confirmation, or -1 if no proper confirmation arrived.
    int command(uchar cmd, const vector<uchar> &options, vector<uchar> *reply);
    bool readFactorySettings();
    void handleMessage(int cmd, vector<uchar> &payload);
};

shared_ptr<BusDevice> openMETISE(Detected detected,
                                 shared_ptr<SerialCommunicationManager> manager,
                                 shared_ptr<SerialDevice> serial_override)
{
    string bus_alias = detected.specified_device.bus_alias;
    string device = detected.found_file;

    int bps = detected.found_bps > 0 ? detected.found_bps : METISE_DEFAULT_BPS;
    if (serial_override)
    {
        if (!serial_override->setSerialSettings(bps, PARITY::NONE)) return nullptr;
        WMBusMetisE *imp = new WMBusMetisE(bus_alias, serial_override, manager);
        imp->markAsNoLongerSerial();
        return shared_ptr<BusDevice>(imp);
    }

    assert(device != "");
    auto serial = manager->createSerialDeviceTTY(device.c_str(), bps, PARITY::NONE, "metise");
    WMBusMetisE *imp = new WMBusMetisE(bus_alias, serial, manager);
    return shared_ptr<BusDevice>(imp);
}

WMBusMetisE::WMBusMetisE(string alias,
                         shared_ptr<SerialDevice> serial,
                         shared_ptr<SerialCommunicationManager> manager) :
    BusDeviceCommonImplementation(alias, DEVICE_METISE, manager, serial, true)
{
    reset();
}

void WMBusMetisE::deviceReset()
{
    timerclear(&timestamp_last_rx_);
    // A reset closes and opens the tty, but the module itself keeps its runtime
    // settings and keeps receiving. The link modes are set again afterwards.
    receiving_ = false;
}

int WMBusMetisE::command(uchar cmd, const vector<uchar> &options, vector<uchar> *reply)
{
    LOCK_WMBUS_EXECUTING_COMMAND(command);

    buildMetisERequest(cmd, options, request_);
    debugPayload("(metise) request", request_);

    expectResponse(cmd|METISE_CNF);
    bool sent = serial()->send(request_);
    if (!sent) return -1;

    bool ok = waitForResponse(cmd|METISE_CNF);
    if (!ok)
    {
        verbose("(metise) no confirmation for command %02x\n", cmd);
        return -1;
    }

    vector<uchar> status;
    if (!findMetisEOption(response_, METISE_OPT_STATUS, &status) || status.size() < 1)
    {
        verbose("(metise) confirmation for command %02x has no status\n", cmd);
        return -1;
    }
    if (reply) *reply = response_;
    if (status[0] != METISE_STATUS_OK)
    {
        verbose("(metise) command %02x failed with status %02x\n", cmd, status[0]);
    }
    return status[0];
}

bool WMBusMetisE::readFactorySettings()
{
    vector<uchar> reply;
    vector<uchar> get_factory = { METISE_OPT_PARAMETERINDEX, 1, METISE_OPT_FACTORYSETTINGS };

    int st = command(METISE_CMD_GET_REQ, get_factory, &reply);
    if (st == METISE_STATUS_WRONG_STATE)
    {
        // The module refuses to read settings while it receives.
        command(METISE_CMD_DATARX_STOP_REQ, {}, NULL);
        st = command(METISE_CMD_GET_REQ, get_factory, &reply);
        if (receiving_) command(METISE_CMD_DATARX_START_REQ, {}, NULL);
    }
    if (st != METISE_STATUS_OK) return false;

    vector<uchar> fs;
    if (!findMetisEOption(reply, METISE_OPT_FACTORYSETTINGS, &fs) || fs.size() < 7) return false;

    uint32_t serialnr = fs[0] | fs[1] << 8 | fs[2] << 16;
    cached_device_id_ = tostrprintf("%08x", serialnr);
    cached_device_unique_id_ = cached_device_id_;
    verbose("(metise) serial number %s product %02x hardware %d.%d.%d\n",
            cached_device_id_.c_str(), fs[3], fs[4], fs[5], fs[6]);

    vector<uchar> get_fw = { METISE_OPT_PARAMETERINDEX, 1, METISE_OPT_FWVERSION };
    if (command(METISE_CMD_GET_REQ, get_fw, &reply) == METISE_STATUS_OK)
    {
        vector<uchar> fw;
        if (findMetisEOption(reply, METISE_OPT_FWVERSION, &fw) && fw.size() == 3)
        {
            // The bytes are patch, minor, major.
            verbose("(metise) firmware %d.%d.%d\n", fw[2], fw[1], fw[0]);
        }
    }
    return true;
}

string WMBusMetisE::getDeviceId()
{
    if (serial()->readonly()) { return "?"; }  // Feeding from stdin or file.
    if (cached_device_id_ != "") return cached_device_id_;

    if (!readFactorySettings()) return "ERR";
    return cached_device_id_;
}

string WMBusMetisE::getDeviceUniqueId()
{
    return getDeviceId();
}

LinkModeSet WMBusMetisE::getLinkModes()
{
    if (serial()->readonly()) { return Any_bit; }  // Feeding from stdin or file.

    return link_modes_;
}

bool WMBusMetisE::deviceSetLinkModes(LinkModeSet lms)
{
    if (serial()->readonly()) return true; // Feeding from stdin or file.

    if (!canSetLinkModes(lms))
    {
        string modes = lms.hr();
        errorAndExit(EXIT_BUS_DEVICE_ERROR, "(metise) setting link mode(s) %s is not supported for metise\n", modes.c_str());
    }

    {
        // Empty the read buffer we do not want any partial data lying around
        // because we expect a response to arrive.
        LOCK_WMBUS_RECEIVING_BUFFER(deviceSetLinkMode_ClearBuffer);
        read_buffer_.clear();
    }

    uchar rx_mode = (uchar)metisERxMode(lms);

    // The settings cannot be changed while receiving. Stopping fails with
    // wrong state if the module is idle, which is fine.
    command(METISE_CMD_DATARX_STOP_REQ, {}, NULL);
    receiving_ = false;

    // Use the volatile runtime settings, the user settings are written to flash.
    if (command(METISE_CMD_SETRAM_REQ, { METISE_OPT_ROLE, 1, METISE_ROLE_GATEWAY }, NULL) != METISE_STATUS_OK)
    {
        warning("(metise) could not set the gateway role\n");
        return false;
    }
    if (command(METISE_CMD_SETRAM_REQ, { METISE_OPT_RXMODE, 1, rx_mode }, NULL) != METISE_STATUS_OK)
    {
        warning("(metise) could not set the receive mode %02x\n", rx_mode);
        return false;
    }
    if (command(METISE_CMD_SETRAM_REQ, { METISE_OPT_CFGFLAGS, 1, METISE_CFGFLAGS_RSSI }, NULL) != METISE_STATUS_OK)
    {
        warning("(metise) could not enable the rssi output\n");
        return false;
    }

    // The serial number cannot be read while receiving, read it now.
    getDeviceId();

    if (command(METISE_CMD_DATARX_START_REQ, {}, NULL) != METISE_STATUS_OK)
    {
        warning("(metise) could not start the reception\n");
        return false;
    }
    receiving_ = true;
    link_modes_ = lms;

    string modes = lms.hr();
    verbose("(metise) receiving %s (rx mode %02x)\n", modes.c_str(), rx_mode);
    return true;
}

void WMBusMetisE::processSerialData()
{
    vector<uchar> data;

    // Receive and accumulated serial data until a full frame has been received.
    serial()->receive(&data);

    struct timeval timestamp;
    gettimeofday(&timestamp, NULL);

    LOCK_WMBUS_RECEIVING_BUFFER(processSerialData);

    if (read_buffer_.size() > 0 && timerisset(&timestamp_last_rx_))
    {
        struct timeval chunk_time;
        timersub(&timestamp, &timestamp_last_rx_, &chunk_time);

        if (chunk_time.tv_sec >= 2)
        {
            verbose("(metise) rx long delay (%llds), drop incomplete frame\n", (long long)chunk_time.tv_sec);
            protocolErrorDetected();
            read_buffer_.clear();
        }
    }

    read_buffer_.insert(read_buffer_.end(), data.begin(), data.end());

    for (;;)
    {
        size_t skipped = 0;
        size_t frame_length = 0;
        int cmd = 0;
        vector<uchar> payload;

        FrameStatus status = checkMetisEFrame(read_buffer_, &skipped, &frame_length, &cmd, payload);

        if (skipped > 0)
        {
            verbose("(metise) out of sync, skipping %zu bytes\n", skipped);
            read_buffer_.erase(read_buffer_.begin(), read_buffer_.begin()+skipped);
        }

        if (status != FullFrame)
        {
            if (read_buffer_.size() > 0)
            {
                timestamp_last_rx_ = timestamp;
            }
            else
            {
                timerclear(&timestamp_last_rx_);
            }
            break;
        }

        read_buffer_.erase(read_buffer_.begin(), read_buffer_.begin()+frame_length);
        handleMessage(cmd, payload);
    }
}

void WMBusMetisE::handleMessage(int cmd, vector<uchar> &payload)
{
    switch (cmd)
    {
    case METISE_CMD_DATAEX_IND:
    {
        vector<uchar> frame;
        int rssi_dbm = 0;
        LinkMode lm = LinkMode::UNKNOWN;
        if (!decodeMetisEDataInd(payload, frame, &rssi_dbm, &lm))
        {
            debugPayload("(metise) bad data indication", payload);
            protocolErrorDetected();
            break;
        }
        verbose("(metise) received %s telegram rssi %d dBm\n", toString(lm), rssi_dbm);
        AboutTelegram about("metise["+cached_device_id_+"]", rssi_dbm, lm, FrameType::WMBUS);
        handleTelegram(about, frame);
        break;
    }
    case METISE_CMD_RESET_IND:
    {
        // The module restarted by itself, eg after a power glitch. It is back in the
        // meter role and idle, so nothing more is received. The serial thread cannot
        // wait for confirmations, so trigger the reset (which sets the link modes
        // again) by reaching the protocol error limit checked in checkStatus.
        warning("(metise) the module restarted, it will be reconfigured\n");
        receiving_ = false;
        for (int i = 0; i < 20; ++i) protocolErrorDetected();
        break;
    }
    case METISE_CMD_STANDBY_IND:
        verbose("(metise) woke up from standby\n");
        break;
    default:
        if (cmd & METISE_CNF)
        {
            response_ = payload;
            debugPayload("(metise) confirmation", response_);
            notifyResponseIsHere(cmd);
            break;
        }
        verbose("(metise) unhandled message %02x\n", cmd);
        debugPayload("(metise) unhandled payload", payload);
    }
}

AccessCheck detectMETISE(Detected *detected, shared_ptr<SerialCommunicationManager> manager)
{
    assert(detected->found_file != "");

    int bps = METISE_DEFAULT_BPS;
    if (detected->specified_device.bps != "") bps = atoi(detected->specified_device.bps.c_str());

    // Talk to the device and expect a very specific answer.
    auto serial = manager->createSerialDeviceTTY(detected->found_file.c_str(), bps, PARITY::NONE, "detect metise");
    serial->disableCallbacks();
    bool ok = serial->open(false);
    if (!ok)
    {
        verbose("(metise) could not open tty %s for detection\n", detected->found_file.c_str());
        return AccessCheck::NoSuchDevice;
    }

    // Clear out any data in the queue, this might require multiple reads.
    vector<uchar> response;
    for (int count = 0; count < 10; ++count)
    {
        size_t n = serial->receive(&response);
        if (n == 0) break;
        usleep(1000*100);
    }
    response.clear();

    // A module left receiving by a previous run refuses to read its settings,
    // so stop the reception first. An idle module answers wrong state.
    vector<uchar> request;
    buildMetisERequest(METISE_CMD_DATARX_STOP_REQ, {}, request);
    serial->send(request);
    usleep(1000*100);
    serial->receive(&response);
    response.clear();

    buildMetisERequest(METISE_CMD_GET_REQ, { METISE_OPT_PARAMETERINDEX, 1, METISE_OPT_FACTORYSETTINGS }, request);
    serial->send(request);

    bool found = false;
    uint32_t serialnr = 0;
    for (int count = 0; count < 10 && !found; ++count)
    {
        usleep(1000*100);
        vector<uchar> data;
        serial->receive(&data);
        response.insert(response.end(), data.begin(), data.end());

        for (;;)
        {
            size_t skipped, frame_length;
            int cmd;
            vector<uchar> payload;
            FrameStatus status = checkMetisEFrame(response, &skipped, &frame_length, &cmd, payload);
            response.erase(response.begin(), response.begin()+skipped);
            if (status != FullFrame) break;
            response.erase(response.begin(), response.begin()+frame_length);

            if (cmd != (METISE_CMD_GET_REQ|METISE_CNF)) continue;
            vector<uchar> st, fs;
            if (findMetisEOption(payload, METISE_OPT_STATUS, &st) && st.size() >= 1 && st[0] == METISE_STATUS_OK &&
                findMetisEOption(payload, METISE_OPT_FACTORYSETTINGS, &fs) && fs.size() >= 4 &&
                fs[3] == METISE_PRODUCT_ID)
            {
                serialnr = fs[0] | fs[1] << 8 | fs[2] << 16;
                found = true;
                break;
            }
            debugPayload("(metise) unexpected get response", payload);
        }
    }

    serial->close();

    if (!found)
    {
        verbose("(metise) are you there? no.\n");
        return AccessCheck::NoProperResponse;
    }

    string id = tostrprintf("%08x", serialnr);
    detected->setAsFound(id, BusDeviceType::DEVICE_METISE, bps, false, detected->specified_device.linkmodes);
    verbose("(metise) are you there? yes %s\n", id.c_str());
    return AccessCheck::AccessOK;
}
