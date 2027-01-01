/*
 Copyright (C) 2017-2022 Fredrik Öhrström (gpl-3.0-or-later)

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

#ifndef WMBUS_H
#define WMBUS_H

#include"access_check.h"
#include"address.h"
#include"dvparser.h"
#include"manufacturers.h"
#include"serial.h"
#include"translatebits.h"

#include"wmbus/link_mode.h"

#include<inttypes.h>
#include<map>
#include<set>
#include<unordered_map>

// Check and remove the data link layer CRCs from a wmbus telegram.
// If the CRCs do not pass the test, return false.
void removeAnyDLLCRCs(std::vector<uchar> &payload);
bool trimCRCsFrameFormatA(std::vector<uchar> &payload);
bool trimCRCsFrameFormatB(std::vector<uchar> &payload);

#define LIST_OF_MBUS_DEVICES \
    X(UNKNOWN,unknown,false,false,detectUNKNOWN)     \
    X(MBUS,mbus,true,false,detectMBUS)               \
    X(AUTO,auto,false,false,detectAUTO)              \
    X(AMB8465,amb8465,true,false,detectAMB8465AMB3665)\
    X(AMB3665,amb3665,true,false,detectSKIP)         \
    X(CUL,cul,true,false,detectCUL)                  \
    X(EFR32,efr32,true,false,detectEFR32)            \
    X(IM871A,im871a,true,false,detectIM871AIM170A)   \
    X(IM170A,im170a,true,false,detectSKIP)           \
    X(IU891A,iu891a,true,false,detectIU891A)         \
    X(METISE,metise,true,false,detectMETISE)         \
    X(RAWTTY,rawtty,true,false,detectRAWTTY)         \
    X(HEXTTY,hextty,true,false,detectSKIP)           \
    X(XMQTTY,xmqtty,true,false,detectSKIP)         \
    X(RC1180,rc1180,true,false,detectRC1180)         \
    X(RTL433,rtl433,false,true,detectRTL433)         \
    X(RTLWMBUS,rtlwmbus,false,true,detectRTLWMBUS)   \
    X(IU880B,iu880b,true,false,detectSKIP)         \
    X(SOCKET,socket,false,false,detectSKIP)       \
    X(SIMULATION,simulation,false,false,detectSIMULATION)

enum BusDeviceType {
#define X(name,text,tty,rtlsdr,detector) DEVICE_ ## name,
LIST_OF_MBUS_DEVICES
#undef X
};

enum class TelegramFormat
{
    UNKNOWN,
    WMBUS_C_FIELD, // The payload begins with the c-field
    WMBUS_CI_FIELD, // The payload begins with the ci-field (ie the c-field + dll is auto-prefixed.)
    MBUS_SHORT_FRAME, // Short mbus frame (ie ack etc)
    MBUS_LONG_FRAME // Long mbus frame (ie data frame)
};
const char *toString(TelegramFormat format);
TelegramFormat toTelegramFormat(const char *s);

enum class DeviceMode
{
    UNKNOWN,
    OTHER,
    METER
};
const char *toString(DeviceMode mode);
DeviceMode toDeviceMode(const char *s);

enum class OutputFormat
{
    NONE, PLAIN, TERMINAL, JSON, HTML
};

enum class TelegramDetails
{
    // Add details to the telegram that describe the fields.
    // Do this: never or when the fields change, typically when another type of
    // telegram has arrived from the meter, this includes the first telegram.
    // Some meters sends a status update once per day and meter values every 60 seconds.
    // Since we want to create auto-discovery messages, these have to be updated when
    // the status update arrives. Only for some simpler meters do we know exactly
    // what fields will be sent, the driver handles all possible fields.
    // So by adding details whenever there are new fields from the meter,
    // we can capture the necessary information dynamically.
    // Always send the details, could very well be used, but I still
    // like somewhat concise data sending, sending the details does take 10 times or more space
    // than the telegram itself.
    NEVER, ONCHANGE, ALWAYS
};

bool usesTTY(BusDeviceType t);
bool usesRTLSDR(BusDeviceType t);
const char *toString(BusDeviceType t);
const char *toLowerCaseString(BusDeviceType t);
BusDeviceType toBusDeviceType(std::string &t);

struct AboutTelegram;

// An identical telegram that arrives this many seconds after the first one is not a duplicate.
#define DEFAULT_IGNORE_DUPLICATES_TIME_LIMIT (5*60)

void setIgnoreDuplicateTelegrams(bool idt);
void setIgnoreDuplicatesTimeLimit(int seconds);
// Returns true if this wmbus telegram is identical to a recently seen telegram and should be dropped.
// If not, then the telegram is remembered.
bool isDuplicateTelegram(AboutTelegram &about, std::vector<uchar> &frame);
// Used by isDuplicateTelegram, now is seconds from a monotonic clock.
bool seenThisTelegramBefore(std::vector<uchar> &frame, int64_t now);
void setTelegramDetails(TelegramDetails td);
TelegramDetails getTelegramDetails();
void setAddTelegramHex(bool b);
bool getAddTelegramHex();
void setAddTelegramStructured(bool b);
bool getAddTelegramStructured();

// A specified bus device is supplied on the command line or in the config file.
// It has this format "alias=file:type[id](extras):fq:bps:linkmods:CMD(command)"
struct SpecifiedDevice
{
    std::string bus_alias; // A bus alias, necessary for C2/T2 meters and mbus.
    int index; // 0,1,2,3 the order on the command line / config file.
    std::string file; // simulation_meter.txt, stdin, file.raw, /dev/ttyUSB0
    std::string hex; // a hex string supplied on the command line becomes a hex simulation.
    bool is_tty{}, is_stdin{}, is_file{}, is_simulation{}, is_hex_simulation{};
    BusDeviceType type; // im871a, rtlwmbus
    std::string id; // 12345678 for wmbus dongles or 0,1 for rtlwmbus indexes.
    std::string extras; // Extra device specific settings.
    std::string fq; // 868.95M
    std::string bps; // 9600
    LinkModeSet linkmodes; // c1,t1,s1
    std::string command; // command line of background process that streams data into wmbusmeters

    bool handled {}; // Set to true when this device has been detected/handled.
    time_t last_alarm {}; // Last time an alarm was sent for this device not being found.

    void clear();
    std::string str();
    bool parse(std::string &s);
    static bool isLikelyDevice(std::string &s);
};

struct Detected
{
    SpecifiedDevice specified_device {}; // Device as specified from the command line / config file.

    std::string found_file; // The device file to use.
    std::string found_hex;  // An immediate hex string is supplied.
    std::string found_device_id; // An "unique" identifier, typically the id used by the dongle as its own wmbus id, if it transmits.
    BusDeviceType found_type {};  // IM871A, AMB8465 etc.
    int found_bps {}; // Serial speed of tty.
    bool found_tty_override {};

    void setSpecifiedDevice(SpecifiedDevice sd)
    {
        specified_device = sd;
    }

    void setAsFound(std::string id, BusDeviceType t, int b, bool to, LinkModeSet clm)
    {
        found_device_id = id;
        found_type = t;
        found_bps = b;
        found_tty_override = to;
    }

    std::string str()
    {
        return found_file+":"+std::string(toString(found_type))+"["+found_device_id+"]"+":"+std::to_string(found_bps)+"/"+std::to_string(found_tty_override);
    }
};

enum class CI_TYPE
{
    ELL, NWL, AFL, TPL
};

enum class TPL_LENGTH
{
    NONE, SHORT, LONG
};

#define CC_B_BIDIRECTIONAL_BIT 0x80
#define CC_RD_RESPONSE_DELAY_BIT 0x40
#define CC_S_SYNCH_FRAME_BIT 0x20
#define CC_R_RELAYED_BIT 0x10
#define CC_P_HIGH_PRIO_BIT 0x08

// Bits 31-29 in SN, ie 0xc0 of the final byte in the stream,
// since the bytes arrive with the least significant first
// aka little endian.
#define SN_ENC_BITS 0xc0

#define LIST_OF_ELL_SECURITY_MODES \
    X(NoSecurity, 0) \
    X(AES_CTR, 1) \
    X(RESERVED, 2)

enum class ELLSecurityMode {
#define X(name,nr) name,
LIST_OF_ELL_SECURITY_MODES
#undef X
};

int toInt(ELLSecurityMode esm);
const char *toString(ELLSecurityMode esm);
ELLSecurityMode fromIntToELLSecurityMode(int i);

#define LIST_OF_TPL_SECURITY_MODES \
    X(NoSecurity, 0) \
    X(MFCT_SPECIFIC, 1) \
    X(DES_NO_IV_DEPRECATED, 2) \
    X(DES_IV_DEPRECATED, 3) \
    X(SPECIFIC_4, 4) \
    X(AES_CBC_IV, 5) \
    X(RESERVED_6, 6) \
    X(AES_CBC_NO_IV, 7) \
    X(AES_CTR_CMAC, 8) \
    X(AES_CGM, 9) \
    X(AES_CCM, 10) \
    X(RESERVED_11, 11) \
    X(RESERVED_12, 12) \
    X(SPECIFIC_13, 13) \
    X(RESERVED_14, 14) \
    X(SPECIFIC_15, 15) \
    X(SPECIFIC_16_31, 16)

enum class TPLSecurityMode {
#define X(name,nr) name,
LIST_OF_TPL_SECURITY_MODES
#undef X
};

int toInt(TPLSecurityMode tsm);
TPLSecurityMode fromIntToTPLSecurityMode(int i);
const char *toString(TPLSecurityMode tsm);

// TPL status byte, standard-defined bits 0-4 (bits 5-7 are mfct specific).
// name, mask, value: bit(s) are set when (sts & mask) == value.
#define LIST_OF_TPL_STATUS_BITS \
    X(BUSY,             0x03, 0x01) /* meter busy, cannot respond */ \
    X(ERROR,            0x03, 0x02) /* meter failed to understand a message sent to it, details via error reporting, EN13757-3:2018 §10 */ \
    X(ALARM,            0x03, 0x03) /* an abnormal condition, e.g. water is continuously running */ \
    X(POWER_LOW,        0x04, 0x04) \
    X(PERMANENT_ERROR,  0x08, 0x08) \
    X(TEMPORARY_ERROR,  0x10, 0x10)

