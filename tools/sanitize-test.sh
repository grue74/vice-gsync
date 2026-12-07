#!/bin/bash
# Usage: tools/sanitize-test.sh EVIDENCE-DIR
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$root/vice/out/sanitize
tp=$root/vice/out/testprogs
evidence=$(mkdir -p "$1" && cd "$1" && pwd)
suites="selftest general/Lorenz-2.15 CPU interrupts SID CIA/irqdelay CIA/timerbasics C64/autostart VICII/border"
bison=$(brew --prefix bison)
export PATH="$bison/bin:/usr/bin:$PATH" CC=/usr/bin/clang CXX=/usr/bin/clang++ OBJC=/usr/bin/clang
unset LDFLAGS CPPFLAGS

[ -x "$root/vice/configure" ] || (cd "$root/vice" && ./autogen.sh)
mkdir -p "$build" "$evidence/bin"
[ -f "$build/Makefile" ] || (cd "$build" && ../../configure --prefix="$build/prefix" --enable-headlessui --enable-sanitizer --with-fastsid) > "$evidence/configure.log" 2>&1
make -C "$build" -j"$(sysctl -n hw.ncpu)" install > "$evidence/build.log" 2>&1

[ -d "$tp/.svn" ] || svn checkout -q --depth empty -r 46514 https://svn.code.sf.net/p/vice-emu/code/testprogs "$tp"
for dir in testbench $suites; do
    [ "$dir" = selftest ] || svn update -q --parents --set-depth infinity -r 46514 "$tp/$dir"
done
ln -sf "$build/prefix/bin/c1541" "$build/prefix/bin/petcat" "$evidence/bin/"
ln -sf /usr/bin/false "$evidence/bin/micro64disktool"
echo "EMUDIR=\"$build/prefix/bin/\"" > "$tp/testbench/Makefile.config"
cd "$tp/testbench"
PATH="$evidence/bin:$PATH" make -s x64sc-testlist.txt cmpscreens

failed_suites=
for suite in $suites; do
    name=${suite//\//-}
    filter=../$suite/
    [ "$suite" = selftest ] && filter=./selftest/
    PATH="$evidence/bin:$PATH" ASAN_OPTIONS="exitcode=255:log_path=$evidence/asan" \
        UBSAN_OPTIONS="print_stacktrace=1:log_path=$evidence/ubsan" \
        ./testbench.sh x64sc "$filter" --verbose > "$evidence/$name.log" 2>&1 || {
        echo "$suite: testbench exited $?" >> "$evidence/$name.log"
        failed_suites="$failed_suites $suite"
    }
    grep -v '^#' x64sc-result.txt > "$evidence/$name.result.txt" || true
done

cat "$evidence"/*.result.txt | awk -F, 'function key(  k, i) { k = $1 "," $2; for (i = 4; i <= NF; i++) k = k "," $i; return k }
    NR == FNR { base[key()] = $3; next }
    { n[$3]++; if ($3 != "ok" && base[key()] != $3) { new++; print "  differs from upstream r45942 (" (key() in base ? base[key()] : "absent") "): " $0 } }
    END { printf "tests:"; for (s in n) printf " %s %d", s, n[s]; printf "\nunexplained (non-ok status that differs from upstream r45942): %d\n", new }' \
    results/x64sc-r45942-result.txt - | tee "$evidence/summary.txt"
reports=$(cat "$evidence"/asan.* "$evidence"/ubsan.* 2>/dev/null | grep -E 'ERROR: AddressSanitizer|runtime error' | sed 's/^==[0-9]*==//' | sort | uniq -c || true)
echo "sanitizer reports: $(printf '%s' "$reports" | grep -c . || true)" | tee -a "$evidence/summary.txt"
printf '%s\n' "$reports" | tee -a "$evidence/summary.txt"
echo "failed suites:${failed_suites:- none}" | tee -a "$evidence/summary.txt"
echo "evidence: $evidence" | tee -a "$evidence/summary.txt"
unexplained=$(sed -n 's/^unexplained.*: //p' "$evidence/summary.txt")
[ "$unexplained" = 0 ] && [ -z "$reports" ] && [ -z "$failed_suites" ]
