/*
 Copyright (C) 2019-2026 Fredrik Öhrström (gpl-3.0-or-later)
 Copyright (C) 2022-2026 Steven Cooreman (gpl-3.0-or-later)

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

// Silicon Labs EFR32 running the wmbus-efr32 receiver firmware.
// The dongle speaks ASCII lines at 115200 8N1 (protocol version 2):
//
//   dongle -> host  RX:<ts_us>:<rssi_dbm>:<C|T|S>:<A|B>:<hex of the frame, CRCs included>
//                   ID:wmbus-efr32:2:<fw>:<board>:<chip>:<eui64>[:CTUNE_MISSING]
//                   OK, ERR:<reason>, MODES:<current>:<supported>
//                   TX:OK:<ts_us>, TX:ERR:<reason>
//                   #<log text>
//   host -> dongle  ID?, MODES?, MODES=C1,T1,S1
//                   TX:<C1|C2|S2|T1|T2>:<A|B>:<hex of the frame, CRCs included>
//
// C1 and T1 are received at the same time. S1 is on another frequency, so
// listening to S1 together with C1 and/or T1 makes the dongle hop between the
// two, and some telegrams will be missed.

#include"always.h"
#include"log.h"
#include"wmbus.h"
#include"wmbus_common_implementation.h"
#include"wmbus_utils.h"
#include"serial.h"
#include"util.h"

#include"crypto/crc16.h"

#include<algorithm>
#include<assert.h>
#include<string.h>
#include<unistd.h>

using namespace std;

#define EFR32_DEFAULT_BPS 115200
#define EFR32_ID_PREFIX "ID:wmbus-efr32:"
#define EFR32_RESPONSE 1

struct WMBusEFR32 : public BusDeviceCommonImplementation
{
    bool ping();
    string getDeviceId();
    string getDeviceUniqueId();
    LinkModeSet getLinkModes();
    void deviceReset();
    bool deviceSetLinkModes(LinkModeSet lms);
    LinkModeSet supportedLinkModes() {
        return
            C1_bit |
            S1_bit | S1m_bit |
            T1_bit;
    }
    // C1 and T1 truly at the same time, S1 by hopping (best effort).
    int numConcurrentLinkModes() { return 3; }
    bool canSetLinkModes(LinkModeSet lms)
    {
        if (lms.empty()) return false;
        return lms.asBits() == Any_bit || supportedLinkModes().hasAll(lms);
    }
    void processSerialData();
    bool sendTelegram(LinkMode lm, TelegramFormat format, vector<uchar> &content);
    void simulate();

    WMBusEFR32(string alias, string eui64, shared_ptr<SerialDevice> serial, shared_ptr<SerialCommunicationManager> manager);
    ~WMBusEFR32() { }

private:

    LinkModeSet link_modes_ {};
    vector<uchar> read_buffer_;
    string eui64_;
    // Prefix of the reply to the command in progress, eg "OK" or "ID:".
    string expected_response_;
    string response_;

    string command(const string &cmd, const string &expected);
    void handleLine(const string &line);
    void handleRX(const string &line);
};

shared_ptr<BusDevice> openEFR32(Detected detected, shared_ptr<SerialCommunicationManager> manager, shared_ptr<SerialDevice> serial_override)
{
    string bus_alias = detected.specified_device.bus_alias;
    int bps = detected.found_bps ? detected.found_bps : EFR32_DEFAULT_BPS;
    if (serial_override)
    {
        if (!serial_override->setSerialSettings(bps, PARITY::NONE)) return nullptr;
        WMBusEFR32 *imp = new WMBusEFR32(bus_alias, detected.found_device_id, serial_override, manager);
        imp->markAsNoLongerSerial();
        return shared_ptr<BusDevice>(imp);
    }

    string device = detected.found_file;
    auto serial = manager->createSerialDeviceTTY(device.c_str(), bps, PARITY::NONE, "efr32");
    WMBusEFR32 *imp = new WMBusEFR32(bus_alias, detected.found_device_id, serial, manager);
    return shared_ptr<BusDevice>(imp);
}

WMBusEFR32::WMBusEFR32(string alias, string eui64, shared_ptr<SerialDevice> serial, shared_ptr<SerialCommunicationManager> manager) :
    BusDeviceCommonImplementation(alias, DEVICE_EFR32, manager, serial, true), eui64_(eui64)
{
    cached_device_id_ = eui64;
    reset();
}

// Send a command line and wait for the reply line that starts with expected
// (or ERR). Returns the reply, or "" on timeout.
string WMBusEFR32::command(const string &cmd, const string &expected)
{
    LOCK_WMBUS_EXECUTING_COMMAND(command);

    {
        LOCK_WMBUS_RECEIVING_BUFFER(command_start);
        expected_response_ = expected;
        response_ = "";
    }

    vector<uchar> msg(cmd.begin(), cmd.end());
    msg.push_back('\n');
    debug("(efr32) send \"%s\"\n", cmd.c_str());
    // Expect the reply before sending, so that a fast reply is not lost.
    expectResponse(EFR32_RESPONSE);
    bool ok = serial()->send(msg);
    if (ok) ok = waitForResponse(EFR32_RESPONSE);

    string r;
    {
        LOCK_WMBUS_RECEIVING_BUFFER(command_done);
        expected_response_ = "";
        if (ok) r = response_;
    }
    debug("(efr32) reply \"%s\"\n", r.c_str());
    return r;
}

bool WMBusEFR32::ping()
{
    if (serial()->readonly()) return true; // Feeding from stdin or file.
    verbose("(efr32) ping\n");
    return startsWith(command("ID?", "ID:"), EFR32_ID_PREFIX);
}

string WMBusEFR32::getDeviceId()
{
    return eui64_;
}

string WMBusEFR32::getDeviceUniqueId()
{
    return eui64_;
}

LinkModeSet WMBusEFR32::getLinkModes()
{
    return link_modes_;
}

void WMBusEFR32::deviceReset()
{
    // The common code in wmbus.cc reset() opens the serial device
    // and sets the link modes.
}

bool WMBusEFR32::deviceSetLinkModes(LinkModeSet lms)
{
    if (serial()->readonly()) return true; // Feeding from stdin or file.

    if (!canSetLinkModes(lms))
    {
        string modes = lms.hr();
        errorAndExit(EXIT_BUS_DEVICE_ERROR, "(efr32) setting link mode(s) %s is not supported\n", modes.c_str());
    }

    const bool listen_s = lms.has(LinkMode::S1) || lms.has(LinkMode::S1m);
    string modes;
    if (lms.has(LinkMode::C1)) modes += "C1,";
    if (lms.has(LinkMode::T1)) modes += "T1,";
    if (listen_s) modes += "S1,";
    modes.pop_back();

    string r = command("MODES=" + modes, "OK");
    if (r != "OK")
    {
        warning("(efr32) setting link modes %s failed: \"%s\"\n", modes.c_str(), r.c_str());
        return false;
    }

    if (listen_s && (lms.has(LinkMode::C1) || lms.has(LinkMode::T1)))
    {
        warning("(efr32) listening to s1 together with c1/t1 hops between two frequencies,\n"
                "(efr32) some telegrams will be missed. Listen to s1 alone if possible.\n");
    }

    verbose("(efr32) link modes set to %s\n", modes.c_str());
    link_modes_ = lms;
    return true;
}

// The link and frame format to send with, as in the TX: command, or "" if the
// dongle cannot send in this link mode. The dongle returns to the configured
// listening modes by itself after sending.
static string efr32SendLink(LinkMode lm)
{
    // To a meter. C2 uses frame format B, like the im871a.
    if (lm == LinkMode::C2) return "C2:B";
    if (lm == LinkMode::T2) return "T2:A";
    if (lm == LinkMode::S2) return "S2:A";
    // As a meter. S1m and S2 are the same on air. S1 needs a long preamble
    // which the dongle does not send.
    if (lm == LinkMode::C1) return "C1:A";
    if (lm == LinkMode::T1) return "T1:A";
    if (lm == LinkMode::S1m) return "S2:A";
    return "";
}

// The size of a whole frame, CRCs included, according to its L field.
// Returns 0 if the L field is too small.
static size_t efr32FrameSize(char format, uchar l)
{
    // Frame format B: the L field counts the CRCs.
    if (format == 'B') return l < 11 ? 0 : (size_t)l+1;
    // Frame format A: a CRC after the first 10 bytes and after each block of up to 16 bytes.
    return l < 9 ? 0 : (size_t)l+1 + 2*(1+(l-9+15)/16);
}

// Add the L field and the CRCs to the content, which starts with the C field.
static vector<uchar> efr32BuildFrame(char format, const vector<uchar> &content)
{
    size_t size = content.size()+1;
    // Frame format A has blocks of 10,16,16... bytes, B has blocks of 126 bytes and the rest.
    size_t block = format == 'A' ? 10 : 126;
    size_t next_block = format == 'A' ? 16 : 126;

    vector<uchar> data;
    data.push_back((uchar)content.size());
    if (format == 'B') data[0] += size <= block ? 2 : 4;
    data.insert(data.end(), content.begin(), content.end());

    vector<uchar> frame;
    for (size_t pos = 0; pos < size; )
    {
        size_t len = min(block, size-pos);
        uint16_t crc = crc16_EN13757(&data[pos], len);
        frame.insert(frame.end(), data.begin()+pos, data.begin()+pos+len);
        frame.push_back(crc >> 8);
        frame.push_back(crc & 0xff);
        pos += len;
        block = next_block;
    }
    return frame;
}

bool WMBusEFR32::sendTelegram(LinkMode lm, TelegramFormat format, vector<uchar> &content)
{
    if (serial()->readonly()) return true; // Feeding from stdin or file.

    if (format != TelegramFormat::WMBUS_C_FIELD)
    {
        // With wmbus_ci_field the dongle must add its own address, but it has none.
        warning("(efr32) cannot use telegram format %s for sending, use wmbus_c_field\n", toString(format));
        return false;
    }

    string link = efr32SendLink(lm);
    if (link == "")
    {
        warning("(efr32) cannot send using link mode %s, use c1,c2,s1m,s2,t1 or t2\n", toString(lm));
        return false;
    }

    // The content starts with the C, M and A fields, which are 9 bytes.
    if (content.size() < 9 || content.size() > 250)
    {
        warning("(efr32) cannot send %zu bytes, must be 9 to 250 bytes starting with the c field\n", content.size());
        return false;
    }

    // The dongle checks the CRCs before sending, to catch serial line errors.
    vector<uchar> frame = efr32BuildFrame(link.back(), content);

    string r = command("TX:" + link + ":" + bin2hex(frame), "TX:");
    if (!startsWith(r, "TX:OK"))
    {
        if (r == "TX:ERR:DUTY")
        {
            warning("(efr32) telegram not sent, the duty cycle limit for link mode %s is reached\n", toString(lm));
        }
        else
        {
            warning("(efr32) sending telegram failed: \"%s\"\n", r.c_str());
        }
        return false;
    }

    verbose("(efr32) sent telegram using link mode %s\n", toString(lm));
    return true;
}

void WMBusEFR32::simulate()
{
}

void WMBusEFR32::processSerialData()
{
    vector<uchar> data;

    // Receive and accumulate serial data until full lines have been received.
    serial()->receive(&data);

    LOCK_WMBUS_RECEIVING_BUFFER(processSerialData);

    read_buffer_.insert(read_buffer_.end(), data.begin(), data.end());

    for (;;)
    {
        auto eol = std::find(read_buffer_.begin(), read_buffer_.end(), '\n');
        if (eol == read_buffer_.end())
        {
            // The longest line is an RX line with a 290 byte frame, well below 1024.
            if (read_buffer_.size() > 1024)
            {
                debug("(efr32) dropping %zu bytes without end of line\n", read_buffer_.size());
                read_buffer_.clear();
            }
            break;
        }
        string line(read_buffer_.begin(), eol);
        read_buffer_.erase(read_buffer_.begin(), eol + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        handleLine(line);
    }
}

void WMBusEFR32::handleLine(const string &line)
{
    if (line.empty()) return;

    if (startsWith(line, "RX:"))
    {
        handleRX(line);
        return;
    }
    if (line[0] == '#')
    {
        debug("(efr32) log %s\n", line.c_str());
        return;
    }
    if (expected_response_ != "" && (startsWith(line, expected_response_) || startsWith(line, "ERR")))
    {
        response_ = line;
        notifyResponseIsHere(EFR32_RESPONSE);
        return;
    }
    verbose("(efr32) says \"%s\"\n", line.c_str());
}

// RX:<ts_us>:<rssi_dbm>:<C|T|S>:<A|B>:<hex>
void WMBusEFR32::handleRX(const string &line)
{
    vector<string> f = splitString(line, ':');
    if (f.size() != 6 || f[3].size() != 1 || f[4].size() != 1)
    {
        warning("(efr32) malformed line \"%s\"\n", line.c_str());
        return;
    }

    LinkMode lm = LinkMode::UNKNOWN;
    switch (f[3][0])
    {
    case 'C': lm = LinkMode::C1; break;
    case 'T': lm = LinkMode::T1; break;
    case 'S': lm = LinkMode::S1; break;
    default:
        warning("(efr32) unknown link mode \"%s\" in \"%s\"\n", f[3].c_str(), line.c_str());
        return;
    }

    vector<uchar> frame;
    if (!hex2bin(f[5], &frame) || frame.empty())
    {
        warning("(efr32) bad hex in \"%s\"\n", line.c_str());
        return;
    }

    // Each CRC covers one block only, so a lost block shows only in the length.
    if ((f[4] == "A" || f[4] == "B") && frame.size() != efr32FrameSize(f[4][0], frame[0]))
    {
        warning("(efr32) wrong length in \"%s\"\n", line.c_str());
        return;
    }

    bool ok = false;
    if (f[4] == "A") ok = trimCRCsFrameFormatA(frame);
    else if (f[4] == "B") ok = trimCRCsFrameFormatB(frame);
    else
    {
        warning("(efr32) unknown frame format \"%s\" in \"%s\"\n", f[4].c_str(), line.c_str());
        return;
    }
    if (!ok)
    {
        // The firmware checks the CRCs before sending, so this is a serial line error.
        warning("(efr32) crc error in \"%s\"\n", line.c_str());
        return;
    }

    int rssi_dbm = atoi(f[2].c_str());
    debug("(efr32) received mode %s frame format %s rssi %d dbm\n", f[3].c_str(), f[4].c_str(), rssi_dbm);
    AboutTelegram about("efr32", rssi_dbm, lm, FrameType::WMBUS);
    handleTelegram(about, frame);
}

static int efr32Bps(Detected *detected)
{
    if (detected->specified_device.bps.empty()) return EFR32_DEFAULT_BPS;
    int bps = atoi(detected->specified_device.bps.c_str());
    return bps > 0 ? bps : EFR32_DEFAULT_BPS;
}

AccessCheck detectEFR32(Detected *detected, shared_ptr<SerialCommunicationManager> manager)
{
    int bps = efr32Bps(detected);

    // Ask for the identity and expect a very specific answer.
    auto serial = manager->createSerialDeviceTTY(detected->found_file.c_str(), bps, PARITY::NONE, "detect efr32");
    serial->disableCallbacks();
    bool ok = serial->open(false);
    if (!ok) return AccessCheck::NoSuchDevice;

    string id;
    for (int i=0; i<3 && id == ""; ++i)
    {
        // The leading newline ends any partial line left by earlier probes.
        vector<uchar> msg = { '\n', 'I', 'D', '?', '\n' };
        if (!serial->send(msg))
        {
            serial->close();
            verbose("(efr32) are you there? no\n");
            return AccessCheck::NoSuchDevice;
        }

        // Received telegrams (RX: lines) can arrive before the reply.
        vector<uchar> all;
        string resp;
        for (int w=0; w<5 && id == ""; ++w)
        {
            usleep(100*1000);
            vector<uchar> data;
            serial->receive(&data);
            all.insert(all.end(), data.begin(), data.end());
            resp.append(data.begin(), data.end());
            size_t p = resp.find(EFR32_ID_PREFIX);
            if (p != string::npos)
            {
                size_t e = resp.find('\n', p);
                if (e != string::npos) id = resp.substr(p, e - p);
            }
        }
        debug("(efr32) probe response \"%s\"\n", safeString(all).c_str());
    }

    serial->close();

    if (id == "")
    {
        verbose("(efr32) are you there? no\n");
        return AccessCheck::NoProperResponse;
    }
    if (id.back() == '\r') id.pop_back();

    // ID:wmbus-efr32:<protocol>:<fw>:<board>:<chip>:<eui64>[:CTUNE_MISSING]
    vector<string> f = splitString(id, ':');
    if (f.size() < 7)
    {
        warning("(efr32) cannot parse \"%s\"\n", id.c_str());
        return AccessCheck::NoProperResponse;
    }
    if (atoi(f[2].c_str()) < 2)
    {
        warning("(efr32) firmware speaks protocol %s, version 2 or later is needed\n", f[2].c_str());
        return AccessCheck::NoProperResponse;
    }
    if (f.size() > 7 && f[7] == "CTUNE_MISSING")
    {
        warning("(efr32) the dongle has no crystal calibration (CTUNE), reception might be poor\n");
    }

    detected->setAsFound(f[6], BusDeviceType::DEVICE_EFR32, bps, false, detected->specified_device.linkmodes);

    verbose("(efr32) are you there? yes, %s firmware %s on %s (%s)\n",
            f[6].c_str(), f[3].c_str(), f[4].c_str(), f[5].c_str());
    return AccessCheck::AccessOK;
}
