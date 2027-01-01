# Decisions

Design decisions and important changes of behaviour (eg renamed json fields, changed
driver detection or new defaults), so that they are not reopened. Each has the date it was
made and is at most three lines. See doc/HISTORY.md for the history.

## D1 2017-08-31 Machine readable json output

Besides the human readable output, wmbusmeters can print each decoded telegram as json
(first `--robot`), so that other programs can consume the readings.

## D2 2018-03-05 A meter is given as name, driver, id and key

On the command line every meter is a quadruplet of name, meter type (driver), id and key,
instead of the earlier triplet without a type.

## D3 2019-02-23 Config files and daemon mode

The meters can be configured in files in /etc (`wmbusmeters.conf` and one file per meter in
`wmbusmeters.d`) and wmbusmeters can run as a daemon.

## D4 2019-02-26 Three output formats hr, json and fields

The `--robot` option became `--format=hr|json|fields`: human readable, json, and a
separated list of fields.

## D5 2019-05-04 The unit is part of the json field name

A json field name ends with its unit, eg `flow_temperature_c` instead of
`flow_temperature`, so that a converted unit can be added as another field.

## D6 2019-06-11 HUP reloads the config

The signal HUP makes the daemon reload its config files and reopen the dongles; logrotate
uses it.

## D7 2019-09-16 Negative id matches

An id expression can exclude ids, eg `78*,!7812345*,!78222222`, and the order of the
rules does not matter.

## D8 2020-09-08 Drivers are detected from the mvt

The proper driver is found from the manufacturer, version and type (mvt) fields of the
telegram; it is printed when listening without configured meters.

## D9 2020-10-25 Never exit when no dongle is found

wmbusmeters keeps running and detects dongles when they are inserted, so udev rules are
no longer needed; `--nodeviceexit` restores exiting.

## D10 2020-10-25 Logging on stderr, data on stdout

Info, verbose, debug and trace output goes to stderr by default and the telegram output to
stdout; `--usestdoutforlogging` gives the old behaviour.

## D11 2021-01-11 The status field is called status

The standardized name of the status field is `status`, not `current_status`.

## D12 2021-02-20 The reported id is the tpl id

A configured id is matched against both the dll id and the tpl id, and the json id is
always the tpl id when the telegram has one, which matters for radio converters.

## D13 2021-03-07 Duplicates are ignored by default

Duplicate telegrams, eg received by several dongles, are ignored by default; turn it off
with `--ignoreduplicates=false`.

## D14 2021-03-07 One meter object per id for wildcards

A meter specification with a wildcard id creates a separate meter object for each id
that arrives, since a single object mixed the state of several meters.

## D15 2021-04-09 The auto driver

A meter can use the driver `auto`, which picks the driver when the first telegram arrives;
a meter file without `type=` defaults to auto.

## D16 2021-08-08 Timestamps are UTC in json and local time in hr and fields

The timestamp of reception is printed in UTC in json and in local time in hr and fields;
`timestamp_ut`, `timestamp_utc` and `timestamp_lt` select a format explicitly.

## D17 2021-11-06 No unencrypted telegrams when a key is given

A telegram without encryption is not accepted for an id that has a key, since otherwise
an encrypted meter could be trivially spoofed.

## D18 2022-04-30 Do not use auto in production

auto for dongles and drivers is for testing; production should name the device and the
driver. A new and better driver for a meter always gets a new name and the auto lookup
moves to it, while the old driver keeps working.

## D19 2022-04-30 Meter readings live in /var/lib

The default meter_readings directory moved from /var/log/wmbusmeters to
/var/lib/wmbusmeters; existing config files keep the location they name.

## D20 2022-06-25 Missing values are null and counters end in _counter

A non-optional field that has received no data is printed as null instead of a misleading
0, and the counter suffix `_int` became `_counter`.

## D21 2022-11-01 Formulas carry units

Calculated fields use formulas where every literal and field reference has a unit, and the
result is converted to the unit of the field; a constant without a unit is an error.