enum class TPLStatusBit {
#define X(name,mask,value) name,
LIST_OF_TPL_STATUS_BITS
#undef X
};

const char *toString(TPLStatusBit b);

#define LIST_OF_AFL_AUTH_TYPES \
    X(NoAuth, 0, 0)             \
    X(Reserved1, 1, 0)          \
    X(Reserved2, 2, 0)          \
    X(AES_CMAC_128_2, 3, 2)     \
    X(AES_CMAC_128_4, 4, 4)     \
    X(AES_CMAC_128_8, 5, 8)     \
    X(AES_CMAC_128_12, 6, 12)   \
    X(AES_CMAC_128_16, 7, 16)   \
    X(AES_GMAC_128_12, 8, 12)

enum class AFLAuthenticationType {
#define X(name,nr,len) name,
LIST_OF_AFL_AUTH_TYPES
#undef X
};

int toInt(AFLAuthenticationType aat);
AFLAuthenticationType fromIntToAFLAuthenticationType(int i);
const char *toString(AFLAuthenticationType aat);
int toLen(AFLAuthenticationType aat);

struct MeterKeys
{
    std::vector<uchar> confidentiality_key;
    std::vector<uchar> authentication_key;
    std::vector<std::vector<uchar>> default_keys; // Driver-level fallback keys tried when no meter key is configured.

