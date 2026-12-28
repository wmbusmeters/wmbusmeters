#!/bin/sh
# Copyright (C) 2026 Fredrik Öhrström (gpl-3.0-or-later)

# Test the warning "meter detection did not match the selected driver" for all combinations
# of builtin drivers, drivers loaded from files (also overriding a builtin driver, with a
# wildcard mvt, from a drivers dir, or given as the meter driver) and telegrams whose dll or
# tpl mvt is detected, detected by another driver, or detected by no driver at all.
# The telegram must always be decoded with the selected driver, the warning is only a warning.

. tests/include.sh

PROG="$1"
TEST=testoutput/driver_mismatch_warning
rm -rf $TEST
mkdir -p $TEST/dir

# iperl detects SEN,68,07.
T68=1844AE4C4455223368077A55000000_041389E20100023B0000
# No builtin driver detects SEN,99,07.
T99=1844AE4C4455223399077A55000000_041389E20100023B0000
# No driver detects SEN,77,15 nor the wildcard SEN,*,07.
T77=1844AE4C4455223377157A55000000_041389E20100023B0000
# The dll mvt SEN,99,37 is detected by no driver, the tpl mvt SEN,68,07 by iperl.
TTPL=2044AE4C445522339937_7244552233AE4C680755000000_041389E20100023B0000

writeDriver()
{
    cat > "$3" <<EOF
// Copyright (C) 2026 Test (gpl-3.0-or-later)
driver {
    name           = $1
    meter_type     = WaterMeter
    default_fields = name,id,total_m3,timestamp
    detect {
        mvt = $2
    }
    fields {
        field {
            name     = total
            quantity = Volume
            match {
                measurement_type = Instantaneous
                vif_range        = Volume
            }
        }
    }
}
EOF
}

writeDriver mydrv SEN,99,07 $TEST/mydrv.xmq
writeDriver iperl SEN,99,07 $TEST/iperl.xmq
writeDriver wilddrv 'SEN,*,07' $TEST/wilddrv.xmq
writeDriver dirdrv SEN,99,07 $TEST/dir/dirdrv.xmq

warningText()
{
    # $1=selected driver $2=correct driver $3=type text $4=type $5=version
    echo "(meter) MyMeter: meter detection did not match the selected driver $1! correct driver is: $2"
    echo "(meter) Not printing this warning again for id: 33225544 mfct: (SEN) Sensus Metering Systems, Germany (0x4cae) type: $3 ($4) ver: $5"
    if [ "$2" = "unknown!" ]
    then
        echo "(meter) please consider opening an issue at https://github.com/wmbusmeters/wmbusmeters/"
        echo "(meter) to add support for this unknown mfct,media,version combination"
    fi
}

# check <testname> <expected stderr file> <args>...
check()
{
    TESTNAME="Test driver mismatch warning: $1"
    EXPECTED="$2"
    shift 2
    $PROG --format=fields --selectfields=name,total_m3 "$@" > $TEST/stdout.txt 2> $TEST/stderr.txt
    RC=$?
    echo "MyMeter;123.529" > $TEST/expected_stdout.txt
    if [ "$RC" = "0" ] && diff "$EXPECTED" $TEST/stderr.txt && diff $TEST/expected_stdout.txt $TEST/stdout.txt
    then
        printOK "$TESTNAME"
    else
        printERROR "$TESTNAME"
        echo "wmbusmeters returned $RC for: $*"
        cat $TEST/stdout.txt
    fi
}

NONE=$TEST/none.txt
: > $NONE

