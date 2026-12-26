# TODO

Known bugs, limitations and deferred work, each with a minimal repro. When an entry is done,
remove it here and add it to doc/HISTORY.md.

## A wired M-Bus meter that does not answer is polled every few seconds

`datetime_of_poll_` is only set when a telegram arrives (`triggerUpdate` in
`src/meters.cc`), so after a poll without a response `poll()` sends the next request at the
next regular checkup (every 2 seconds) instead of after the poll interval. A meter that is
gone is then polled continuously, each poll blocking the timer thread for the 5 second
timeout. With a pty that never answers:

```sh
wmbusmeters --verbose --pollinterval=60s MAIN=/dev/pts/N:mbus:2400 \
    MyTempMeter piigth:MAIN:mbus 100002842941011B NOKEY
# polls and prints "did not send a response!" 5 times in 30 seconds
```

Record the time of the poll attempt (perhaps with a shorter retry interval) separately
from the time of the last update.

## A late poll response is taken as the response to the next poll

The poll waits 5 seconds for the response. If the meter answers later, and the next poll
of the same meter has started (`ResponseWaiter::expect()`), the late telegram is accepted
as the answer to the new request, including its 0x1f "more records follow" flag. M-Bus has
no request id; the fcb bit could be used to tell the responses apart, or the receive
buffer could be drained before each poll. Rare, needs a meter that answers in 5-6 seconds.

## mkradio4a detects a Diehl (HYD) mvt although its manufacturer is Techem

`drivers/src/mkradio4a.xmq` has `manufacturer = Techem` but detects `mvt = HYD,fe,06`, which
breaks the rule that a driver belongs to one manufacturer. The mvt is real: the "Warm water"
test telegram (from the original 2022 driver, 7238c26b) is sent by a Techem radio module, dll
`TCH,95,37` (type 0x37, radio converter meter side), with the meter behind it in the tpl
header, `HYD,fe,06` (a Diehl/Hydrometer warm water meter). The payload is encrypted and laid
out by the Techem module. The converter's dll mvt cannot be used for detection, since the same
module also carries Wehrle meters (the weh_07 test with dll `TCH,95,37` and tpl `WEH,fe,07`).
The header comment "Diehl MK Radio 4a water meter" contradicts `manufacturer = Techem`.

```sh
build/wmbusmeters --analyze 4B44685036494600953772253895662423FE064E0030052F2F_4315A10000426CBF2C0F542CF2DD8BEC869511B2DB8301C3ABA390FB4FDB6F1144DA1F3897DD55F2AD0D194F68510FF8FADFB9
# dll mfct TCH type 0x37 ver 0x95, tpl mfct HYD type 0x06 ver 0xfe, auto driver mkradio4a
```

Decide one of: an exception to the rule, so that a meter behind a radio converter belongs to
the driver of the converter's manufacturer, which produces the payload (keep the mvt, fix the
comment, record a decision); move `HYD,fe,06` and its test to a new Diehl driver with the same
fields; or only fix and extend the comment. Related: the mkradio4a "BAR" test telegram (dll
`TCH,95,37`, tpl `WEH,fe,07`) is auto detected as weh_07, which decodes it the same as
mkradio4a (`target_m3`, `target_date`), so weh_07 also handles Techem module telegrams.

## The esyswm test telegram has a broken tpl manufacturer

The first test telegram in `drivers/src/esyswm.xmq` ("Static telegram") has the dll
manufacturer `7916` (ESY) but the tpl manufacturer `9916` (ETY). It is auto detected only
through its dll mvt `ESY,30,37`. Check whether this is a typo in the test data or what the
meter really sends; if a typo, fix the telegram (and the crcs if any).

## A plain compact profile (VIFE 1F) loses its history values

