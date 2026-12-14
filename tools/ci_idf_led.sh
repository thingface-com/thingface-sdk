#!/usr/bin/env bash
# CI of the ESP-IDF port (F1 T0.8): builds the LED example for one target with the IDF 5.5.5 (the one the
# verification uses) and checks that the firmware has none of the test hooks. With "test", it also builds the
# test variant (sdkconfig.test), whose two images must have them. The room the firmware leaves in the 1 MB app of the
# IDF's default table must be at least the one the packer's size warning assumes for the target (decision of 15/10,
# DP29 of the F2: tools/check_app_room.py).
#
#   tools/ci_idf_led.sh <target> [test]
#
# The Wi-Fi of sdkconfig.local and the test CA of main/ca.pem are not in git (examples/led/.gitignore): when missing,
# a fictitious Wi-Fi and a throwaway CA are written, so no secret is ever needed. The room check runs only on those
# two (the packer's rooms were measured with them; a local Wi-Fi or CA changes the firmware's size). A lock
# dependencies.lock.<target> that git keeps must come out of the build unchanged; one that git does not keep is born
# in the build.
set -euo pipefail

target=${1:?uso: tools/ci_idf_led.sh <alvo> [test]}
variant=${2:-}
want_idf="v5.5.5"

root=$(cd "$(dirname "$0")/.." && pwd)
led="$root/examples/led"
cd "$led"

# GitHub runs a container job without the image's entrypoint, so the IDF environment is not exported yet.
if ! command -v idf.py >/dev/null 2>&1; then
    # shellcheck disable=SC1091
    . "${IDF_PATH:?IDF_PATH vazio: rode na imagem espressif/idf}/export.sh" >/dev/null
fi
idf_ver=$(idf.py --version)
if [ "$idf_ver" != "ESP-IDF $want_idf" ]; then
    echo "IDF errado: '$idf_ver' (o CI fixa $want_idf)"
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# fictitious: the firmware is only built, never flashed
ci_wifi='CONFIG_EXAMPLE_WIFI_SSID="ci-sem-wifi"
CONFIG_EXAMPLE_WIFI_PASSWORD="ci-nao-e-segredo"
CONFIG_EXAMPLE_GATEWAY_HOST="gateway.invalid"
CONFIG_EXAMPLE_GATEWAY_PORT=443'
ci_ca_subject="/CN=thingface CI throwaway CA"
ca_size=619
if [ ! -f sdkconfig.local ]; then
    printf '%s\n' "$ci_wifi" > sdkconfig.local
    echo "sdkconfig.local fictício escrito"
fi
if [ ! -f main/ca.pem ]; then
    # a throwaway CA: its key is deleted right away, the certificate only fills the embedded file. Its PEM has 619 or
    # 623 B (the DER of the ECDSA signature and of the random serial vary: 24 and 6 of 30 on 15/10), and the firmware
    # follows in steps of 16 B: with 623 B, the ESP32 and the C6 left 16 B less than the rooms measured with 619 B, and
    # the room check failed about one run in five. Drawn again until it has 619 B.
    for _ in $(seq 1 100); do
        openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
            -subj "$ci_ca_subject" -keyout "$tmp/ca.key" -out main/ca.pem 2>/dev/null
        if [ "$(wc -c < main/ca.pem)" -eq "$ca_size" ]; then
            break
        fi
    done
    if [ "$(wc -c < main/ca.pem)" -ne "$ca_size" ]; then
        echo "main/ca.pem descartável: nenhum de 100 com $ca_size B ($(wc -c < main/ca.pem) B no último)"
        exit 1
    fi
    echo "main/ca.pem descartável gerado ($ca_size B): $(openssl x509 -in main/ca.pem -noout -subject)"
fi
# the CI's inputs, written now or by an earlier run: the ones the packer's rooms were measured with
ci_inputs=0
if [ "$(cat sdkconfig.local)" = "$ci_wifi" ] && [ "$(wc -c < main/ca.pem)" -eq "$ca_size" ] &&
    [ "$(openssl x509 -in main/ca.pem -noout -subject -nameopt compat 2>/dev/null)" = "subject=$ci_ca_subject" ]; then
    ci_inputs=1
fi

lock="dependencies.lock.$target"
if [ -f "$lock" ]; then
    cp "$lock" "$tmp/lock"
fi

build() { # <build dir> <SDKCONFIG_DEFAULTS>
    local t0=$SECONDS
    idf.py -B "$1" -D IDF_TARGET="$target" -D SDKCONFIG="$1/sdkconfig" -D "SDKCONFIG_DEFAULTS=$2" build
    echo "build $1: $((SECONDS - t0)) s"
}

build "build/$target" "sdkconfig.defaults;sdkconfig.local"
python "$root/tools/check_test_hooks.py" "build/$target/devui_led.elf" "build/$target/devui_led.bin"
# the image tools/check_rust_image.py writes for a Rust firmware: from this ELF, the same bytes as the IDF's .bin
python "$root/tests/test_check_rust_image.py" "build/$target"
if [ "$ci_inputs" = 1 ]; then
    python "$root/tools/check_app_room.py" "$target" "build/$target/devui_led.bin"
else
    echo "sobra do app não conferida: sdkconfig.local ou main/ca.pem locais mudam o tamanho do firmware"
fi

if [ -f "$tmp/lock" ]; then
    if ! cmp -s "$tmp/lock" "$lock"; then
        echo "o build mudou $lock, que o git guarda:"
        diff "$tmp/lock" "$lock" || true
        exit 1
    fi
    echo "$lock: igual ao do git"
else
    echo "$lock nasceu no build (fora do git):"
    cat "$lock"
fi

if [ "$variant" = "test" ]; then
    build "build/$target-test" "sdkconfig.defaults;sdkconfig.local;sdkconfig.test"
    # the check must fail here, and for the right reason: hooks found in both files (not "not a devui firmware")
    set +e
    out=$(python "$root/tools/check_test_hooks.py" "build/$target-test/devui_led.elf" \
        "build/$target-test/devui_led.bin")
    rc=$?
    set -e
    echo "$out"
    found=$(grep -c "ganchos de teste no binário" <<<"$out" || true)
    if [ "$rc" -ne 1 ] || [ "$found" -ne 2 ]; then
        echo "a variante de teste devia ter os ganchos nos dois arquivos (saída $rc, achados em $found)"
        exit 1
    fi
    echo "variante de teste: ganchos presentes nos dois arquivos, como devem"
fi
