#!/bin/bash
# test_install.sh SCRIPT: runs install.sh with a key and a release made here.
# The programs that would use the network, apt or root are replaced, and
# nothing of the computer is changed.
set -u
script=$1
folder=$(mktemp -d) || exit 1
trap 'rm -rf -- "$folder"' EXIT
export FOLDER=$folder TMPDIR=$folder/tmp LC_ALL=C.UTF-8 TERM=dumb
unset LANGUAGE
mkdir -p "$folder"/{bin,site,tmp,run,deb/DEBIAN}
package=$(sed -n 's/^readonly PACKAGE="\(.*\)"$/\1/p' "$script")
oldest=$(sed -n 's/^readonly OLDEST="\(.*\)"$/\1/p' "$script")
failures=0 checks=0

fake() { { echo '#!/bin/bash'; cat; } >"$folder/bin/$1"; chmod 755 "$folder/bin/$1"; }
fake curl <<'E'
while [ $# -gt 0 ]; do
    case "$1" in
        -o) out=$2; shift ;;
        --proto|--proto-redir) [ "$2" = "=https" ] || exit 1 ;;
        https://*) from=$1 ;;
    esac
    shift
done
echo "curl $from" >>"$FOLDER/calls"
cp -- "$FOLDER/site/${from##*/}" "$out"
E
fake apt-cache <<'E'
echo "cutefish-toolkit:"
echo "  Candidate: $(cat "$FOLDER/toolkit")"
E
fake dpkg-query <<'E'
[ -s "$FOLDER/installed" ] || exit 1
printf 'ii  %s' "$(cat "$FOLDER/installed")"
E
fake apt-get <<'E'
[ "$1" = -s ] && { cat "$FOLDER/plan"; exit 0; }
echo "apt-get $*" >>"$FOLDER/calls"
echo "pmstatus:x:50.0:Half" >&3
echo "a message of apt"
exit "$(cat "$FOLDER/apt")"
E
fake id <<'E'
[ "$1" = -u ] && echo 1000 || echo "person sudo"
E
fake sudo <<'E'
echo sudo >>"$FOLDER/calls"
[ -e "$FOLDER/refuse" ] && exit 1
while [ "$1" != -- ]; do shift; done; shift
[ -e "$FOLDER/exchange" ] && printf x >>"$5"
exec "$@"
E
fake program <<'E'
echo "$PACKAGE $(cat "$FOLDER/opens")"
E