The long telegram of the Techem fhkvdataiv `TCH,6a,08` carries a monthly compact profile
(`8D04EEFC911F20 32FE` and 15 x 16 bit, base date set_date_8 = 2025-07-31). Only the generated
dates are printed, no `consumption_at_set_date_N_hca` at all. There are three causes in
`src/dvparser.cc`: the profile marker "data presented with type C" (`FC 91`) is copied onto every
generated point, so the driver's `add_combinable = Synthetic` no longer matches; a plain 1F profile
is read from its last element while the dates step forward from the base date (OMS Vol.2 Annex G,
G.4/G.5: element 1 = base date + 1 month); and an `FFFF` element returns before the storage number
and the date advance. The issue has a patch; it changes the Rooom expectation in fhkvdataiv.

```sh
build/wmbusmeters --format=json 67446850655527266A088C00E9900F002C252E4C05005E06F57AB2A0EE587A8E004007102F2F_82046C3F378D04EEFC911F2032FEFFFFFFFFB4004801E701D0014B02530254025A025A025A025A025B026B02036E6B0200436EE70100426C3F3C0F15B7D60F15ED0B Room fhkvdataiv 26275565 NOKEY
# today: consumption_at_set_date_1..13 are dates only, eg "consumption_at_set_date_1":"2025-08-31", no _hca values
# expected: 180 @ 2025-10-31, 328, 487 @ 2025-12-31, 464, 587, 595, 596, 602 x4, 603, 619 @ 2026-10-31
```

