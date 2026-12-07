#!/bin/bash
# Usage: tools/render-check.sh headless EVIDENCE-DIR | window EVIDENCE-DIR X64SC
set -uo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
evidence=$(mkdir -p "$2" && cd "$2" && pwd)
if [ "$1" = headless ]; then
    SDKROOT=$(xcrun --show-sdk-path) make -C "$root/vice/src/arch/gtk3/tests" OUT="$evidence" crt > "$evidence/headless.log" 2>&1
    status=$?
    grep -E '^(CRT|Packaged)' "$evidence/headless.log"
    [ $status = 0 ] || tail -20 "$evidence/headless.log"
    echo "evidence: $evidence"
    exit $status
fi
binary=$3
launch=("$binary")
data=$root/vice/data
case $binary in
    */Contents/Resources/bin/*)
        launch=("${binary%/bin/*}/VICE.sh")
        data=${binary%/bin/*}/share/vice
        export PROGRAM=${binary##*/} VICE_INITIAL_CWD=$PWD ;;
esac
failed=0

check() {
    if "${@:2}" > /dev/null 2>&1; then echo "PASS $1"; else echo "FAIL $1"; failed=1; fi
}

run() {
    local name=$1
    shift
    rm -f "$evidence/$name".csv*
    VICE_PRESENT_STATS="$evidence/$name.csv" "${launch[@]}" -default -directory "$data" -sounddev dummy -limitcycles 12000000 "$@" \
        > "$evidence/$name.log" 2>&1
    echo "exit status $?" >> "$evidence/$name.log"
    python3 "$root/vice/src/arch/gtk3/present_stats.py" "$evidence/$name.csv".canvas* > "$evidence/$name.stats" 2>&1
    check "$name: ran to -limitcycles" grep -q 'cycle limit reached' "$evidence/$name.log"
    check "$name: Metal initialised" bash -c "! grep -q 'Metal initialization failed' '$evidence/$name.log' && head -1 '$evidence/$name.csv'.canvas* | grep -q presented_ms"
    check "$name: Metal presented every row" grep -qE 'coverage: ([0-9]+)/\1$' "$evidence/$name.stats"
}

check "console unlocked, so macOS shows the windows" bash -c "session=\$(ioreg -n Root -d1 -a) && ! printf '%s' \"\$session\" | grep -A1 CGSSessionScreenIsLocked | grep -q true"
rm -f "$evidence/shader-default.png" "$evidence/shader-flat.png"
printf '%s\n' "scrsh \"$evidence/shader-default.png\" 6" 'resset "VICIICRTShaderScanlines" "0"' \
    'resset "VICIICRTShaderCurved" "0"' "scrsh \"$evidence/shader-flat.png\" 6" x > "$evidence/shader.mon"
run shader -VICIIfilter 3 -initbreak ready -moncommands "$evidence/shader.mon"
for png in shader-default shader-flat; do
    check "$png: 1440x1080 shader capture" bash -c "sips -g pixelWidth -g pixelHeight '$evidence/$png.png' | tr -s ' \n' ' ' | grep -q 'pixelWidth: 1440 pixelHeight: 1080'"
done
check "shader: scanline/curvature change alters the shader output" bash -c "[ -s '$evidence/shader-default.png' ] && [ -s '$evidence/shader-flat.png' ] && ! cmp -s '$evidence/shader-default.png' '$evidence/shader-flat.png'"

run paced -VICIIfilter 0 -VICIIvsync -VICIIframedoubling 0 -VICIIframepacing
check "paced: presents wait for their target" grep -q '^paced presents' "$evidence/paced.stats"
run unpaced -VICIIfilter 0 -VICIIvsync -VICIIframedoubling 0 +VICIIframepacing
check "unpaced: no paced presents" bash -c "! grep -q '^paced presents' '$evidence/unpaced.stats'"
run doubled -VICIIfilter 0 -VICIIvsync -VICIIframedoubling 2
check "doubled: forced doubling repeats frames" bash -c "! grep -q 'repeat 0,' '$evidence/doubled.stats' && grep -q 'repeat [0-9]' '$evidence/doubled.stats'"
check "unpaced: doubling off repeats nothing" grep -q 'repeat 0,' "$evidence/unpaced.stats"

grep -hE '^presents:|coverage|^paced presents' "$evidence"/*.stats
echo "evidence: $evidence"
exit $failed
