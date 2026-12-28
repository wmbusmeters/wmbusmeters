#!/bin/sh

. tests/include.sh

PROG="$1"
TEST=testoutput
mkdir -p $TEST

TESTNAME="Test encrypted content that begins with 2f2f"
TESTRESULT="OK"

# The encrypted content of a mode 5 telegram begins with 2f2f, like a decrypted content does, for one
# telegram in 65536. Such a telegram is encrypted and must be decrypted. The telegrams below have
# the content of telegrams in the driver tests, encrypted again with another id and access number.

# The number of warnings that the decryption is expected to print. Nothing else may be printed.
TPL_WARNINGS=0

# decode <the expected json of the fields> <the fields> <telegram> <name> <driver> <id> <key>
decode()
{
    printf '%s\n' "$1" | jq -c . > $TEST/test_expected.txt
    FIELDS="$2"
    shift 2
    $PROG --format=json "$@" 2> $TEST/test_stderr.txt | jq -c "{$FIELDS}" > $TEST/test_output.txt
    diff $TEST/test_expected.txt $TEST/test_output.txt
    if [ "$?" != "0" ] || [ ! -s $TEST/test_expected.txt ] ||
       [ "$(grep -c '^(TPL) warning: ' $TEST/test_stderr.txt)" != "$TPL_WARNINGS" ] ||
       [ "$(grep -c '' $TEST/test_stderr.txt)" != "$TPL_WARNINGS" ]
    then
        cat $TEST/test_stderr.txt
        TESTRESULT="ERROR"
    fi
}

cat > $TEST/driver.xmq <<EOF
driver {
    name           = defaultkeys
    meter_type     = HeatMeter
    default_fields = name,id,total_kwh,timestamp
    default_keys {
        key = FFEEDDCCBBAA99887766554433221100
        key = 00112233445566778899AABBCCDDEEFF
    }
    detect {
        mvt = TST,40,04
    }
    fields {
        field {
            name     = total
            quantity = Energy
            info     = 'The total heat energy consumption recorded by this meter.'
            match {
                measurement_type = Instantaneous
                vif_range        = AnyEnergyVIF
            }
        }
    }
}
EOF

# The meter has a key. The telegram was dropped: should have been fully encrypted, but was not.
decode '{"id":"27202154","total_m3":904.398}' 'id,total_m3' \
       2E4401065421202705077A240020852F2FCDE074089DD8028ADA2F25C37EB6F7C887EC1A51649C84611912F86D1C2F \
       Water apator162 27202154 00112233445566778899AABBCCDDEEFF

# The meter has no key and the default key of the manufacturer decrypts the telegram.
# The encrypted bytes were decoded as plain content: total_energy_consumption_kwh 473266.666667 and no other value.
decode '{"id":"69758480","total_energy_consumption_kwh":5197,"total_volume_m3":459.384}' 'id,total_energy_consumption_kwh,total_volume_m3' \
       5E44A5118084756940047A630050052F2F7412BD2521A638997A81AF4D67B2C00D66B4A137ABD0605D738131030E50FF19653373A35BDBBD0CE95D879733D7C6E1C19D3FE73AD25860439A270F6066AF904BE096F6C795D3A489CABC7FC9A2 \
       Heat sharky 69758480 NOKEY

# The decrypt check bytes of this meter are 609b first and 2f2f last. The telegram was dropped.
decode '{"id":"11223496","current_power_consumption_kw":0.259,"max_power_consumption_kw":3.492}' 'id,current_power_consumption_kw,max_power_consumption_kw' \
       5E440CAE9634221101027AA10050052F2F155CAF93581FBE1CA3F082ED5EC9E28BD7E94A627EB91C9B3742563699C26A58B3DE4DF18D06BCA9FEDC53AE08131F84BC53CE76440DDCE9229E9ED3DDA5E152CEDC74B5328AB1B30E4BD1A2DA9B \
       Electricity sanxing 11223496 38852fe01b9427ffcdf549b50190721a

# A long tpl header, the iv is made of the tpl fields. The telegram was dropped.
decode '{"id":"61070311","total_m3":466.472}' 'id,total_m3' \
       76442104720007612507721103076121042507640060052F2F00DE80B39BBC3B6AE3ED53399FEB3B1377E0C6CE83F10F81C211E2BDFE663BBFDCA7B886E15B691D5B5A5AD87FC684E8F73AA7DE2E08A9C7D49D969737A566E874B4CC64C9FF5D3953B08F92C1AEB4912949051DA21EDA7F541BE6DF5B46 \
       Vatten aventieswm 61070311 00112233445566778899AABBCCDDEEFF

# One encrypted block, followed by content that is not encrypted and ends with 2f fillers.
# The telegram was dropped.
decode '{"id":"80000009","temperature_c":21.52,"co2_ppm":256}' 'id,temperature_c,co2_ppm' \
       2B44961509000080501B7A6E0010252F2F651B25969A46C050CF46C15E7964027C03324F4300010F2F2F2F2F \
       FAKE elvsense 80000009 00112233445566778899AABBCCDDEEFF

# The content is shorter than its four encrypted blocks: three whole blocks and seven bytes that
# are not encrypted and end with 2f fillers. The decryption warns twice about it. The telegram was dropped.
TPL_WARNINGS=2
decode '{"id":"21400034","t1_temperature_c":18.8,"t2_temperature_c":17.2}' 'id,t1_temperature_c,t2_temperature_c' \
       4544010634004021420C7A6A0040252F2F8D88968196F5864C8E1A8FB09819C9219DB5E1D8ED994B129B16931F2FD6F71ABF1FCD9C62C0D8E76DBD44B9CE2902FD1700002F2F \
       Heat2 elf2 21400034 00112233445566778899AABBCCDDEEFF
TPL_WARNINGS=0

# The meter has no key and the second default key of the driver decrypts the telegram. It has
# the content of the sharky telegram above. The encrypted bytes were decoded as plain content.
decode '{"id":"12346820","total_kwh":5197}' 'id,total_kwh' \
       5E4474522068341240047A380050052F2F1E37098FA5684DD6E04BB8948A3B786CB0FED6413056A2A4A7578DA99865BD58B43FF2479F94AC5B853BAB443FF88E21DE3668BB368167EAACF2AF2CBE9B213114B7277C7B045CAAC2AFEE8775ED \
       Heat $TEST/driver.xmq 12346820 NOKEY

# This telegram is not encrypted, but the default key happens to decrypt its first block into 2f2f.
# Its encrypted blocks end with 2f fillers, as in a decrypted content, so it is not taken as encrypted.
decode '{"id":"69696969","total_energy_consumption_kwh":7079,"total_volume_m3":459.384}' 'id,total_energy_consumption_kwh,total_volume_m3' \
       5E44A5116969696940047ABE0050052F2F0C06797000008C1006000000000C13849345000C2B000000000B3B0000000A5A06020A5E08020A6202F00B26110201CC020623500000CC021329554400C2026CDF2C2F2F2F2F2F2F2F2F2F2F2F2F \
       Heato sharky 69696969 NOKEY

if [ "$TESTRESULT" = "ERROR" ]
then
    printERROR "$TESTNAME"
    exit 1
fi
printOK "$TESTNAME"