(issue #2168)

## sharky drops the error state of the meter

The SHARKY 775 (`DME,40,04`) sets the tpl status to `0x70` (E-7, no ultrasonic signal, eg air in
the pipe) or `0xB0` (E-3), and then sends flow and power as "value during error state" records
(`3B3B`, `3C2B`). The sharky driver has no status field, so the JSON shows neither the status nor
that flow and power are invalid; the telegram looks like a normal reading with flow and power
missing. Expected: a `status` field with `INCLUDE_TPL_STATUS` (TEMPORARY_ERROR), maybe the
Sharky E-codes, and `operating_time_in_error_h` (`0AA618`), which sharky774 already decodes.

```sh
build/wmbusmeters --format=json 5e44a5116420365540047ad37050254be647522820b5a87dfe05e38ce04485e9972970063326db0e1461fd34ce31ea00e33e95bf62f526a2d8dd7cd6b2f6c176fa8378abf3d2cf459d1c8830d528c5c663b79052f33221a176ffa069a0cef7 H sharky 55362064 NOKEY
# {"driver":"sharky","flow_temperature_c":16.3,...,"total_volume_m3":5088.82} no status, no error state
# --analyze of the same hex: 012: 70 tpl-sts-field (TEMPORARY_ERROR), 029: 3B dif (6 digit BCD Value during error state)
```

(issue #2089)

## The summer time bit of a type F datetime is ignored

`DVEntry::extractDate` in `src/dvparser.cc` decodes the 32 bit type F datetime (`04 6D`) without
the SU bit (bit 15, summer time), and the other flag bits are not used either (the decoding of
type I, CP48, is prepared in a comment). `3AA81139` has SU set and prints `2024-09-17 08:58`, the
same as without the bit. Decide what the output should be: the hour as sent (local wall clock
time) plus a marker, or a corrected time, and how this fits the iso8601 output of the TODO
entry about datetimes. The repro is a werhlemodwm test telegram with the datetime replaced:

```sh
build/wmbusmeters --format=json 68C4C46808637283654616475F031672000000041300000000046D3AA81139426C992B44133D00000042EC7EB92B0C785506140082016C9E2B8401133D000000C2016C7F2CC401133D00000082026C9F218402133D000000C2026C9D22C402133D00000082036C9F238403133D000000C2036C9E24C403133D00000082046C9F258404133D000000C2046C9E26C404133D00000082056C9F278405133D000000C2056C9F28C405133D00000082066C9E298406133D000000C2066C9F2AC406133D0000000F0100002716 W werhlemodwm 16466583 NOKEY
# "meter_datetime":"2024-09-17 08:58"
```

(issue #1364)

## Datetime fields are not iso8601

A `_datetime` field is printed as `2026-04-03 21:26`, without the `T`, seconds and a timezone,
so Home Assistant rejects it for `device_class: timestamp`. Only the `timestamp` field
(`2026-12-07T10:30:00Z`) is iso8601. The proposal in the issue is a global setting
`use_iso8601=true` (default false for 12 months, with a notice, then true) that prints
`2026-04-03T21:26:00+02:00` using the timezone of the server, for the datetime unit only.

```sh
build/wmbusmeters --format=json 4E4401061010101002027A00004005_2F2F0E035040691500000B2B300300066D00790C7423400C78371204860BABC8FC100000000E833C8074000000000BAB3C0000000AFDC9FC0136022F2F2F2F2F MyElectricity1 amiplus 10101010 NOKEY
# "device_datetime":"2019-03-20 12:57"
```

(issue #1797)

## A wired M-Bus telegram prints rssi_dbm 0

Telegrams from a wired M-Bus device are created with rssi 0 (`src/mbus_rawtty.cc`) and
`MeterCommonImplementation` prints `rssi_dbm` whenever the device is set, so every wired reading
has `"rssi_dbm":0`, also in `METER_RSSI_DBM` and the fields output. The agreement in the issue is
to omit `rssi_dbm` when the device did not supply a value (wired M-Bus, cul without rssi). It
also collides with a driver field of the same name: minomess decodes the gateway RSSI record
`01FD71` as `rssi_dbm`, and the JSON then gets two renamed keys:

```sh
echo 685F5F6808007220333615496A0116A20000000C1397750500026C513A82046C413A8C0413AADB00008D0493132C33FED0D200A6CD007EC8009CC10048BA00FAB3009BAD00D2A80028A2004F9B00F694009B8F00F9890048860002FD17000001FD71AAE616 | xxd -r -p > /tmp/f.bin
build/wmbusmeters --format=json 'BUS1=mbus:CMD(sleep 1; cat /tmp/f.bin; sleep 3)' Water minomess 15363320 NOKEY
# {...,"rssi_dbm[0]":-86,...,"device":"BUS1","rssi_dbm[1]":0}
```

(issue #1659)

## Gateway records are decoded only by minomess

A wireless to wired M-Bus gateway (eg RelAir R2M) appends the RSSI (`01FD71`) and the age
(`0274`, actuality duration) of the relayed telegram to every meter it forwards. Today only
minomess has `use = rssi_dbm` and `use = actuality_duration_s` in its library section; other
drivers ignore the records. The plan in the issue is to add such fields to any meter from the
configuration (a template in the new xmq config format, eg `template = uses_gateway`) instead of
from every driver, which also needs the name collision with the telegram `rssi_dbm` of the TODO
entry above solved.

```sh
build/wmbusmeters --analyze 685F5F6808007220333615496A0116A20000000C1397750500026C513A82046C413A8C0413AADB00008D0493132C33FED0D200A6CD007EC8009CC10048BA00FAB3009BAD00D2A80028A2004F9B00F694009B8F00F9890048860002FD17000001FD71AAE616
```

(issue #2141)

## Remove the deprecated C++ drivers qheat and qwater

`src/driver_qheat.cc` and `src/driver_qwater.cc` are deprecated with "upgrade before
2026-12-01" (izar too, for izarv2), and that date has passed. qheat still decodes the walk-by
block (`0DFF5F`) without its vif, so the values jump by a factor 10 between the two telegram
kinds of the same meter. qheatv2 decodes both kinds the same. Remove the old drivers (or
make them aliases of the v2 drivers), and update their tests.

```sh
build/wmbusmeters --format=json 5844934457278167463778077957278167934446040DFF5F3500827C0000610107C006FFFF093500001F3C851700003F31572600003C007F00070000000000000000000000DF00B102A70268032F02FD170000046D3B0E3B32 Q qheat 67812757 NOKEY
# "total_energy_consumption_kwh":350.9   (qheatv2: "total_kwh":3509)
build/wmbusmeters --format=json 414493445727816746377257278167934446047C0000200C06093500004C0685170000426C1F3CCC080657260000C2086C3F3102FD170000326CFFFF046D390E3B32 Q qheat 67812757 NOKEY
# "total_energy_consumption_kwh":3509
```

(issue #1497)

## Meter file names are not sanitized

`Printer::printFiles` in `src/printer.cc` builds the meter file name from the meter name (and id)
as is, so a `/` in the name makes a path into a subdirectory and the write fails. The name is
also cut at 127 bytes, of a 256 byte buffer. Replace `/` (and other unsafe characters) when
the file name is built.

```sh
build/wmbusmeters --meterfiles=/tmp/mf 1E44A511781820737B077A890010052F2F0413EED6030002FD1700002F2F2F 'Heat/Cool' dme_07 73201878 NOKEY
# Could not open file "/tmp/mf/Heat/Cool" for writing!   (exit code 0)
```

(issue #1112)

## meterfilestimestamp uses local time, the timestamp field is UTC

With `meterfilestimestamp=day` (or hour, minute) the suffix comes from `currentYearMonthDay` with
`localtime`, while the `timestamp` written into the file is UTC. So at a day change the readings of
the last hours of the UTC day go into the next local day's file. Either split the files on UTC, or
add a setting to print the timestamp in local time; the owner asked which one in the issue.

```sh
TZ=Pacific/Kiritimati build/wmbusmeters --format=json --meterfiles=/tmp/mf --meterfilestimestamp=day 1E44A511781820737B077A890010052F2F0413EED6030002FD1700002F2F2F Water dme_07 73201878 NOKEY
# file /tmp/mf/Water_2026-12-08 contains "timestamp":"2026-12-07T10:33:23Z"
```

(issue #1037)

## A poll of a wired M-Bus meter always follows 0x1F

`MeterCommonImplementation::poll` in `src/meters.cc` polls again as long as the response has a
0x1F record (more records follow), up to 10 times, and prints one reading per telegram. Some
meters put all current values in the first telegram and only history in the others (c5isf: 5
telegrams, Zenner EDC: 4), so a round takes 4 to 5 times longer and every reading is stored 4 to
5 times. Add an optional setting, eg `pollmaxtelegrams=1` per meter or global, with the current
behaviour as default.

(issue #2202)

## A CMD device that exits stops all of wmbusmeters

With several bus devices, when the command of one `CMD(...)` device exits (eg `nc` loses its
connection), wmbusmeters closes all devices and exits, with exit code 0, so a supervisor with
`Restart=on-failure` does not restart it either. The same happens at startup when a remote
server is not reachable. Expected: restart the command (or keep the other devices running and
retry), like a tty dongle that is unplugged. Also, the `device` field of a cul is always `cul`,
also with a bus alias, so the JSON does not tell which of two sticks heard the telegram.

```sh
build/wmbusmeters --debug 'A=mbus:CMD(sleep 60)' 'B=mbus:CMD(sleep 3)'
# after 3 s: (serial) non working devices found, exiting. ... no devices working emergency exit!   rc=0
```

(issue #2162)

## qcaloric ignores the monthly history of the walk-by block

The Qundis Q caloric 5.5 (`QDS,36,08`) walk-by block (`0DFF5F`) carries 12 monthly words after
the current, set date and last month values; qcaloric decodes only the latter. The issue has a
grammar that maps them to `stat_value_NN_hca`; per the reporter they are monthly deltas, the first
month of a billing period stored as a negative offset from `consumption_at_set_date_hca`. The owner
wants them under the same keys as the standard long telegram (`consumption_at_set_date_N`), and
asked for such a long telegram from the same meter to place them.

```sh
build/wmbusmeters --format=json 49449344029022323608780dff5f350082ed00000f0007b06effff300500003f3c770700005f3830050000030041006e007c0089fd8b008200610012000000000000002f046d20085439 H qcaloric 32229002 NOKEY
# only consumption_at_set_date(_1,_17)_hca, current_consumption_hca, set_date(_1,_17)
```

(issue #2096)

## Formulas ignore operator precedence

AGENTS.md says that formulas use standard C precedence, but `1 + 2 * 3` is calculated as
`(1 + 2) * 3`:

```sh
build/wmbusmeters --format=json --calculate_x_counter='1counter + 2counter * 3counter' \
    1844AE4C4455223368077A55000000_041389E20100023B0000 MyMeter iperl 33225544 NOKEY
# prints "x_counter":9, expected 7
```

So `mkdate(...) + 12counter * 1h` fails with "Cannot add [ut|PointInTime|1ut] to
[counter|Dimensionless|1]!". The apator162 driver works around it with parentheses. Check
which existing driver formulas depend on the current behaviour before fixing the parser.

## Command sockets are inherited by later commands

`invokeBidirBackgroundShell` in src/shell.cc creates the socketpair of a CMD device without
`SOCK_CLOEXEC`/`FD_CLOEXEC`. Every command started later inherits wmbusmeters' end of the sockets
of the commands that are still open. A command that keeps such a copy also keeps the first
command's socket alive, so wmbusmeters does not see a hangup when the first command exits.

```sh
build/wmbusmeters --exitafter=6s 'cul[a]:t1:CMD(sh tests/cmd_cul.sh)' 'cul[b]:t1:CMD(sh tests/cmd_cul.sh)' &
sleep 3; for p in $(pgrep -x cat); do ls -l /proc/$p/fd; done
# the second cat has an extra fd 5 -> socket, wmbusmeters' end of the first command's socketpair
```

Mark both ends close-on-exec when they are created (the child's end is dup2:ed to stdin and stdout,
which clears the flag on the duplicates). macOS has no `SOCK_CLOEXEC`, so use `fcntl(F_SETFD)`.

## Unknown parts of the apator162 telegram

The apator162 grammar decodes the date time, the working days (43), the total (10) and the
month end values (7x), but not:

- the three status bytes after the date time, and the three bits between the month and
  the year of the date time (always 4 so far);
- the byte after 7x (01 in most telegrams, 19 in the has79 test);
- the 8x records. In several 84 records the first two triplets decode as two date times
  without year, in the same bit layout as the first three bytes of the meter date time,
  with weekdays that fit a year, eg `84 0F7955 63824B 04060000` gives Tue 25 May 01:59 and
  Tue 2 Nov 12:28 (both 2021). Perhaps the start and end of an alarm;
- the A0 record, eg `A0 E5CDCB04`, and the two extra bytes after the checksum in the has80 test.

See the records that are printed without a field:

```sh
build/wmbusmeters --analyze 3E4401062020202605077AAC0060852F2F0F5F6BAC9A18020043250284AF453788975917330000100EB602007101C4A50200177A0200A045F8D004FFFF00F1
```

## An encrypted mode 7 content that begins with 2f2f is taken as already decrypted

In security mode 7 (AES-CBC without iv) `Telegram::potentiallyDecrypt` calls `alreadyDecryptedCBC` before the mac is
checked and the key is used. The encrypted content of one telegram in 65536 begins with 2f2f, and such a telegram is
dropped when the meter has a key. Mode 5 tests the key first (D55). In mode 7 the mac can decide, since it is valid
only if the content is encrypted, but `checkMAC` explains BADMAC when it is not.

The telegram below is the xeeny driver test telegram with another message counter, the key and the mac recalculated:

```sh
build/wmbusmeters --format=json 4344A5601900000002378C2080900F002C2502A60000C5E8690528BEB3697A80202007102F2F38FB41892F9140857937D494EEB121F9C5C623E5BCF58E5E2CBBF368CE15 XEEny xeeny 00000019 33112233445566778899AABBCCDDEEEE
```

Actual: `(wmbus) WARNING! telegram should have been fully encrypted, but was not!` Expected: the values of the
driver test, device_temperature_c 20 and firmware_version 010500.