    bool hasConfidentialityKey() { return confidentiality_key.size() > 0; }
    bool hasAuthenticationKey() { return authentication_key.size() > 0; }
};

enum class FrameType
{
    WMBUS,
    MBUS,
    HAN
};

const char *toString(FrameType ft);

struct AboutTelegram
{
    // wmbus device used to receive this telegram. If the telegram was extracted from another telegram,
    // then this is the driver and address of the outer telegram, followed by the device that received it,
    // eg "lse_bridge 00406057.M=LSE.V=f0.T=db via im871a[12345678]"
    std::string device;
    // The device's opinion of the rssi, best effort conversion into the dbm scale.
    // -100 dbm = 0.1 pico Watt to -20 dbm = 10 micro W
    // Measurements smaller than -100 and larger than -10 are unlikely.
    int rssi_dbm {};
    // If the LinkMode is known, then it is stored here.
    LinkMode link_mode {};
    // WMBus or MBus
    FrameType type {};
    // Set when this telegram has been logged by logTelegram.
    bool logged {};
    // Set when the telegram is handled by a temporary meter, only to extract the inner telegram.
    bool only_extract {};
    // Guard against infinite recursion when ExtractAsTelegram re-injects frames.
    int extract_depth {};
    // time the telegram was received
    time_t timestamp;

