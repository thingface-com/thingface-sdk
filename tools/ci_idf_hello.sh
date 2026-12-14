#!/usr/bin/env bash
# CI of the hello world of scope §6.3 (F1 T2.9) and of the SDK as a component of the ESP Component Registry (T2.14):
# builds examples/hello, which takes the SDK only by its declared dependency (main/idf_component.yml), and checks
# what the build resolved from the Registry against examples/hello/components.pinned (tools/check_lock.py). With
# "packed", the same project is built against the package of tools/pack_component.py, in a copy whose override_path
# points to it: the package must be enough by itself.
#
#   tools/ci_idf_hello.sh <target> [packed]
#
# sdkconfig.local (the Wi-Fi and a test endpoint) and devui_roots.pem are not in git: when missing, a fictitious Wi-Fi
# and a throwaway CA are written, so no secret is ever needed.
set -euo pipefail

target=${1:?uso: tools/ci_idf_hello.sh <alvo> [packed]}
mode=${2:-}
root=$(cd "$(dirname "$0")/.." && pwd)
src="$root/examples/hello"

if ! command -v idf.py >/dev/null 2>&1; then
    # shellcheck disable=SC1091
    . "${IDF_PATH:?IDF_PATH vazio: rode na imagem espressif/idf}/export.sh" >/dev/null
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

proj="$src"
if [ "$mode" = "packed" ]; then
    python "$root/tools/pack_component.py" "$tmp/pkg"
    cp -r "$src" "$tmp/hello"
    rm -rf "$tmp/hello/build" "$tmp/hello/managed_components"
    sed -i "s#override_path: .*#override_path: \"$tmp/pkg/devui\"#" "$tmp/hello/main/idf_component.yml"
    grep -q "override_path: \"$tmp/pkg/devui\"" "$tmp/hello/main/idf_component.yml"
    proj="$tmp/hello"
fi
cd "$proj"

if [ ! -f sdkconfig.local ]; then
    cat > sdkconfig.local <<'EOF'
CONFIG_HELLO_WIFI_SSID="ci-sem-wifi"
CONFIG_HELLO_WIFI_PASSWORD="ci-nao-e-segredo"
CONFIG_DEVUI_ENDPOINT_TEST=y
CONFIG_DEVUI_ENDPOINT_HOST="gateway.invalid"
CONFIG_DEVUI_ENDPOINT_PORT=443
CONFIG_DEVUI_ENDPOINT_ROOTS="devui_roots.pem"
EOF
    echo "sdkconfig.local fictício escrito"
fi
if [ ! -f devui_roots.pem ]; then
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
        -subj "/CN=thingface CI throwaway CA" -keyout "$tmp/ca.key" -out devui_roots.pem 2>/dev/null
    echo "devui_roots.pem descartável gerado"
fi

b="build/$target"
idf.py -B "$b" -D IDF_TARGET="$target" -D SDKCONFIG="$b/sdkconfig" \
    -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
python "$root/tools/check_lock.py" "$b/dependencies.lock" "$src/components.pinned"
python "$root/tools/check_test_hooks.py" "$b/devui_hello.elf" "$b/devui_hello.bin"
