#!/usr/bin/env bash
# Locate the LLVM tools for the Clang/ThinLTO/PGO builds.
#
#   llvm_toolchain.sh clang             newest Clang found (path)
#   llvm_toolchain.sh profdata CLANG    llvm-profdata matching CLANG
#   llvm_toolchain.sh ld-path CLANG     lld matching CLANG, empty for Apple
#                                        clang, which links ThinLTO with ld64
#
# Clang candidates: `clang` and `clang-N` on PATH, Homebrew's llvm on macOS,
# and the Xcode toolchain. The highest major version wins. The other tools
# come from the same LLVM install as the chosen Clang, so a profile always
# matches the compiler that wrote it.
set -euo pipefail

major() {
    "$1" -dumpversion 2>/dev/null | cut -d. -f1
}

is_apple() {
    "$1" --version 2>/dev/null | head -n 1 | grep -q '^Apple'
}

resolve() {
    local path
    path=$(command -v "$1" 2>/dev/null) || return 1
    # realpath is not on older macOS; python3 is a build dependency anyway.
    if command -v realpath >/dev/null 2>&1; then
        realpath "$path"
    else
        python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$path"
    fi
}

find_clang() {
    local best="" best_major=-1 candidate m dir
    local -a candidates=()
    IFS=: read -r -a dirs <<< "${PATH:-}"
    for dir in "${dirs[@]}"; do
        [[ -d "$dir" ]] || continue
        for candidate in "$dir"/clang "$dir"/clang-[0-9]*; do
            [[ -x "$candidate" && "$(basename "$candidate")" =~ ^clang(-[0-9]+)?$ ]] &&
                candidates+=("$candidate")
        done
    done
    if [[ "$(uname -s)" == Darwin ]]; then
        if command -v brew >/dev/null 2>&1; then
            for formula in llvm $(brew list --formula 2>/dev/null | grep -E '^llvm@[0-9]+$' || true); do
                candidate="$(brew --prefix "$formula" 2>/dev/null)/bin/clang"
                [[ -x "$candidate" ]] && candidates+=("$candidate")
            done
        fi
        candidate=$(xcrun --find clang 2>/dev/null || true)
        [[ -n "$candidate" ]] && candidates+=("$candidate")
    fi
    # ${a[@]+...} keeps bash 3.2 (macOS) quiet about an empty array under set -u.
    for candidate in ${candidates[@]+"${candidates[@]}"}; do
        m=$(major "$candidate" || true)
        [[ "$m" =~ ^[0-9]+$ ]] || continue
        # Prefer LLVM's own Clang over Apple's at the same major version.
        if (( m > best_major )) || { (( m == best_major )) && is_apple "$best" && ! is_apple "$candidate"; }; then
            best=$candidate
            best_major=$m
        fi
    done
    [[ -n "$best" ]] || { echo "llvm_toolchain.sh: no clang found; install Clang or set FAST_CLANG" >&2; exit 1; }
    echo "$best"
}

# First of the names that exists next to CLANG, then the same names on PATH.
find_tool() {
    local clang=$1
    shift
    local dir name
    dir=$(dirname "$(resolve "$clang")")
    for name in "$@"; do
        [[ -x "$dir/$name" ]] && { echo "$dir/$name"; return 0; }
    done
    for name in "$@"; do
        command -v "$name" 2>/dev/null && return 0
    done
    return 1
}

case "${1:-}" in
clang)
    find_clang
    ;;
profdata)
    clang=${2:?usage: llvm_toolchain.sh profdata CLANG}
    m=$(major "$clang")
    if is_apple "$clang"; then
        xcrun --find llvm-profdata && exit 0
    fi
    find_tool "$clang" llvm-profdata "llvm-profdata-$m" ||
        { echo "llvm_toolchain.sh: no llvm-profdata for $clang (LLVM $m)" >&2; exit 1; }
    ;;
ld-path)
    clang=${2:?usage: llvm_toolchain.sh ld-path CLANG}
    is_apple "$clang" && exit 0
    m=$(major "$clang")
    if [[ "$(uname -s)" == Darwin ]]; then
        find_tool "$clang" ld64.lld && exit 0
        if command -v brew >/dev/null 2>&1; then
            for formula in "lld@$m" lld; do
                candidate="$(brew --prefix "$formula" 2>/dev/null)/bin/ld64.lld"
                [[ -x "$candidate" ]] && { echo "$candidate"; exit 0; }
            done
        fi
        echo "llvm_toolchain.sh: no ld64.lld for $clang (LLVM $m); brew install lld" >&2
        exit 1
    fi
    find_tool "$clang" ld.lld "ld.lld-$m" ||
        { echo "llvm_toolchain.sh: no ld.lld for $clang (LLVM $m)" >&2; exit 1; }
    ;;
*)
    echo "usage: llvm_toolchain.sh clang | profdata CLANG | ld-path CLANG" >&2
    exit 2
    ;;
esac
