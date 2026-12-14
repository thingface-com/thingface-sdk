#!/bin/bash
# The SDK's check of the orders of the CA rehearsal (F2 T10.2): the MOVE and the order of life that
# thingface-server-cs/tools/ca-rehearsal.sh signs in the SoftHSM2 tokens, read by devui_order_check (tests/order_check.c)
# as a device in the order's scope reads them, and the controls.
# Usage: tools/order_check_ensaio.sh <rehearsal out dir> <SDK build dir, with OpenSSL>
#   the out dir holds ceremony/ (order-*.pub.pem, roots.pem) and work/orders/ (order-1.bin, order-2.bin); only the
#   public files are read.
set -uo pipefail

out="${1:?uso: order_check_ensaio.sh <pasta do ensaio> <pasta do build do SDK>}"
build="${2:?uso: order_check_ensaio.sh <pasta do ensaio> <pasta do build do SDK>}"
OC="$build/tests/order_check"
cer="$out/ceremony"
ord="$out/work/orders"
[ -x "$OC" ] || { echo "falta $OC (o build do SDK com OpenSSL)" >&2; exit 2; }
for f in "$cer/order-active.pub.pem" "$cer/roots.pem" "$ord/order-1.bin" "$ord/order-2.bin"; do
    [ -f "$f" ] || { echo "falta $f" >&2; exit 2; }
done
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
fails=0
DEV=aaaaaaaaaaaaaaaaaaaaaaaaaa # the first device of the rehearsal's orders
# expect <exit wanted: 0 or 1> <description> <order_check args...>
expect() {
    local want="$1" what="$2"
    shift 2
    "$OC" "$@" >"$work/last.log" 2>&1
    local got=$?
    if [ "$got" -eq "$want" ]; then echo "ok      $what"; else echo "FALHOU  $what (esperado $want, saída $got)"; fails=$((fails + 1)); fi
    sed 's/^/        /' "$work/last.log"
}
base=(--keys "$cer" --host gw.thingface.com)

expect 0 "a MOVE e a ordem de vida do SoftHSM2 passam na conferência do SDK" \
    "${base[@]}" --device "$DEV" "$ord/order-1.bin" "$ord/order-2.bin"
expect 0 "o outro device do escopo também aceita" \
    "${base[@]}" --device abaaaaaaaaaaaaaaaaaaaaaaaa "$ord/order-1.bin" "$ord/order-2.bin"
# controls
expect 0 "controle: a assinatura refeita por uma chave fora das três é recusada (signature)" \
    "${base[@]}" --device "$DEV" --forge --expect signature "$ord/order-1.bin" "$ord/order-2.bin"
openssl ecparam -name prime256v1 -genkey -noout -out "$work/fora.key" 2>/dev/null &&
    openssl pkey -in "$work/fora.key" -pubout -out "$work/fora.pub.pem" 2>/dev/null
expect 0 "controle: um device com outra chave ativa recusa a ordem de vida (signature)" \
    "${base[@]}" --device "$DEV" --active-key "$work/fora.pub.pem" --expect signature "$ord/order-2.bin"
# altered after it was signed: the last byte of the second device of the scope, which no step before the signature's
# looks at (the first device, the one checking, stays in the list)
python3 - "$ord/order-2.bin" "$work/vida-alterada.bin" <<'EOT' || fails=$((fails + 1))
import base64, sys
b = open(sys.argv[1], "rb").read()
other = base64.b32decode("abaaaaaaaaaaaaaaaaaaaaaaaa".upper() + "======")
assert b.count(other) == 1, "o 2º device não aparece uma vez na ordem"
i = b.index(other) + 15
open(sys.argv[2], "wb").write(b[:i] + bytes([b[i] ^ 0x01]) + b[i + 1:])
EOT
expect 0 "controle: a ordem alterada depois de assinada é recusada" \
    "${base[@]}" --device "$DEV" --expect signature "$work/vida-alterada.bin"
expect 0 "controle: um device fora do escopo recusa (scope)" \
    "${base[@]}" --device baaaaaaaaaaaaaaaaaaaaaaaaa --expect scope "$ord/order-1.bin"
expect 0 "controle: outro endpoint em uso recusa (origin)" \
    --keys "$cer" --host gw.exemplo.net --device "$DEV" --expect origin "$ord/order-1.bin"
expect 0 "controle: a mesma ordem duas vezes, a segunda recusada (seq)" \
    "${base[@]}" --device "$DEV" --expect ok,seq "$ord/order-2.bin" "$ord/order-2.bin"
expect 1 "controle: o próprio conferidor reprova quando o esperado não acontece" \
    "${base[@]}" --device "$DEV" --expect signature "$ord/order-2.bin"

echo
if [ "$fails" -eq 0 ]; then echo "CONFERÊNCIA OK"; else echo "CONFERÊNCIA COM $fails FALHA(S)"; fi
exit "$fails"