    AboutTelegram(std::string dv, int rs, LinkMode lm, FrameType t, time_t ts = 0) : device(dv), rssi_dbm(rs), link_mode(lm), type(t), timestamp(ts) {}
    AboutTelegram() {}

    // Only a radio device supplies an rssi, a wired M-Bus device does not.
    bool hasRssi() { return type == FrameType::WMBUS; }
};

// Mark understood bytes as either PROTOCOL, ie dif vif, acc and other header bytes.
// Or CONTENT, ie the value fields found inside the transport layer.
enum class KindOfData
{
    PROTOCOL, CONTENT
};

// Content can be not understood at all NONE, partially understood PARTIAL when typically bitsets have
// been partially decoded, or FULL when the volume or energy field is by itself complete.
// Encrypted if it yet decrypted. Compressed and no format signature is known.
enum class Understanding
{
    NONE, ENCRYPTED, COMPRESSED, PARTIAL, FULL
};

struct Explanation
{
    int pos {};
    int len {};
    std::string info;
    std::string ixml_parse;
    KindOfData kind {};
    Understanding understanding {};

    Explanation(int p, int l, const std::string &i, KindOfData k, Understanding u) :
        pos(p), len(l), info(i), kind(k), understanding(u) {}
};

struct Meter;

struct Telegram
{
private:
    Telegram(Telegram&t) { }

public:
    Telegram() = default;

    AboutTelegram about;

    Meter *meter {};

    // If set to true then this telegram should be trigger updates.
    bool discard {};

    // If a warning is printed mark this.
    bool triggered_warning {};

    // If additional errors were detected during decoding.
    // Typically for REQUIRED IXML fields that fail to parse.
    std::string decoding_errors;

    // The different addresses found,
    // the first is the dll_id_mvt, ell_id_mvt, nwl_id_mvt, and the last is the tpl_id_mvt.
    std::vector<Address> addresses;

    // If decryption failed, set this to true, to prevent further processing.
    bool decryption_failed {};

    // DLL
    int dll_len {}; // The length of the telegram, 1 byte.
    int dll_c {};   // 1 byte control code, SND_NR=0x44

    uchar dll_mfct_b[2]; //  2 bytes
    int dll_mfct {};

    uchar mbus_primary_address; // Single byte address 0-250 for mbus devices.
    uchar mbus_ci; // MBus control information field.

    std::vector<uchar> dll_a; // A field 6 bytes
    // The 6 a field bytes are composed of 4 id bytes, version and type.
    uchar dll_id_b[4] {};    // 4 bytes, address in BCD = 8 decimal 00000000...99999999 digits.
    std::vector<uchar> dll_id; // 4 bytes, human readable order.
    uchar dll_version {}; // 1 byte
    uchar dll_type {}; // 1 byte

    // ELL
    uchar ell_ci {}; // 1 byte
    uchar ell_cc {}; // 1 byte
    uchar ell_acc {}; // 1 byte
    uchar ell_sn_b[4] {}; // 4 bytes
    int   ell_sn {}; // 4 bytes
    uchar ell_sn_session {}; // 4 bits
    int   ell_sn_time {}; // 25 bits
    uchar ell_sn_sec {}; // 3 bits
    ELLSecurityMode ell_sec_mode {}; // Based on 3 bits from above.
    uchar ell_pl_crc_b[2] {}; // 2 bytes
    uint16_t ell_pl_crc {}; // 2 bytes

    uchar ell_mfct_b[2] {}; // 2 bytes;
    int   ell_mfct {};
    bool  ell_id_found {};
    uchar ell_id_b[6] {}; // 4 bytes;
    uchar ell_version {}; // 1 byte
    uchar ell_type {};  // 1 byte

    // NWL
    int nwl_ci {}; // 1 byte

    // AFL
    uchar afl_ci {}; // 1 byte
    uchar afl_len {}; // 1 byte
    uchar afl_fc_b[2] {}; // 2 byte fragmentation control
    uint16_t afl_fc {};
    uchar afl_mcl {}; // 1 byte message control

    bool afl_ki_found {};
    uchar afl_ki_b[2] {}; // 2 byte key information
    uint16_t afl_ki {};