openssl genpkey -algorithm ed25519 -out "$folder/key.pem" 2>/dev/null || exit 1
key=$(openssl pkey -in "$folder/key.pem" -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n')
sed -e "s/^readonly KEY=.*/readonly KEY=\"$key\"/" \
    -e "s|PATH=/usr/sbin:|PATH=$folder/bin:/usr/sbin:|" \
    -e "s|/run/install|$folder/run/install|" \
    -e "s|\"/usr/bin/\$PACKAGE\"|env PACKAGE=$package $folder/bin/program|" "$script" >"$folder/install.sh"

sign() { openssl pkeyutl -sign -rawin -inkey "$folder/key.pem" -in "$folder/site/update.json" -out "$folder/site/update.json.sig"; }
# release VERSION: a small package with that version, and its signed news.
release() {
    local name=${package}_$1_amd64.deb
    rm -f "$folder"/site/*
    printf 'Package: %s\nVersion: %s\nArchitecture: amd64\nMaintainer: Test <test@example.com>\nDescription: test\n' \
        "$package" "$1" >"$folder/deb/DEBIAN/control"
    dpkg-deb --root-owner-group -b "$folder/deb" "$folder/site/$name" >/dev/null
    printf '{"format":1,"package":"%s","version":"%s","published":"2026-01-01","file":{"name":"%s","size":%s,"sha256":"%s"},"news":{}}\n' \
        "$package" "$1" "$name" "$(stat -c %s "$folder/site/$name")" "$(sha256sum <"$folder/site/$name" | cut -d' ' -f1)" \
        >"$folder/site/update.json"
    sign
}
# How everything is when nothing is wrong.
begin() {
    new=$oldest.1
    release "$new"
    deb=$folder/site/${package}_${new}_amd64.deb
    rm -f "$folder"/{refuse,exchange,installed,calls}
    touch "$folder/calls"
    echo 1.0 >"$folder/toolkit"
    echo "Inst $package ($new local [amd64])" >"$folder/plan"
    echo 0 >"$folder/apt"
    echo "$new" >"$folder/opens"
}
# Without a terminal, as in "curl | bash" of a service.
run() {
    said=$(LANGUAGE=${language-en} setsid -w bash -s -- "$@" <"$folder/install.sh" 2>&1)
    result=$?
}
check() { # NAME CONDITION...
    local name=$1
    shift
    ((++checks))
    "$@" && return
    ((++failures))
    printf 'FAILED: %s: %s\n%s\n' "$name" "$*" "$said"
}
called() { grep -q -- "$1" "$folder/calls"; }
not() { ! "$@"; }
says() { [[ $said == *"$1"* ]]; }
clean() { [ -z "$(ls -A "$folder/tmp" "$folder/run" | grep -v ':$')" ]; }
# Said why, did not ask for root and left nothing.
refused() {
    check "$1" [ $result -eq 1 ]
    check "$1" says "$2"
    check "$1" says "Nothing was changed"
    check "$1" not called sudo
    check "$1" not called apt-get
    check "$1" clean
}

begin; run --check
check "only checks" [ $result -eq 0 ]
check "only checks" says "Only checked"
check "only checks" not called sudo
check "only checks" clean

begin; run --yes
check "installs" [ $result -eq 0 ]
check "installs" says "Log out and back in"
check "installs" called "apt-get .*--no-remove.* install $folder/run/install.*/${package}_${new}_amd64.deb"
check "installs" clean
begin; language=pt_BR; run --yes; unset language
check "in Portuguese" says "Pronto para usar"

begin; run
refused "nobody to ask" "no terminal"

begin; sed -i 's/"published":"2026/"published":"2025/' "$folder/site/update.json"; run --yes
refused "changed news" "authentic"
begin; openssl genpkey -algorithm ed25519 -out "$folder/other.pem" 2>/dev/null
openssl pkeyutl -sign -rawin -inkey "$folder/other.pem" -in "$folder/site/update.json" -out "$folder/site/update.json.sig"; run --yes
refused "another key" "authentic"
begin; : >"$folder/site/update.json.sig"; run --yes
refused "no signature" "download did not work"
begin; printf x | dd of="$deb" bs=1 seek=200 conv=notrunc 2>/dev/null; run --yes
refused "changed package" "authentic"
begin; printf x >>"$deb"; run --yes
refused "longer package" "did not"
begin; release 0.0.1; run --yes
refused "older release" "authentic"
begin; sed -i 's/_amd64.deb"/_amd64.deb;id"/' "$folder/site/update.json"; sed -i 's/"name":"/"name":"..\//' "$folder/site/update.json"; sign; run --yes
refused "another name" "authentic"
begin; rm "$deb"; run --yes
refused "no package" "download did not work"

begin; echo "(none)" >"$folder/toolkit"; run --yes
refused "no repository" "Cutefish repository"
begin; echo "Remv important [1.0]" >>"$folder/plan"; run --yes
refused "removes a program" "would remove important"
begin; echo "Remv cutefish-search [1.0]" >>"$folder/plan"; run --yes
check "its previous name" [ $result -eq 0 ]
check "its previous name" not called "--no-remove"

begin; echo "$new" >"$folder/installed"; run --yes
check "already installed" [ $result -eq 0 ]
check "already installed" says "nothing to do"
check "already installed" not called sudo
begin; echo 0.0.1 >"$folder/installed"; run --yes
check "newer version" says "in place of 0.0.1"
check "newer version" says "already there"

begin; touch "$folder/refuse"; run --yes
check "no password" [ $result -eq 1 ]
check "no password" says "not authorized"
check "no password" says "Nothing was changed"
check "no password" not called apt-get
begin; touch "$folder/exchange"; run --yes
check "exchanged before root" [ $result -eq 1 ]
check "exchanged before root" says "authentic"
check "exchanged before root" not called apt-get
check "exchanged before root" clean
begin; echo 100 >"$folder/apt"; run --yes
check "apt fails" [ $result -eq 1 ]
check "apt fails" says "a message of apt"
check "apt fails" says "fix-broken"
check "apt fails" not says "Nothing was changed"
begin; echo 0 >"$folder/opens"; run --yes
check "does not open" [ $result -eq 1 ]
check "does not open" says "did not open"

begin; run --what
check "unknown option" [ $result -eq 1 ]
check "unknown option" says "Unknown option"
run --help
check "help" says "--check"
said=$(sh "$folder/install.sh" 2>&1); [ "$(readlink -f /bin/sh)" = "$(readlink -f /bin/bash)" ] || check "another shell" says "needs bash"

# A download that was cut runs nothing.
begin; cp "$folder/install.sh" "$folder/whole"
size=$(stat -c %s "$folder/whole")
for part in 10 35 60 85 99; do
    head -c $((size * part / 100)) "$folder/whole" >"$folder/install.sh"
    run --yes
    check "cut at $part%" [ ! -s "$folder/calls" ]
done
head -c $((size - 16)) "$folder/whole" >"$folder/install.sh"; run --yes
check "without the last line" [ ! -s "$folder/calls" ]

echo "test_install: $checks checks, $failures failures"
[ $failures -eq 0 ]
