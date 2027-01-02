# HISTORY

Completed work, oldest first. Each entry says when, why it was done and what was done, in
at most three lines.

---

## 2017-08 to 2017-09: the first wmbusmeters (0.2)

The first release listened to Kamstrup Multical21 water meters through an IMST im871a
dongle. Meters were given on the command line, `--robot` printed json, and `--meterfiles`
and `--oneshot` wrote or stopped after the latest readings.

## 2018-01 to 2018-03: amb8465 and the meter type argument (0.3, 0.4)

Travis CI builds and tests, support for the Amber amb8465 dongle, and the Multical302 heat
meter. The source was restructured for several meter types, so each meter is now given as
a quadruplet with its type; `--exitafter` and a configurable meterfiles directory came too.

## 2018-04: the difvif parser (0.5)

A generic DIF/VIF parser extracts as much as possible from a telegram automatically, and the
Kamstrup Omnipower electricity meter got initial support.

## 2018-11: T1 telegrams and --shell (0.6 to 0.8)

`--shell` invokes a command for each telegram, for example mosquitto to send an MQTT message
or psql to insert into a database. Proper T1 support came with the supercom587, David Mallon
contributed the iPerl water meter, and Multical21 reported its temperatures.

## 2018-12 to 2019-01: sanitizers and short frames (0.8.1, 0.8.2)

The debug build got the address sanitizer, a static analysis script was added and a memory
leak in shell invocation was fixed. Short C1 frames are decoded through the format signature
hash learned from an earlier long frame, which gave Multical21 temperatures and max flow.

## 2019-02: config files and daemon mode (0.8.3 to 0.9.0)

Meters can be configured in files under /etc and wmbusmeters can run as a daemon with a log
file, started when the dongle is inserted. Experimental qcaloric support, a first rtl_wmbus
pipeline for rtl-sdr dongles, and a MacOSX build.

## 2019-03: wildcard ids and apator162 (0.9.1 to 0.9.3)

Several meters sharing a key can be listened to with `*` or a comma separated id list. The
amiplus type for Tauron electricity meters and the apator162, whose vendor specific payload
is wrapped in a wmbus telegram, were added, and the dvparser got its first fuzzing setup.

## 2019-04 to 2019-05: rtlsdr auto detection and --addconversions (0.9.4 to 0.9.8)

`auto` detects an rtlsdr dongle through a new udev symlink and starts rtl_sdr|rtl_wmbus.
`--addconversions=GJ,L` required a rewrite of how meters print, and json keys got unit
suffixes such as `flow_temperature_c`; MK Radio 3, Vario 451 and EurisII were added.

## 2019-06 to 2019-09: reload, link modes and id rules (0.9.9 to 0.9.14)

SIGHUP and `systemctl reload` reread the config files, also after logrotate. wmbusmeters
tracks the link modes (C1, T1, S1) and warns when a configured meter cannot be heard, adds
`--meterfilesnaming` for wildcard meters, and accepts negative id rules like `!7812345*`.

## 2019-10 to 2019-11: raw ttys, stdin and afl-fuzz (0.9.15 to 0.9.19)

The rfmrx2 dongle and raw ttys that only forward telegrams, and after a rewrite of serial.cc,
continuous reading from stdin. afl-fuzz found missing checks for corrupted telegrams that
crashed wmbusmeters; chester4444 added the nanoCUL stick and Jacek the Sappel/IZAR meter.

## 2019-12 to 2020-01: docker and several daemons (0.9.20 to 0.9.22)

`meterfilestimestamp` gives log rotation of the meter files and the d1tc dongle was added.
Bibo added docker support, and Michal Bursa added detection of failing USB devices and one
`wmbusmeters@.service` daemon per inserted dongle.

## 2020-02 to 2020-03: electricity meters and CUL link modes (0.9.23 to 0.9.28)

