#!/bin/sh

. tests/include.sh

PROG="$1"

mkdir -p testoutput
TEST=testoutput

TESTNAME="Test list-envs and list-fields"
TESTRESULT="ERROR"

$PROG --listenvs=amiplus | sort > $TEST/test_output.txt 2>&1

cat <<EOF | sort > $TEST/test_expected.txt
METER_DEVICE
METER_ID
METER_JSON
METER_DRIVER
METER_MEDIA
METER_TYPE
METER_NAME
METER_RSSI_DBM
METER_TIMESTAMP
METER_TIMESTAMP_LT
METER_TIMESTAMP_UT
METER_TIMESTAMP_UTC
METER_TOTAL_ENERGY_CONSUMPTION_KWH
METER_CURRENT_POWER_CONSUMPTION_KW
METER_TOTAL_ENERGY_PRODUCTION_KWH
METER_CURRENT_POWER_PRODUCTION_KW
METER_VOLTAGE_AT_PHASE_1_Volt
METER_VOLTAGE_AT_PHASE_2_Volt
METER_VOLTAGE_AT_PHASE_3_Volt
METER_AMPERAGE_AT_PHASE_1_Ampere
METER_AMPERAGE_AT_PHASE_2_Ampere
METER_AMPERAGE_AT_PHASE_3_Ampere
METER_DEVICE_DateTimeLT
METER_TOTAL_ENERGY_CONSUMPTION_TARIFF_1_KWH
METER_TOTAL_ENERGY_CONSUMPTION_TARIFF_2_KWH
METER_TOTAL_ENERGY_CONSUMPTION_TARIFF_3_KWH
METER_TOTAL_ENERGY_PRODUCTION_TARIFF_1_KWH
METER_TOTAL_ENERGY_PRODUCTION_TARIFF_2_KWH
METER_TOTAL_ENERGY_PRODUCTION_TARIFF_3_KWH
METER_MAX_POWER_CONSUMPTION_KW
METER_ABSOLUTE_MAX_POWER_CONSUMPTION_KW
METER_POWER_LIMITER_THRESHOLD_KW
METER_TOTAL_ENERGY_CONSUMPTION_TARIFF_4_KWH
METER_TOTAL_ENERGY_PRODUCTION_TARIFF_4_KWH
METER_TOTAL_REACTIVE_ENERGY_INDUCTIVE_KVARH
METER_TOTAL_REACTIVE_ENERGY_CAPACITIVE_KVARH
METER_REACTIVE_POWER_INDUCTIVE_KVAR
METER_REACTIVE_POWER_CAPACITIVE_KVAR
EOF

if [ "$?" = "0" ]
then
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        if [ "$USE_MELD" = "true" ]
        then
            meld $TEST/test_expected.txt $TEST/test_output.txt
        fi
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]
then
    printERROR "$TESTNAME"
    exit 1
fi

$PROG --listfields=amiplus | sort > $TEST/test_output.txt 2>&1

cat <<EOF | sort > $TEST/test_expected.txt
                                    id  The meter id number.
                                  name  Your name for the meter.
                                 media  What does the meter measure?
                                 meter  Meter driver.
                             timestamp  Timestamp when wmbusmeters received the telegram. Local time for hr/fields UTC for json.
                          timestamp_ut  Unix timestamp when wmbusmeters received the telegram.
                          timestamp_lt  Local time when wmbusmeters received the telegram.
                         timestamp_utc  UTC time when wmbusmeters received the telegram.
                                device  The wmbus device that received the telegram.
                              rssi_dbm  The rssi for the received telegram as reported by the device.
          total_energy_consumption_kwh  The total energy consumption recorded by this meter.
          current_power_consumption_kw  Current power consumption.
           total_energy_production_kwh  The total energy production recorded by this meter.
           current_power_production_kw  Current power production.
                  voltage_at_phase_1_v  Voltage at phase L1.
                  voltage_at_phase_2_v  Voltage at phase L2.
                  voltage_at_phase_3_v  Voltage at phase L3.
                 amperage_at_phase_1_a  Amperage at phase L1.
                 amperage_at_phase_2_a  Amperage at phase L2.
                 amperage_at_phase_3_a  Amperage at phase L3.
                       device_datetime  Device date time.
 total_energy_consumption_tariff_1_kwh  The total energy consumption recorded by this meter on tariff 1.
 total_energy_consumption_tariff_2_kwh  The total energy consumption recorded by this meter on tariff 2.
 total_energy_consumption_tariff_3_kwh  The total energy consumption recorded by this meter on tariff 3.
  total_energy_production_tariff_1_kwh  The total energy production recorded by this meter on tariff 1.
  total_energy_production_tariff_2_kwh  The total energy production recorded by this meter on tariff 2.
  total_energy_production_tariff_3_kwh  The total energy production recorded by this meter on tariff 3.
              max_power_consumption_kw  The maximum demand indicator (maximum 15-min average power consumption recorded this month).
     absolute_max_power_consumption_kw  Deprecated.
            power_limiter_threshold_kw  The currently active power limit configured by the utility (OBIS 1-0:15.35.0). If consumption within the 15-minute integration period exceeds this threshold, the meter opens its built-in disconnector. A value of 0 indicates that no limiting mode is active.
 total_energy_consumption_tariff_4_kwh  The total energy consumption recorded by this meter on tariff 4.
  total_energy_production_tariff_4_kwh  The total energy production recorded by this meter on tariff 4.
 total_reactive_energy_inductive_kvarh  The total inductive reactive energy recorded by this meter.
total_reactive_energy_capacitive_kvarh  The total capacitive reactive energy recorded by this meter.
         reactive_power_inductive_kvar  Current inductive reactive power.
        reactive_power_capacitive_kvar  Current capacitive reactive power.
EOF

if [ "$?" = "0" ]
then
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" = "0" ]
    then
        printOK "$TESTNAME"
        TESTRESULT="OK"
    else
        printERROR "$TESTNAME"
        if [ "$USE_MELD" = "true" ]
        then
            meld $TEST/test_expected.txt $TEST/test_output.txt
        fi
    fi
fi

if [ "$TESTRESULT" = "ERROR" ]
then
    printERROR "$TESTNAME"
    exit 1
fi