    bool afl_counter_found {};
    uchar afl_counter_b[4] {}; // 4 bytes
    uint32_t afl_counter {};

    bool afl_mlen_found {};
    int afl_mlen {};

    bool must_check_mac {};
    std::vector<uchar> afl_mac_b;

    // TPL
    std::vector<uchar>::iterator tpl_start;
    int tpl_ci {}; // 1 byte
    int tpl_acc {}; // 1 byte
    int tpl_sts {}; // 1 byte
    int tpl_sts_offset {}; // Remember where the sts field is in the telegram, so
                           // that we can add more vendor specific decodings to it.
    int tpl_cfg {}; // 2 bytes
    TPLSecurityMode tpl_sec_mode {}; // Based on 5 bits extracted from cfg.
    int tpl_num_encr_blocks {};
    int tpl_encrypted_end_offset = -1; // Offset in frame where the encrypted part ends, if followed by unencrypted bytes.
    int tpl_cfg_ext {}; // 1 byte
    int tpl_kdf_selection {}; // 1 byte
    uchar tpl_counter_b[4] {}; // Message counter found in the security mode 10 cfg extension field. Used by the kdf.
    bool tpl_counter_found {}; // If set to true, then tpl_counter_b contains valid values.
    int tpl_ccm_tag_size {}; // Size of the security mode 10 authentication tag, located in the tpl trailer.
    std::vector<uchar> tpl_aad; // The tpl header bytes (ci..cfg ext) authenticated by the security mode 10 tag.
    bool tpl_ccm_tag_ok {}; // Set to true if the security mode 10 authentication tag matched the computed tag.
    std::vector<uchar> tpl_generated_key; // 16 bytes
    std::vector<uchar> tpl_generated_mac_key; // 16 bytes

    bool  tpl_id_found {}; // If set to true, then tpl_id_b contains valid values.
    std::vector<uchar> tpl_a; // A field 6 bytes
    // The 6 a field bytes are composed of 4 id bytes, version and type.
    uchar tpl_id_b[4] {}; // 4 bytes
    uchar tpl_mfct_b[2] {}; // 2 bytes
    int   tpl_mfct {};
    uchar tpl_version {}; // 1 bytes
    uchar tpl_type {}; // 1 bytes

    // The format signature is used for compact frames.
    int format_signature {};

    std::vector<uchar> frame; // Content of frame, potentially decrypted.
    std::vector<uchar> parsed;  // Parsed bytes with explanations.
    int header_size {}; // Size of headers before the APL content.
    int suffix_size {}; // Size of suffix after the APL content. Usually empty, but can be MACs!
    int mfct_0f_index = -1; // -1 if not found, else index of the 0f byte, if found, inside the difvif data after the header.
    int mfct_1f_index = -1; // -1 if not found, else index of the 1f byte, if found, then there are more records in the next telegram.
    int force_mfct_index = -1; // Force all data after this offset to be mfct specific. Used for meters not using 0f.
    bool permit_sanxing_609b_bug = false; // Set by the driver's transform_payload=buggy_sanxing_609B when this meter is used.
    void extractFrame(std::vector<uchar> *fr); // Extract to full frame.
    void extractPayload(std::vector<uchar> *pl); // Extract frame data containing the measurements, after the header and not the suffix.
    void extractMfctData(std::vector<uchar> *pl); // Extract frame data after the DIF 0x0F.

    bool handled {}; // Set to true, when a meter has accepted the telegram.

    bool parseHeader(std::vector<uchar> &input_frame);
    bool parse(std::vector<uchar> &input_frame, MeterKeys *mk, bool warn);

    bool parseMBUSHeader(std::vector<uchar> &input_frame);
    bool parseMBUS(std::vector<uchar> &input_frame, MeterKeys *mk, bool warn);

    bool parseWMBUSHeader(std::vector<uchar> &input_frame);
    bool parseWMBUS(std::vector<uchar> &input_frame, MeterKeys *mk, bool warn);

    bool parseHANHeader(std::vector<uchar> &input_frame);
    bool parseHAN(std::vector<uchar> &input_frame, MeterKeys *mk, bool warn);

    void addAddressMfctFirst(const std::vector<uchar>::iterator &pos);
    void addAddressIdFirst(const std::vector<uchar>::iterator &pos);

