#!/usr/bin/env bash
# CI of the F2 examples (T12.1, scope §12.8: the examples build at each release): builds examples/ola, formulario and
# painel (or the ones named) for one target with the IDF 5.5.5 (the one of the verification VM),
# checks that none has the test hooks, and that a lock dependencies.lock.<target> that git keeps comes out of the build
# unchanged (one that git does not keep is born in the build, and is printed).
#
#   tools/ci_idf_examples.sh <target> [example ...]
#
# The Wi-Fi and the gateway of sdkconfig.local are not in git: when missing, a fictitious one is written (the firmware
# is only built, never flashed), so no secret is ever needed. main/ca.pem is born empty (the build's roots).
set -euo pipefail

target=${1:?uso: tools/ci_idf_examples.sh <alvo> [exemplo ...]}
shift
if [ $# -eq 0 ]; then
    set -- ola formulario painel
fi
want_idf="v5.5.5"
root=$(cd "$(dirname "$0")/.." && pwd)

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
ci_local='CONFIG_EXAMPLE_WIFI_SSID="ci-sem-wifi"
CONFIG_EXAMPLE_WIFI_PASSWORD="ci-nao-e-segredo"
CONFIG_EXAMPLE_GATEWAY_HOST="gateway.invalid"
CONFIG_EXAMPLE_GATEWAY_PORT=443'

for ex in "$@"; do
    dir="$root/examples/$ex"
    if [ ! -f "$dir/CMakeLists.txt" ]; then
        echo "examples/$ex: não é um exemplo do IDF"
        exit 1
    fi
    cd "$dir"
    if [ ! -f sdkconfig.local ]; then
        printf '%s\n' "$ci_local" > sdkconfig.local
        echo "examples/$ex: sdkconfig.local fictício escrito"
    fi
    lock="dependencies.lock.$target"
    rm -f "$tmp/lock"
    if [ -f "$lock" ]; then
        cp "$lock" "$tmp/lock"
    fi
    t0=$SECONDS
    idf.py -B "build/$target" -D IDF_TARGET="$target" -D SDKCONFIG="build/$target/sdkconfig" \
        -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
    # o binário leva o nome do project() do CMakeLists.txt, que nem sempre é devui_<pasta> (chamar-outro, estado-da-placa
    # e hora-local: devui_chamar_outro, devui_estado e devui_hora_local)
    proj=$(sed -n 's/^project(\([A-Za-z0-9_]*\)).*/\1/p' CMakeLists.txt)
    if [ -z "$proj" ]; then
        echo "examples/$ex: sem project() no CMakeLists.txt" >&2
        exit 1
    fi
    app="build/$target/$proj"
    echo "examples/$ex $target: $((SECONDS - t0)) s, $(wc -c < "$app.bin") B"
    python "$root/tools/check_test_hooks.py" "$app.elf" "$app.bin"
    if [ -f "$tmp/lock" ]; then
        if ! cmp -s "$tmp/lock" "$lock"; then
            echo "o build mudou examples/$ex/$lock, que o git guarda:"
            diff "$tmp/lock" "$lock" || true
            exit 1
        fi
        echo "examples/$ex/$lock: igual ao do git"
    else
        echo "examples/$ex/$lock nasceu no build (fora do git):"
        cat "$lock"
    fi
done
