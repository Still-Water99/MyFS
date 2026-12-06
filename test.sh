#!/bin/sh
# Full check: build, unit tests, a real workload on a mounted image, remount, then fsck.
# Usage: ./test.sh        (from /mnt/d/os inside WSL; images live in $HOME, see Makefile)
cd "$(dirname "$0")" || exit 1
IMG=$HOME/full.img
MNT=$HOME/mnt_full
PASS=0; FAIL=0

check() {   # check "<description>" <command...>
    desc=$1; shift
    if "$@" >/dev/null 2>&1; then PASS=$((PASS + 1)); echo "  ok    $desc"
    else FAIL=$((FAIL + 1)); echo "  FAIL  $desc"; fi
}

echo "== build"
make all >/dev/null || { echo "build failed"; exit 1; }

echo "== unit tests"
OUT=$(make test 2>&1)
for t in "ALL TESTS PASSED" "ALL DIR TESTS PASSED" "ALL FILE TESTS PASSED" "ALL TRUNCATE TESTS PASSED" \
         "ALL REMOVE TESTS PASSED" "ALL RENAME TESTS PASSED" "ALL FSCK TESTS PASSED"; do
    check "$t" grep -q "$t" <<EOF
$OUT
EOF
done

echo "== mounted workload"
fusermount3 -u "$MNT" 2>/dev/null; mkdir -p "$MNT"
./mkfs "$IMG" >/dev/null
./myfs "$IMG" "$MNT" -s || { echo "mount failed"; exit 1; }
SRC=$(mktemp); head -c 1000000 /dev/urandom > "$SRC"
check "mkdir -p"                    mkdir -p "$MNT/a/b/c"
check "write and read back"         sh -c "echo hello > '$MNT/a/f' && [ \"\$(cat '$MNT/a/f')\" = hello ]"
check "overwrite with >"            sh -c "echo hi > '$MNT/a/f' && [ \"\$(cat '$MNT/a/f')\" = hi ]"
check "append with >>"              sh -c "echo there >> '$MNT/a/f' && [ \"\$(wc -l < '$MNT/a/f')\" = 2 ]"
check "1 MB copy, same checksum"    sh -c "cp '$SRC' '$MNT/big' && cmp -s '$SRC' '$MNT/big'"
check "sparse file uses 2 blocks"   sh -c "dd if=/dev/zero of='$MNT/s' bs=1 count=1 seek=100000 status=none && [ \"\$(stat -c %b '$MNT/s')\" = 16 ]"   # 1 data + 1 indirect
check "too big is refused"          sh -c "! head -c 5000000 /dev/zero > '$MNT/huge'"
check "truncate -s"                 sh -c "truncate -s 5000 '$MNT/big' && [ \"\$(stat -c %s '$MNT/big')\" = 5000 ]"
check "mv file"                     mv "$MNT/a/f" "$MNT/a/b/g"
check "mv directory"                sh -c "mkdir '$MNT/z' && mv '$MNT/a/b' '$MNT/z/' && [ -f '$MNT/z/b/g' ]"
check "can't move dir into itself"  sh -c "! mv '$MNT/z' '$MNT/z/b/' 2>/dev/null"
check "rmdir non-empty refused"     sh -c "! rmdir '$MNT/z' 2>/dev/null"
check "rm -r"                       rm -r "$MNT/a" "$MNT/huge"
check "touch sets time"             sh -c "touch -d '2020-01-02' '$MNT/s' && stat -c %y '$MNT/s' | grep -q 2020"
check "df shows the space"          sh -c "df '$MNT' | grep -q myfs"
fusermount3 -u "$MNT"

echo "== after remount"
./myfs "$IMG" "$MNT" -s
check "files survive"               sh -c "[ \"\$(cat '$MNT/z/b/g')\" = \"\$(printf 'hi\nthere')\" ]"
check "truncated size survives"     sh -c "[ \"\$(stat -c %s '$MNT/big')\" = 5000 ]"
check "data survives"               sh -c "head -c 5000 '$SRC' | cmp -s - '$MNT/big'"
fusermount3 -u "$MNT"
rm -f "$SRC"

echo "== fsck"
check "image is consistent"         ./fsck "$IMG"
./fsck "$IMG" | tail -2 | sed 's/^/        /'

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