    void print();

    // A vector of indentations and explanations, to be printed
    // below the raw data bytes to explain the telegram content.
    std::vector<Explanation> explanations;
    void addExplanationAndIncrementPos(std::vector<uchar>::iterator &pos, int len, KindOfData k, Understanding u, const char* fmt, ...) __attribute__((format(printf, 6, 7)));
    void setExplanation(std::vector<uchar>::iterator &pos, int len, KindOfData k, Understanding u, const char* fmt, ...) __attribute__((format(printf, 6, 7)));
    void addMoreExplanation(int pos, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
    void addMoreExplanation(int pos, std::string json);
    void addIXMLExplanation(int pos, const char *ixml_parse);

    // Add an explanation of data inside manufacturer specific data.
    void addSpecialExplanation(int offset, int len, KindOfData k, Understanding u, const char* fmt, ...) __attribute__((format(printf, 6, 7)));
    void explainParse(std::string intro, int from);
    std::string analyzeParse(OutputFormat o, int *content_length, int *understood_content_length);

    bool parserWarns() { return parser_warns_; }
    bool isSimulated() { return is_simulated_; }
    bool beingAnalyzed() { return being_analyzed_; }
    void markAsSimulated() { is_simulated_ = true; }
    void markAsBeingAnalyzed() { being_analyzed_ = true; }

    // The actual content of the (w)mbus telegram. The DifVif entries.
    // Mapped from their key for quick access to their offset and content.
    std::unordered_map<std::string,std::pair<int,DVEntry>> dv_entries;

    std::string autoDetectPossibleDrivers();

    // part of original telegram bytes, only filled if pre-processing modifies it
    std::vector<uchar> original;

private:

    bool is_simulated_ {};
    bool being_analyzed_ {};
    bool parser_warns_ = true;
    MeterKeys *meter_keys {};

    // Fixes quirks from non-compliant meters to make telegram compatible with the standard
    void preProcess();

    bool parseMBusDLLandTPL(std::vector<uchar>::iterator &pos);

    bool parseDLL(std::vector<uchar>::iterator &pos);
    bool parseELL(std::vector<uchar>::iterator &pos);
    bool parseNWL(std::vector<uchar>::iterator &pos);
    bool parseAFL(std::vector<uchar>::iterator &pos);
    bool parseTPL(std::vector<uchar>::iterator &pos);

    void printDLL();
    void printELL();
    void printNWL();
    void printAFL();
    void printTPL();

    bool parse_TPL_72(std::vector<uchar>::iterator &pos);
    bool parse_TPL_73(std::vector<uchar>::iterator &pos);
    bool parse_TPL_78(std::vector<uchar>::iterator &pos);
    bool checkCompactFrameCRC(uint16_t expected_crc, uint16_t calculated_crc);
    bool parse_TPL_79(std::vector<uchar>::iterator &pos);
    bool parse_TPL_7A(std::vector<uchar>::iterator &pos);
    bool parse_TPL_7B(std::vector<uchar>::iterator &pos);
    bool alreadyDecryptedCBC(std::vector<uchar>::iterator &pos);
    bool stillEncryptedCBC(std::vector<uchar>::iterator pos);
    bool potentiallyDecrypt(std::vector<uchar>::iterator &pos);
    bool parseTPLConfig(std::vector<uchar>::iterator &pos);
    static std::string toStringFromELLSN(int sn);
    static std::string toStringFromTPLConfig(int cfg);
    static std::string toStringFromAFLFC(int fc);
    static std::string toStringFromAFLMC(int mc);

    bool parseShortTPL(std::vector<uchar>::iterator &pos);
    bool parseLongTPL(std::vector<uchar>::iterator &pos);
    bool checkMAC(std::vector<uchar> &frame,
                  std::vector<uchar>::iterator from,
                  std::vector<uchar>::iterator to,
                  std::vector<uchar> &mac,
                  std::vector<uchar> &mackey);

};

struct SendBusContent
{
    LinkMode link_mode;
    TelegramFormat format;
    std::string bus;
    std::string content;

    static bool isLikely(const std::string &s);
    bool parse(const std::string &s);
};

struct Meter;

struct BusDevice
{
    // Each bus can be given an alias name to be
    // referred to from meters.
    virtual std::string busAlias() = 0;