The EasyMeter ESysWM, EMH eHZ, eBZ wMB-E01 and Q400 meters, the FHKV Data III and apator08.
The CUL stick can listen to T1 and S1, an im871a desync and an rtl_sdr hang at daemon
restart were fixed, and Damian improved the install scripts in preparation for rpm packages.

## 2020-04 to 2020-07: service file, FreeBSD, snap and fields (0.9.29 to 0.9.34)

The systemd service file returned so the daemon starts without udev rules, and Erwan added
the FreeBSD build. Comments in conf files, `--selectfields`, the first wmbusmeters-admin, the
Lansen sensors, a snap, rtl tools in the docker image, and partially encrypted mode 5 and 7.

## 2020-08 to 2020-09: alarms, rtl_433 and driver detection (0.9.35, 0.9.36)

Alarm shell commands and a dongle reset when no telegrams arrive or the dongle misbehaves.
rtl_433 can decode wmbus signals, and the driver is detected from the manufacturer, media
and version of a telegram, so listening without meters shows which driver would be used.

## 2020-09 to 2020-10: dongle hotplug without udev (1.0.0)

wmbusmeters never exits when no dongle is found and configures dongles as they are inserted,
so the udev rules were removed. Dongles can be selected by id, a background command is
written `CMD(...)`, logging goes to stderr, and `--listfields`, `--listenvs` and `--listmeters` appeared.

## 2020-10 to 2021-01: duplicates and probing (1.0.1 to 1.0.5)

`--ignoreduplicates` drops telegrams received by several dongles, `--nodeviceexit` and
`--donotprobe` control dongle probing, and rtlwmbus[id] was fixed. New meters included
FlowIQ2200, Sontex 868, Ultrimis, Sensostar 2, Multical803, MK Radio 4 and Gran-System-S.

## 2021-02 to 2021-03: tpl ids, wired M-Bus frames and rtl_wmbus -s (1.1.0, 1.2.0)

Vincent Privat fixed the izar id decoding (which changed the configured ids) and added the
Sharky 775. Ids are matched against both the dll and tpl id and json reports the tpl id; a
raw mbus tty, device aliases, rtl_wmbus `-s` for S1, T1 and C1 at once and default duplicate removal.

## 2021-03 to 2021-04: the auto driver (1.3.0)

`auto` as a driver, and the default when a meter file lacks `type=`, picks the driver when
the first telegram arrives. `--logtimestamps` prefixes log lines with time, and the im871a
firmware 0x14 can listen to C1 and T1 at the same time.

## 2021-04 to 2021-08: fuzzing fixes and field formats (1.4.0)

A race when resetting dongles every 23 hours and two crashes found by fuzzing were fixed,
and fuzz seeds are generated from the test simulations. `--field_xxx=yyy` adds constant
fields, and `timestamp_ut`, `timestamp_utc` and `timestamp_lt` select the timestamp format.

## 2021-08 to 2021-11: the spoofing fix and hex input (1.5.0)

A security hole that let an unencrypted telegram spoof an encrypted meter with the same id
was closed, and a buffer overflow on a bad variable length field fixed. Telegrams can be
decoded as hex on the command line, `--listunits` lists units, and a Home Assistant add-on was added.

## 2021-11 to 2022-01: automatic DLL crc removal (1.6.0)

The new year broke apator162 decoding, which was fixed. Frame A or B crcs are removed
automatically from telegrams in simulation files or on the command line when they check
out, and the Multical602 and Zenner Minomess were added.

## 2022-01 to 2022-03: the new driver structure and --analyze (1.7.0)

The driver source was restructured so that adding a driver is much easier, and `--analyze`
was improved. A specified dongle no longer probes for all dongle types, mode 7 decryption
followed by plain data was fixed, and `ANYID` is a synonym for `*` to avoid shell escaping.

## 2022-04 to 2022-06: polling wired M-Bus (1.8.0)

A meter with the `:mbus` suffix is polled over a wired M-Bus with `--pollinterval`, using a
new Address object. Missing values print null instead of a misleading 0, `_int` became
`_counter`, meter_readings moved to /var/lib, and bad CUL firmware is detected.

