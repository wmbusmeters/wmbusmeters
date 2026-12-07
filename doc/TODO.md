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

## The driver tests accept the second possible driver as auto detected

The auto detection check in `drivers/test_case.sh` and `tests/testit.sh` also accepts the
driver when it is only the second of the possible drivers in the log line, eg
`driver: xeeny esyswm` passes for esyswm, although the meter would be decoded by xeeny.
Check only the driver that auto detection actually picks, and mark the tests where another
driver wins with `auto_detect = false`.

## tests/test_unknown.sh is not run and fails

The script is commented out in `test.sh` since 2022. Run now, only one of the four
telegrams in `simulations/simulation_unknown.txt` is printed, and the "did not match the
selected driver" warnings are gone:

```sh
build/wmbusmeters --format=json --ignoreduplicates=false --usestdoutforlogging \
    simulations/simulation_unknown.txt \
    Dorren lansendw 00010205 NOKEY Forren lansensm 00010206 NOKEY
```

Find out whether the dropped telegrams are a bug, update the expected output and run the
script from `test.sh`.

## tests/test_more_bad_driver.sh is unfinished

The script is commented out in `test.sh`. Its first test, "Test driver error detect more than
one STATUS", has the placeholder `...` as expected output, and the driver with several
STATUS fields loads without an error today. Decide what the error should be, then fill in
the expected output and run the script from `test.sh`.

## tests/test_des.sh is not run

The DES tests pass, but `test.sh` does not run the script, and the mode 3 tests build their
telegram with the Python module `Crypto` (pycryptodome), which is not a dependency of the
build. Without it, `tests/test_des.sh build/wmbusmeters` fails with ModuleNotFoundError.
Either install pycryptodome in CI, or compute the telegram with openssl or skip mode 3 when
the module is missing, then add the script to `test.sh`.

## tests/test_cmd_autodetect.sh depends on the machine

The script is not run by `test.sh` and is not executable. It puts a simulated `rtl_sdr` first
in PATH, but wmbusmeters starts `/usr/bin/rtl_sdr` by its absolute path when that exists, and
it also probes the real `/dev/ttyS*` ports first. So on a machine with rtl-sdr installed,
`python3 tests/cmd_autodetect.py build/wmbusmeters` fails with
`assert started.count("dongle") == 1` (only "command" was started). Make the test
independent of the installed rtl_sdr and the real serial ports before running it from
`test.sh`.

## The duplicate mvt check of loaded drivers depends on the load order with wildcards

When a driver file is loaded, its mvts are checked with `detect()` of the drivers already
loaded. A wildcard driver (`mvt = SEN,*,07`) loaded after an exact one (`SEN,99,07`) gets
both registered, while the opposite order gives the warning "fails to register mvt" and
the exact driver loses its mvt. Auto detection then picks the first alphabetically among
the drivers that match. Decide whether a wildcard and an exact mvt conflict, and make the
check symmetric.

## mkradio4a detects a Diehl (HYD) mvt although its manufacturer is Techem

`drivers/src/mkradio4a.xmq` has `manufacturer = Techem` but detects `mvt = HYD,fe,06`,
which breaks the rule that a driver belongs to one manufacturer. Find out whether the
meter really sends HYD (a Diehl radio module in a Techem meter) and move the mvt to its
own driver if not.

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

## --oneshot stops after the first id of a meter with several ids

`hasAllMetersReceivedATelegram` in `src/metermanager.cc` only checks that there are as many
meters as meter templates and that each has an update. A meter configured with
`id=32017520,32017521,...` is one template, so oneshot stops when the first of its ids has
been heard. Expected: stop when every explicit id has been heard (a wildcard id can never be
complete).

```sh
printf 'telegram=|1E44A511781820737B077A890010052F2F0413EED6030002FD1700002F2F2F|+0\ntelegram=|1E44A511791820737B077A890010052F2F0413EED6030002FD1700002F2F2F|+2\n' > simulation_oneshot.txt
build/wmbusmeters --verbose --oneshot simulation_oneshot.txt W dme_07 73201878,73201879 NOKEY
# (main) all meters have received at least one update, stopping.   after 73201878 only
```

(issue #1344)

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

## Techem water meters version 0x52 are not supported

The Techem `TCH,52,72` (cold) and `TCH,52,62` (warm) water meters, "FM radio 4", send an
unencrypted T1 telegram with CI `A2` that no driver detects; mkradio4 reads other offsets. The
issue has a layout verified against the display: after CI, `06`, a set date (uint16, day = (v >>
4) & 0x1F, month = (v >> 9) & 0x0F, year unknown), the value at that date, the current date, then
the current total as uint16 in 0.1 m³ (it updates once a day at midnight), and probably history.

```sh
build/wmbusmeters --format=json 2F446850440107215272A2066A3500003017040004000103030000000000000000000000000000000000000000000000 W auto 21070144 NOKEY
# meter detection could not find driver ... type: Cold water (0x72) ver: 0x52   (display: 0.401 m³, expected total 0.4)
```

(issue #2184)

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