## D22 2022-11-12 Missing values are null in the fields output

The fields format prints a missing value as null instead of nan.

## D23 2022-12-05 calculate replaces addconversions

`--addconversions` converted too broadly and too late; a converted value is now requested
per field with a formula, eg `--calculate_total_gj=total_kwh`.

## D24 2023-10-13 Drivers loaded from xmq files

A driver can be written in xmq and loaded at runtime, so a meter can be supported without
recompiling wmbusmeters.

## D25 2024-02-11 Builtin xmq drivers are embedded and loaded on demand

The builtin xmq drivers are generated into src/generated_database.cc in the binary and a
driver is parsed only when a telegram needs it. `--driver` and `--driverdir` load driver
files, and a file in /etc/wmbusmeters.drivers.d overrides a builtin driver.

## D26 2024-03-02 Address expressions

A meter address can restrict manufacturer, version and type, eg `12345678.M=KAM.V=1b.T=16`,
and exclude some, eg `12345678,!12345678.V=77`; an omitted part is a wildcard as before.

## D27 2024-03-03 Identity modes

`--identitymode=id|id-mfct|full|none` chooses how the meter state is separated; the
default stays id, and id-mfct is needed for two meters with the same id.

## D28 2024-05-28 Driver tests with real telegrams in the driver file

Each xmq driver carries test cases with a real telegram and the expected json and fields
output, which `drivers/test_case.sh` checks.

## D29 2024-08-24 DIF binary values are signed

DIF binary values are signed by default, as the standard says; a non-compliant meter can
override a field to unsigned.

## D30 2024-11-27 Groups in the xmq driver source

The fields, uses and tests of an xmq driver must be inside `fields { }`, `library { }`
and `tests { }`; this was a backwards incompatible change of the driver source.

## D31 2026-02-18 New drivers must be written in xmq

No new C++ drivers are accepted and the existing ones are converted, so that drivers are
editable text files that need no recompilation.

## D32 2026-02-22 Manufacturer specific data is decoded with ixml

A proprietary payload inside a wmbus telegram is decoded by an ixml grammar in the xmq
driver instead of C++ code; apator162 was the first such driver.

## D33 2026-02-23 A fixed driver with new field names gets a new name

The buggy qheat and qwater drivers were replaced by qheatv2 and qwaterv2 with standard
field names; auto lookup uses the new drivers and the old ones stay for six months.

## D34 2026-06-10 --listmeters became --listdrivers

The option that lists the drivers is called `--listdrivers`.

## D35 2026-06-17 All drivers in xmq and the _datetime suffix

With version 3.0.0 all drivers are in xmq. The old `_date_time` suffix, from the time when
units were not enforced, is corrected to `_datetime`.

## D36 2026-08-03 Field naming: target and no current

A field name has no unit, the unit suffix comes from the quantity and display unit.
`target` means the value at the end of the previous billing period, and `current` is
avoided because it can mean both now and amperage.

## D37 2026-08-30 Issues and pull requests carry a decrypted telegram

An issue or pull request about decoding must contain a decrypted telegram hex (or a
telegram and its key) that shows the problem, and a change must be testable.

## D38 2026-09-01 The json field meter is renamed driver

The json field `"meter":"..."` is renamed `"driver":"..."`, since it has not been the
meter type since 2019 and the old name was confusing.

## D39 2026-09-11 Manufacturer specific grammars fail closed

A manufacturer specific block with an unexpected layout produces no fields, so that no
invented values are published, eg for encrypted Qundis walk-by blocks without a key.

## D40 2026-09-19 Home Assistant discovery is generated from the driver

The HA discovery messages are generated from the driver and the fields of the actual
telegram (`--addtelegramdetails`), instead of being hand written and out of date.

## D41 2026-09-22 Dotted version number for the ha-addon

The ha-addon version pattern changed from 3.0.0-123 to 3.0.0.123.

## D42 2026-09-25 Driver tests also run with auto

Every driver test is also run with the auto driver, and the result must be the same as
with the explicit driver.

