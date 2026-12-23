#!/usr/bin/env bash
# CI of the fuzzer (F1 T0.8): builds fuzz/fuzz_rx.c (libFuzzer, ASan and UBSan; F0 T1.6) and runs it for a fixed time
# from the seeds of the conformance vectors. Fails on any finding (crash, sanitizer report, leak, timeout, OOM), and
# also when the run did nothing: no seed loaded, or too few executions.
#
#   CC=clang-18 [FUZZ_CORPUS=<dir>] tools/ci_fuzz.sh [seconds, default 300] [work dir, default build/fuzz]
#
# FUZZ_CORPUS: a corpus kept between runs (the nightly job restores and saves it with actions/cache); the run starts
# from it plus the seeds and adds what it finds to it. Without it, the corpus starts empty in <work dir>/corpus.
# A finding is left in <work dir>/artifacts/ (the input that reproduces it: ./fuzz_rx <file>).
set -euo pipefail

secs=${1:-300}
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mkdir -p "${2:-$root/build/fuzz}" && cd "${2:-$root/build/fuzz}" && pwd)
cc=${CC:-clang}
# the reports name functions and lines when the symbolizer of the same LLVM is there (package llvm-18 for clang-18)
if [ -z "${ASAN_SYMBOLIZER_PATH:-}" ]; then
    sym="$(dirname "$(readlink -f "$(command -v "$cc")")")/llvm-symbolizer"
    if [ -x "$sym" ]; then
        export ASAN_SYMBOLIZER_PATH="$sym"
    fi
fi

cmake -S "$root" -B "$work/build" -DCMAKE_C_COMPILER="$cc" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DDEVUI_BUILD_FUZZ=ON -DDEVUI_BUILD_TESTS=OFF -DDEVUI_BUILD_POSIX=OFF
cmake --build "$work/build" --parallel --target fuzz_rx # fuzz_direct is C++ and runs by hand: it would ask for clang++ too

rm -rf "$work/seeds" "$work/artifacts"
if [ -n "${FUZZ_CORPUS:-}" ]; then
    corpus=$(mkdir -p "$FUZZ_CORPUS" && cd "$FUZZ_CORPUS" && pwd)
else
    corpus="$work/corpus"
    rm -rf "$corpus"
    mkdir -p "$corpus"
fi
mkdir -p "$work/artifacts"
python3 "$root/tools/vec_to_corpus.py" "$root/tests/vectors/devui-1.vec" "$work/seeds"
nseeds=$(find "$work/seeds" -type f | wc -l)
if [ "$nseeds" -eq 0 ]; then
    echo "nenhuma semente: os vetores não viraram corpus"
    exit 1
fi
ncorpus=$(find "$corpus" -type f | wc -l)
echo "corpus de partida: $ncorpus entradas em $corpus, mais $nseeds sementes"

# The first directory takes what the fuzzer finds; the seeds are only read.
set +e
"$work/build/fuzz_rx" "$corpus" "$work/seeds" -max_total_time="$secs" -timeout=10 -rss_limit_mb=2560 \
    -print_final_stats=1 -artifact_prefix="$work/artifacts/" 2>&1 | tee "$work/fuzz.log"
rc=${PIPESTATUS[0]}
set -e

execs=$(sed -n 's/^stat::number_of_executed_units: *//p' "$work/fuzz.log" | tail -1)
found=$(find "$work/artifacts" -type f | wc -l)
# A kept corpus goes back with only the entries that add coverage (-merge=1): its directory grows faster than the corpus
# libFuzzer holds (a resumed run went from 1095 to 1715 files in 2 min, holding 891), and would grow every night. If
# the merge fails, the corpus stays whole.
if [ -n "${FUZZ_CORPUS:-}" ]; then
    rm -rf "$work/merged"
    mkdir -p "$work/merged"
    if "$work/build/fuzz_rx" -merge=1 "$work/merged" "$corpus" -timeout=10 -rss_limit_mb=2560 >"$work/merge.log" 2>&1 &&
        [ "$(find "$work/merged" -type f | wc -l)" -gt 0 ]; then
        echo "corpus minimizado: $(find "$corpus" -type f | wc -l) -> $(find "$work/merged" -type f | wc -l) entradas"
        rm -rf "$corpus"
        mv "$work/merged" "$corpus"
    else
        echo "a minimização do corpus falhou (veja $work/merge.log); o corpus fica inteiro"
    fi
fi
echo "fuzz_rx: saída $rc, ${execs:-0} execuções em ${secs} s, ${nseeds} sementes, ${ncorpus} entradas de partida," \
    "$(find "$corpus" -type f | wc -l) no fim, ${found} achados"
if [ "$rc" -ne 0 ] || [ "$found" -ne 0 ]; then
    echo "o fuzzer achou um problema; a entrada que o reproduz está em $work/artifacts/"
    exit 1
fi
# a run that executed almost nothing proves nothing (the F0 hour did ~24,000 per second)
if [ "${execs:-0}" -lt $((secs * 100)) ]; then
    echo "execuções de menos para ${secs} s: o fuzzer não trabalhou"
    exit 1
fi