    // I wmbus device identifier consists of:
    // device:type[id] for example:
    // /dev/ttyUSB1:im871a[12345678]

    virtual std::string device() = 0;
    virtual BusDeviceType type() = 0;
    // The device id is the changeable id of the dongle.
    // For im871a,amb8465 it is the transmit address.
    // For rtlsdr it is the id set using rtl_eeprom.
    // Not all dongles have this.
    virtual std::string getDeviceId() = 0;
    // The im871a and amb8465 dongles does have a unique, immutable id as well.
    // Not all dongles have this.
    virtual std::string getDeviceUniqueId() = 0;
    // Human readable explanation of this device, eg: /dev/ttysUB0:im871a[12345678]:t1
    virtual std::string hr() = 0;
    virtual bool isSerial() = 0;

    virtual LinkModeSet getLinkModes() = 0;
    virtual DeviceMode deviceMode() = 0;
    virtual bool ping() = 0;
    virtual LinkModeSet supportedLinkModes() = 0;
    virtual int numConcurrentLinkModes() = 0;
    virtual bool canSetLinkModes(LinkModeSet lms) = 0;
    virtual void setLinkModes(LinkModeSet lms) = 0;
    virtual void setDeviceMode(DeviceMode mode) = 0;
    virtual void onTelegram(std::function<bool(AboutTelegram&,std::vector<uchar>)> cb) = 0;
    virtual bool sendTelegram(LinkMode link_mode, TelegramFormat format, std::vector<uchar> &content) = 0;
    virtual SerialDevice *serial() = 0;
    // Return true of the serial has been overridden, usually with stdin or a file.
    virtual bool serialOverride() = 0;
    virtual void simulate() = 0;
    // Return true if underlying device is ok and device in general seems to be working.
    virtual bool isWorking() = 0;
    // This will check if the wmbus devices needs a reset and then immediately perform the reset.
    virtual void checkStatus() = 0;
    // Close any underlying ttys or software and restart/reinitialize.
    // Return true if ok.
    virtual bool reset() = 0;
    // Set a dead-mans grip timeout, if no telegram is received
    // within seconds, then invoke reset(). However do not reset
    // when no activity is expected.
    virtual void setTimeout(int seconds, std::string expected_activity) = 0;
    // Set a regular interval for resetting the wmbus device.
    // Default is once ever 24 hours.
    virtual void setResetInterval(int seconds) = 0;
    // How long a reset waits for the closed device to shut down before reopening it.
    // Default 3000 ms for a real dongle, the tests set it to 0.
    virtual void setResetShutdownDelay(int milliseconds) = 0;
    // Close this device.
    virtual void close() = 0;
    // Remember how this device was detected.
    virtual void setDetected(Detected detected) = 0;
    virtual Detected *getDetected() = 0;

