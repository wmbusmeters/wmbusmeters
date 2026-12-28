// Copyright (C) 2026 Fredrik Öhrström (gpl-3.0-or-later)
// Defines documented in the User manual Metis-e Wireless M-Bus 2609051183000, version 1.4.

#ifndef WMBUS_METISE_H
#define WMBUS_METISE_H

#include"wmbus.h"

#include<vector>

// Every frame is: STX cmd len_lsb len_msb payload cs
// where cs is the xor of all preceding bytes, including the STX.
#define METISE_STX 0x02
#define METISE_FRAME_OVERHEAD 5

#define METISE_CMD_DATAEX_REQ       0x01
#define METISE_CMD_DATARX_START_REQ 0x02
#define METISE_CMD_DATARX_STOP_REQ  0x03
#define METISE_CMD_SET_REQ          0x04
#define METISE_CMD_GET_REQ          0x05
#define METISE_CMD_RESET_REQ        0x06
#define METISE_CMD_STANDBY_REQ      0x07
#define METISE_CMD_SHUTDOWN_REQ     0x08
#define METISE_CMD_FACTORYRESET_REQ 0x10
#define METISE_CMD_SETRAM_REQ       0x12
#define METISE_CMD_GETRAM_REQ       0x13
// A confirmation is the request command | 0x40.
#define METISE_CNF                  0x40
#define METISE_CMD_DATAEX_IND       0x81
#define METISE_CMD_RESET_IND        0x86
#define METISE_CMD_STANDBY_IND      0x87

// The payload of every command is a sequence of options: option len value.
#define METISE_OPT_STATUS          0x01
#define METISE_OPT_RXMODE          0x03
#define METISE_OPT_TXMODE          0x04
#define METISE_OPT_FRAMEFORMAT     0x05
#define METISE_OPT_DATA            0x06
#define METISE_OPT_ROLE            0x07
#define METISE_OPT_PARAMETERINDEX  0x09
#define METISE_OPT_UART_BAUDRATE   0x0A
#define METISE_OPT_TXPOWER         0x0B
#define METISE_OPT_CFGFLAGS        0x0C
#define METISE_OPT_RSSI            0x0D
#define METISE_OPT_TIMESTAMP       0x0E
#define METISE_OPT_FACTORYSETTINGS 0x80
#define METISE_OPT_FWVERSION       0x81

#define METISE_STATUS_OK          0x00
#define METISE_STATUS_WRONG_STATE 0x06

#define METISE_ROLE_METER   0x01
#define METISE_ROLE_GATEWAY 0x02

// Values of the wMBus_RxMode option.
#define METISE_RXMODE_S  0x00
#define METISE_RXMODE_T  0x02
#define METISE_RXMODE_CT 0x03
#define METISE_RXMODE_C  0x05

#define METISE_CFGFLAGS_RSSI      0x01
#define METISE_CFGFLAGS_TIMESTAMP 0x02

// The product identifier found in the factory settings of a Metis-e.
#define METISE_PRODUCT_ID 0x0C

#define METISE_DEFAULT_BPS 115200

// Xor of len bytes starting at offset.
uchar metiseChecksum(const std::vector<uchar> &data, size_t offset, size_t len);

// Build a complete frame with STX, length and checksum around the options.
void buildMetisERequest(uchar cmd, const std::vector<uchar> &options, std::vector<uchar> &request);

// Look for a frame at the start of data. Leading bytes that cannot start a frame,
// and frames with a bad checksum, are counted in skipped; the caller removes
// skipped + frame_length bytes. The payload (the options) is copied into payload.
FrameStatus checkMetisEFrame(const std::vector<uchar> &data,
                             size_t *skipped,
                             size_t *frame_length,
                             int *cmd,
                             std::vector<uchar> &payload);

// Find the value of an option in an options payload. Return false if not found
// or if the options are malformed.
bool findMetisEOption(const std::vector<uchar> &options, uchar option, std::vector<uchar> *value);

// Decode the options of a CMD_DATAEX_IND into a wmbus frame that begins with
// the length byte (the module strips the L-field and the dll crcs), the rssi
// and the link mode of the received telegram.
bool decodeMetisEDataInd(const std::vector<uchar> &options,
                         std::vector<uchar> &frame,
                         int *rssi_dbm,
                         LinkMode *link_mode);

// Map a set of link modes to a wMBus_RxMode value, return -1 if the
// combination cannot be received at the same time.
int metisERxMode(LinkModeSet lms);

#endif