## 2022-07 to 2022-09: BusDevice, N-mode and HA discovery (1.9.0)

Paulo Rossi added the AMB3665-M dongle for N-mode 169 MHz, and the WMBus class was
generalized to BusDevice. Multical21 and FlowIQ moved to the new driver style, and the
Home Assistant add-on got MQTT discovery files contributed by many users.

## 2022-10 to 2022-12: formulas and the end of old style drivers (1.10.0)

Formulas calculate new fields from received ones, with units, sqrt and dates, also from conf
files. They replaced `--addconversions`, which converted too broadly and too late, eg
`--calculate_total_gj=total_kwh`; the last old style drivers became the merged kamheat driver.

## 2022-12: fixes and the release process (1.10.1 to 1.11.0)

A direct tty link like /dev/ttyUSB0:device:t1 works again, Stefan Rado improved the MQTT
discovery, Bibo the snap build, and the release process was improved.

## 2023-01 to 2023-03: the wmbusmeters organization (1.12.0)

The project moved to github.com/wmbusmeters and Bibo made the ha-addon download a prepared
docker image instead of building it. `--logfile=syslog` works, and the hydrus, microclima,
qwater and sharky774 drivers were rewritten with documented field changes.

## 2023-04 to 2023-05: the separate ha-addon repository (1.13.0, 1.13.1)

The ha-addon moved to its own repository, and wmbusmeters-admin was removed since it was never
really useful, which dropped the ncurses dependency. An mbus telegram detected as wmbus was
fixed, the snap can use serial ports, and formulas handle m3 and missing units better.

## 2023-05 to 2023-07: negative values (1.14.0)

Several drivers (topaseskr, lansenth, ultraheat) learned to handle negative flows and
temperatures, the iwmtx5 driver was added, em24, qheat and apator162 improved, and telegrams
with a bad length byte give better errors.

## 2023-08 to 2024-02: loadable xmq drivers (1.15.0 to 1.16.1)

Drivers written in xmq text files can be loaded with `--driver`, `--driverdir` or from
/etc/wmbusmeters.drivers.d, and elster and iperl became the first builtin text drivers.
rtl_wmbus runs with `-f` so a stalled rtl_sdr restarts the pipeline, and Pim added `--metershell`.

## 2024-02 to 2024-08: address expressions and signed values (1.17.0, 1.17.1)

Addresses like `12345678.M=KAM.V=1b.T=16`, exclusions with `!`, primary M-Bus addresses
p0-p250 and `--identitymode` select telegrams precisely. DIF binary values are signed by
default with an unsigned override, and Alexander Streit wrote the first xmq driver not by Fredrik.

## 2024-09 to 2024-11: iu891a and grouped xmq drivers (1.18.0)

Support for the iu891a dongle, and the unfinished iu880b LoRa dongle is no longer probed. Xmq driver files must
group their entries in `fields`, `library` and `tests`, drivers are published as web pages,
and a script generates HA discovery json from a driver.

## 2024-12 to 2025-03: small additions (1.19.0)

J/h and MJ/h units, `meterfiletimestamp=month`, a warning about the nanoCUL limitations,
mkradio3a support from Salaun29, and the xmq library was updated.

## 2025-04 to 2025-11: driver origins and overrides (1.20.0)

The daemon log lists each driver with where it was loaded from (c++, builtin or a file). A
loaded xmq driver removes a builtin driver with the same name or mvt, so the wrong driver
warning was dropped; xmq drivers got aliases, and kamheat and nzr were added as xmq drivers.

## 2025-10 to 2026-01: new inputs and contributions (1.20.0)

Karel Blavka added `stdin:jsonl` with a decryption key per telegram, Harald Schmitt hardened
config parsing with CRLF support, a long frame B crc bug was fixed, and drivers named `@name`
are downloaded from wmbusmeters.org. Many contributors improved drivers and the docker image.