## D43 2026-09-26 Deprecation with deprecated_by and a date

A deprecated driver or field declares its replacement and a date in the output, eg
`"deprecated_by":"izarv2, update before 2026-12-01"`.

## D44 2026-10-12 Flags fields and a single status field

A field reporting flags has quantity Flags and all its flag names are declared in
`flags { }`; a driver has at most one field with the STATUS attribute.

## D45 2026-11-04 Field naming by meter complexity

drivers/library.xmq gives the naming rules for small, medium and large meters; for a
household meter consumption is implicit, eg `total_m3`, `total_kwh` and `target_m3`.

## D46 2026-11-06 Telegram details on change

`--addtelegramdetails=first` is replaced by `onchange`, so that the discovery is sent again
when a telegram brings new fields; some meters send different fields in different telegrams.

## D47 2026-11-16 Never rename or remove a field

A field of an existing driver is only added, never renamed or removed unless a serious
bug requires it, so that updating never breaks a setup; new names need a new driver, eg
iperlv2 or kamwaterv3.

## D48 2026-11-16 One driver per manufacturer

A driver belongs to one manufacturer, since manufacturers can change their meters and
status bits in different directions. An acquiring manufacturer's code goes in the same
driver, eg the izar codes SAP, HYD and DME.

## D49 2026-12-04 The dll mvt is matched before the tpl mvt

Auto detection tries the dll mvt first and then the tpl mvt, and a match on the dll wins.
Several drivers matching on the same level are resolved by picking the first name
alphabetically.

## D50 2026-12-04 A taken mvt gives a warning

A dynamically loaded driver that registers an mvt already taken by another dynamically
loaded driver gets a warning instead of an exit, and the first driver keeps the mvt.

## D51 2026-12-07 Drivers do not know link modes

Link modes are irrelevant in drivers: a driver does not declare the link modes of its meter
and decodes a telegram whatever link mode it arrived on. The old link mode compatibility
tests in tests/test_linkmodes.sh were removed.

## D52 2026-12-07 Warn when the selected driver does not detect the telegram

A meter with an exact id and a selected driver that detects neither the dll nor the tpl mvt
of its telegram gets a warning once per id, naming the drivers that do; the telegram is still
decoded. A meter with a wildcard id gets no warning, since it listens to many meters.

## D53 2026-12-08 An exact mvt beats a wildcard mvt

Only identical mvts conflict when drivers are loaded, so an exact mvt (SEN,99,07) and an
overlapping wildcard mvt (SEN,*,07) are both registered whatever the load order. On the same
level (dll, then tpl) auto detection prefers the mvt with fewest wildcards, then alphabetically.

## D54 2026-12-21 The field setting decimals limits the printed decimals

A numeric field prints at most `decimals` decimals (0-15, default 6 as before), but never more than the
15 significant digits a double keeps exactly. It is printed with %.*f and trailing zeros removed, not
%.15g, which would print small values with an exponent.

## D55 2026-12-25 A content beginning with 2f2f is encrypted if the key decrypts it

A mode 5 content that begins with 2f2f is still encrypted if the key that would be used decrypts its
first block into 2f2f, unless its encrypted blocks end with 2f2f, the fillers of a decrypted content.
With a key in use an already decrypted content without such fillers is misjudged one time in 65536.

## D56 2026-12-30 Both the outer and the extracted inner telegram are logged

`--logtelegrams` logs a telegram and the telegram extracted from it (`action = ExtractAsTelegram`). Extracted
telegrams pass the same duplicate check as received telegrams, so a replay of the log, or the same telegram
relayed by two bridges, gives one reading.

## D57 2026-12-30 Duplicates are only ignored for 5 minutes

Duplicates have technical causes (repeaters, several dongles, replayed logs) and arrive quickly. Some meters always
send the same telegram, so an identical telegram is accepted again 5 minutes (`--ignoreduplicatestimelimit`) after
the last accepted one, dropped telegrams do not extend the time. The last 100 telegrams are remembered.