    virtual ~BusDevice() = 0;
};


Detected detectBusDeviceWithFileOrHex(SpecifiedDevice &specified_device,
                                      LinkModeSet default_linkmodes,
                                      std::shared_ptr<SerialCommunicationManager> manager);
Detected detectBusDeviceWithCommand(SpecifiedDevice &specified_device,
                                    LinkModeSet default_linkmodes,
                                    std::shared_ptr<SerialCommunicationManager> handler);


std::shared_ptr<BusDevice> openIM871A(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openIM170A(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openIU891A(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openIU880B(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openAMB8465(Detected detected,
                              std::shared_ptr<SerialCommunicationManager> manager,
                              std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openAMB3665(Detected detected,
                                  std::shared_ptr<SerialCommunicationManager> manager,
                                  std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openMETISE(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openRawTTY(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openHexTTY(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openXmqTTY(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openMBUS(Detected detected,
                           std::shared_ptr<SerialCommunicationManager> manager,
                           std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openRC1180(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openRTLWMBUS(Detected detected,
                               std::string bin_dir,
                               bool daemon,
                               std::shared_ptr<SerialCommunicationManager> manager,
                               std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openRTL433(Detected detected,
                             std::string bin_dir,
                             bool daemon,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openCUL(Detected detected,
                          std::shared_ptr<SerialCommunicationManager> manager,
                          std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openEFR32(Detected detected,
                          std::shared_ptr<SerialCommunicationManager> manager,
                          std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openSocket(Detected detected,
                             std::shared_ptr<SerialCommunicationManager> manager,
                             std::shared_ptr<SerialDevice> serial_override);
std::shared_ptr<BusDevice> openSimulator(Detected detected,
                                std::shared_ptr<SerialCommunicationManager> manager,
                                std::shared_ptr<SerialDevice> serial_override);

std::string manufacturer(int m_field);
std::string mediaType(int a_field_device_type, int m_field);
std::string mediaTypeJSON(int a_field_device_type, int m_field);
bool isCiFieldOfType(int ci_field, CI_TYPE type);
int ciFieldLength(int ci_field);
bool isCiFieldManufacturerSpecific(int ci_field);
std::string ciType(int ci_field);
std::string cType(int c_field);
bool isValidWMBusCField(int c_field);
bool isValidMBusCField(int c_field);
std::string ccType(int cc_field);
std::string difType(int dif);
double vifScale(int vif);
std::string vifKey(int vif); // E.g. temperature energy power mass_flow volume_flow
std::string vifUnit(int vif); // E.g. m3 c kwh kw MJ MJh
std::string vifType(int vif); // Long description
std::string vifeType(int dif, int vif, int vife); // Long description

// Decode only the standard defined bits in the tpl status byte. Ignore the top 3 bits.
// Return "OK" if sts == 0
std::string decodeTPLStatusByteOnlyStandardBits(uchar sts);
// Decode the standard bits and report the top 3 bits if set as for example: UNKNOWN_0x80
// Return "OK" if sts == 0
std::string decodeTPLStatusByteNoMfct(uchar sts);
// Decode the standard bits and translate the top 3 bits if set.
// Return "OK" if sts == 0
std::string decodeTPLStatusByteWithMfct(uchar sts, Translate::Lookup &lookup);

int difLenBytes(int dif);
// Number of data bytes announced by the LVAR byte after a variable length dif, -1 if reserved.
int lvarLenBytes(int lvar);
// The encoding the LVAR byte announces: text, bcd, negative_bcd, binary or reserved.
const char *lvarType(int lvar);
MeasurementType difMeasurementType(int dif);

std::string measurementTypeName(MeasurementType mt);

enum FrameStatus { PartialFrame, FullFrame, ErrorInFrame, TextAndNotFrame };
const char *toString(FrameStatus fs);


FrameStatus checkWMBusFrame(std::vector<uchar> &data,
                            size_t *frame_length,
                            int *payload_len_out,
                            int *payload_offset,
                            bool only_test);

FrameStatus checkMBusFrame(std::vector<uchar> &data,
                           size_t *frame_length,
                           int *payload_len_out,
                           int *payload_offset,
                           bool only_test);

AccessCheck reDetectDevice(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);

AccessCheck detectAUTO(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectAMB8465AMB3665(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
//AccessCheck detectAMB3665(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectCUL(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectEFR32(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectD1TC(Detected *detected, std::shared_ptr<SerialCommunicationManager> manager);
AccessCheck detectIM871AIM170A(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectIU891A(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectMETISE(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectIU880B(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectRAWTTY(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectMBUS(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectRC1180(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectRTL433(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectRTLWMBUS(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);
AccessCheck detectSKIP(Detected *detected, std::shared_ptr<SerialCommunicationManager> handler);

// Try to factory reset an AMB8465/AMB3665 by trying all possible serial speeds and
// restore to factory settings.
AccessCheck factoryResetAMB8465(std::string tty, std::shared_ptr<SerialCommunicationManager> handler, int *was_baud);
AccessCheck factoryResetAMB3665(std::string tty, std::shared_ptr<SerialCommunicationManager> handler, int *was_baud);

Detected detectBusDeviceOnTTY(std::string tty,
                              std::set<BusDeviceType> probe_for,
                              LinkModeSet desired_linkmodes,
                              std::shared_ptr<SerialCommunicationManager> handler,
                              std::string bps = std::string());

// Remember meters id/mfct/ver/type combos that we should only warn once for.
bool warned_for_telegram_before(Telegram *t, std::vector<uchar> &dll_a);

////////////////// MBUS

const char *mbusCField(uchar c_field);
const char *mbusCiField(uchar ci_field);

int genericifyMedia(int media);
bool isCloseEnough(int media1, int media2);


#endif