## 2026-02 to 2026-03: ixml decoding of manufacturer data (2.0.0)

Xmq drivers can contain ixml grammars that parse manufacturer specific data, a step towards
having all drivers in editable text files. apator162 and apator08 were rewritten this way,
and qwaterv2 and qheatv2 replaced qwater and qheat, whose code failed on mfct telegrams.

## 2026-03 to 2026-04: all drivers to xmq (3.0.0)

Aras Abbasi and Hynek Moravec converted nearly all remaining C++ drivers to xmq, with
`mfct_tpl_status_bits`, null sentinels and compact profiles as new driver features. The
driver database is generated into the binary, and Amir Fuhrmann contributed socket support.

## 2026-04 to 2026-06: wmbusmeters in the browser (3.0.0)

Aras Abbasi added a wasm build that runs wmbusmeters in browsers with serial port support,
and compact frame formats for several Kamstrup meters. iu891a detection after restart was
fixed, icho911 added the iU893A-XL, and `--listmeters` was renamed `--listdrivers`.

## 2026-06 to 2026-10: discovery generated from drivers (3.1.0)

Home Assistant discovery is now generated from the driver, a multi-year project by Kzajac83,
Jan Kundrát and Fredrik. For it came `--addtelegramdetails`, `--addtelegramstructured`,
`quantity=Flags` with declared flags, one STATUS field, and the json key `meter` became `driver`.

## 2026-07 to 2026-10: security mode 10 and compact profiles (3.1.0)

bartman081523 added OMS security profile D (AES-CCM) and Christoph Gommel improved compact
profiles. `--addtelegramhex`, `--rawshell`, `--analyze=json`, the Gcal unit, field templates,
`deprecated_by` and an AGENTS.md (Aras Abbasi); Karl Tremain found a missed T1 3outof6 check.

## 2026-10: libFuzzer and xmq config files (3.1.1)

Shad Malloy added a clang libFuzzer harness next to the AFL fuzzer, which found bit and
integer overflows and asserts on too short telegrams that were fixed. The conf and meter
files can be written in xmq, and Tmtom fixed the ignored `bus` setting in meter files.

## 2026-11: new makefiles and xmq without libxml2

New makefiles build release, debug and asan variants after `./configure`, also with Fil-C.
The xmq upgrade dropped the libxml2 dependency, 32 bit builds and format strings were fixed,
compact frame crcs are verified, and BCD values with nondecimal digits are rejected.

## 2026-11: oneshot with several meter ids

