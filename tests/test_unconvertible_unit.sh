#!/bin/sh

. tests/include.sh
PROG="$1"
mkdir -p testoutput
OUTPUT=testoutput/unconvertible_unit.json
ERRS=testoutput/unconvertible_unit.err

# An iem3000 telegram with a reactive energy record (subunit 1) in MJ, which cannot be
# converted to the kvarh of total_reactive_energy_consumption. Found by fuzzing, it used to abort.
TELEGRAM=1144A34C78563412130278_84400E01000000
"$PROG" --format=json "$TELEGRAM" test iem3000 12345678 NOKEY > "$OUTPUT" 2> "$ERRS"
RES="$?"
if [ "$RES" = "0" ] && \
   jq -e '.id == "12345678" and .total_reactive_energy_consumption_kvarh == null' "$OUTPUT" >/dev/null && \
   grep -q "cannot convert mj to kvarh for field total_reactive_energy_consumption" "$ERRS"
then
    printOK "a value in a unit that cannot be converted is ignored"
else
    cat "$OUTPUT" "$ERRS"
    printERROR "a value in a unit that cannot be converted was not ignored (rc=$RES)"
    exit 1
fi