warningText iperl 'unknown!' 'Water meter' 0x07 0x99 > $TEST/w_iperl_99.txt
warningText iperl 'unknown!' 'Hot water (>=90°C) meter' 0x15 0x77 > $TEST/w_iperl_77.txt
warningText mydrv iperl 'Water meter' 0x07 0x68 > $TEST/w_mydrv_68.txt
warningText iperl mydrv 'Water meter' 0x07 0x99 > $TEST/w_iperl_99_mydrv.txt
warningText iperl 'unknown!' 'Water meter' 0x07 0x68 > $TEST/w_iperl_68_overridden.txt
warningText wilddrv 'unknown!' 'Hot water (>=90°C) meter' 0x15 0x77 > $TEST/w_wilddrv_77.txt
warningText kamwater 'unknown!' 'Water meter' 0x07 0x99 > $TEST/w_kamwater_99.txt
warningText iperl dirdrv 'Water meter' 0x07 0x99 > $TEST/w_iperl_99_dirdrv.txt
warningText dirdrv iperl 'Water meter' 0x07 0x68 > $TEST/w_dirdrv_68.txt

# Builtin driver.
check "builtin driver detects dll mvt" $NONE $T68 MyMeter iperl 33225544 NOKEY
check "builtin driver detects tpl mvt" $NONE $TTPL MyMeter iperl 33225544 NOKEY
check "builtin driver, no driver detects" $TEST/w_iperl_99.txt $T99 MyMeter iperl 33225544 NOKEY
check "builtin driver, unknown media" $TEST/w_iperl_77.txt $T77 MyMeter iperl 33225544 NOKEY
check "builtin driver given by alias" $TEST/w_kamwater_99.txt $T99 MyMeter multical21 33225544 NOKEY

# Loaded driver with --driver.
check "loaded driver detects" $NONE --driver=$TEST/mydrv.xmq $T99 MyMeter mydrv 33225544 NOKEY
check "loaded driver, builtin detects" $TEST/w_mydrv_68.txt --driver=$TEST/mydrv.xmq $T68 MyMeter mydrv 33225544 NOKEY
check "builtin driver, loaded detects" $TEST/w_iperl_99_mydrv.txt --driver=$TEST/mydrv.xmq $T99 MyMeter iperl 33225544 NOKEY

# Loaded driver given as the meter driver.
check "driver file detects" $NONE $T99 MyMeter $TEST/mydrv.xmq 33225544 NOKEY
check "driver file, builtin detects" $TEST/w_mydrv_68.txt $T68 MyMeter $TEST/mydrv.xmq 33225544 NOKEY

# Loaded driver overriding the builtin driver with the same name, the builtin mvts are gone.
check "overriding driver detects" $NONE --driver=$TEST/iperl.xmq $T99 MyMeter iperl 33225544 NOKEY
check "overriding driver, builtin mvt" $TEST/w_iperl_68_overridden.txt --driver=$TEST/iperl.xmq $T68 MyMeter iperl 33225544 NOKEY

# Loaded driver with a wildcard version.
check "wildcard mvt detects" $NONE --driver=$TEST/wilddrv.xmq $T99 MyMeter wilddrv 33225544 NOKEY
check "wildcard mvt, no driver detects" $TEST/w_wilddrv_77.txt --driver=$TEST/wilddrv.xmq $T77 MyMeter wilddrv 33225544 NOKEY

# Loaded driver from a drivers dir.
check "drivers dir driver detects" $NONE --driversdir=$TEST/dir $T99 MyMeter dirdrv 33225544 NOKEY
check "drivers dir driver, builtin detects" $TEST/w_dirdrv_68.txt --driversdir=$TEST/dir $T68 MyMeter dirdrv 33225544 NOKEY
check "builtin driver, drivers dir detects" $TEST/w_iperl_99_dirdrv.txt --driversdir=$TEST/dir $T99 MyMeter iperl 33225544 NOKEY

# A wildcard id listens to many meters, it is not warned for.
check "wildcard id" $NONE $T99 MyMeter iperl '3322*' NOKEY

# A c++ driver.
TESTNAME="Test driver mismatch warning: c++ driver, no driver detects"
warningText hydroclima 'unknown!' 'Water meter' 0x07 0x99 > $TEST/w_hydroclima_99.txt
$PROG --format=fields --selectfields=name $T99 MyMeter hydroclima 33225544 NOKEY > $TEST/stdout.txt 2> $TEST/stderr.txt
if diff $TEST/w_hydroclima_99.txt $TEST/stderr.txt
then
    printOK "$TESTNAME"
else
    printERROR "$TESTNAME"
fi