A comma-separated list of meter ids counted as one meter, so `--oneshot` could stop
after the first reading (#1344). It now waits for an update from each listed id.
A wildcard alone still needs just one match.

## 2026-12: dll mvt detection and race fixes

Auto detection tries the dll mvt before the tpl mvt, so that the new xeeny driver for the XEEny
optical reader matches its own dll mvt whatever meter is behind it (#2113); `*` is a wildcard in
a loaded driver mvt. Fixed a crash when polled meters raced with meters created from templates
(#2201), and fast poll and dongle responses being lost. `--analyze` finds a similar driver
again, broken since 2026-04 when the builtin drivers started to load on demand, and prints
how much of the telegram the used driver understood. Test scripts that printed ERROR but
exited 0, and the driver test runners, now fail, which revealed stale expected outputs and
disabled tests that were brought back. The warning when a meter's driver does not detect
its telegrams, lost in 2022, is back, and a driver file that overrides a builtin driver not
yet loaded now also takes away its mvts. A driver with more than one STATUS field gets a
driver_error, as decided in D44; eurisii and unismart were fixed for it. The DES tests run again,
with a plain Python DES instead of the pycryptodome module. The CMD autodetection test
runs again, from a copy of the binary next to its simulated rtl_sdr and without probing ttys. The
driver tests check the driver that auto detection picks, not any of the possible drivers. An
exact mvt now beats an overlapping wildcard mvt, independent of the load order (D53).

## 2026-12: pollonstart option

Every polled M-Bus meter was polled directly after wmbusmeters started, so a program that stops and starts
wmbusmeters, for example to use the serial port for something else, caused a full extra round of polling at
each restart. The new meter file key `pollonstart` and the command line option `--pollonstart=` make the
first poll wait a full pollinterval when set to false. The default is true, which keeps the old behaviour (#2198).

## 2026-12: fmradio4 driver for Techem water meters version 0x52

Techem's "FM radio 4" water meters (`TCH,52,62` and `TCH,52,72`) send a Techem specific T1 telegram
that no driver detected (#1609, #2184). PR #2199 added the fmradio4 driver with the total in 0.1 m3.
The driver now also decodes the target value, the target date and the meter date, using the same date
layouts as other Techem meters; the target date carries the year, which matches the logged telegrams.

## 2026-12: Scale values by the multiplicative correction factor of a combinable vif

The Diehl Hydrus 2.0 can send a high resolution volume with vif 91 (10⁻⁵ m³) and the combinable vif 71,
the multiplicative correction factor 10^(nnn-6) of EN 13757-3, so the value came out 10⁵ too large (#2204).
`DVEntry::extractDouble` now multiplies an auto scaled value with the factors of the combinables 70-77 and 7D,
--analyze prints the factor, and hydrus has the new field total_hires_m3.

## 2026-12: The field setting decimals

Numeric values were always printed with at most 6 decimals, which cut the Hydrus 2.0 high resolution volume
63.8618038717 m3 to 63.861804 (#2204). A driver field can now set `decimals = 0..15`; the default 6 prints as
before. At most 15 significant digits are printed, so no float noise shows, and hydrus total_hires uses 15.

## 2026-12: Match upper case ids and manufacturers with the top bit set

A meter id with upper case hex digits, eg 004444DD, was accepted but never matched a telegram and gave no warning,
since the ids of the telegrams are written in lower case; `AddressExpression::parse` now stores the id in lower case.
The driver detection already ignores the top bit of the manufacturer field, which eg apator08 sets, but `M=APT` in an
address did not match such a telegram; now it does, while an explicit `M=1486` still requires the top bit.

## 2026-12: Decrypt an encrypted content that begins with 2f2f

A mode 5 (AES-CBC-IV) content that begins with 2f2f was taken as already decrypted before any key was tried, but the
encrypted content of one telegram in 65536 begins with 2f2f as well. Such a telegram was dropped with "should have
been fully encrypted, but was not", or decoded as plain content if it was the first telegram of a meter that is
decrypted with a default key (eg sharky). `Telegram::potentiallyDecrypt` now first tests (`stillEncryptedCBC`) if the
key decrypts the first block of such a content into 2f2f, unless its encrypted blocks end with 2f2f, the fillers of a
decrypted content. An already decrypted content without two such fillers is therefore taken as encrypted one time in
65536 when a key is in use, and a default key is then kept, so later decrypted telegrams of that meter are refused.

## 2026-12: No rssi_dbm for wired M-Bus telegrams

A telegram from a wired M-Bus device was printed with `"rssi_dbm":0`, although there is no radio signal to measure
(#1659), and the gateway rssi decoded by minomess was renamed to `rssi_dbm[0]`. `rssi_dbm`, `METER_RSSI_DBM` and
`TELEGRAM_RSSI_DBM` are now left out for wired telegrams, a selected `rssi_dbm` field prints null unless the driver
has such a field. Telegrams from radio devices are printed as before.

## 2026-12: Correct hour and minute in the apator162 meter_datetime

The new meter_datetime read the hour and minute from the wrong bits, so the time jumped 8 minutes for each real
minute and could roll over to the next day (#2221). The minute is the low 6 bits of the first byte; the hour is
its top 2 bits (low part) and the top 3 bits of the second byte (high part). The other date bits were right.
