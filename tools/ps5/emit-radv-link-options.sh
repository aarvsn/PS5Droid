#!/usr/bin/env bash
# PS5Droid - emit the official PS5_Vulkan RADV link options for CMake.
#
# v1.0.7 official Vulkan driver support: PS5 payload builds link the
# homebrew Vulkan driver built by https://github.com/mihawk-99/PS5_Vulkan
# through that project's OWN link recipe (tools/radv-link.sh), so the
# payload links the archive exactly the way upstream titles do. This
# helper sources the recipe and prints every link option, one per line,
# for CMakeLists.txt to pass to the payload link. It prints nothing and
# returns non-zero when an input is missing (the recipe itself returns 2).
#
# Upstream titles invoke the linker (prospero-lld) directly with the
# recipe arrays (see PS5_Vulkan's tools/build-radv-title.sh). PS5Droid
# links through CMake, i.e. through the clang++ driver, so every recipe
# token is emitted as -Wl,-wrapped arguments: the driver then hands the
# tokens to the linker verbatim, preserving the recipe's order. Flags the
# recipe pairs with a separate value (-T, -L, --version-script) travel
# inside a single comma-joined -Wl, flag,value argument. A token
# containing a comma cannot be transported that way and fails loudly
# instead of being corrupted.
#
# The recipe needs a clang it can query for its builtins library: plain
# "clang" or "clang-18" on PATH, or the PS5_CLANG environment variable
# (same variable the recipe itself reads).
#
# Usage: emit-radv-link-options.sh <PS5_Vulkan root> <SDK fork root> <archive>
#
# License: MIT (PS5Droid). No PS5_Vulkan code is imported; the recipe is
# executed from the user's own checkout.
set -euo pipefail

root=$1
sdk_root=$2
archive=$3

recipe="$root/tools/radv-link.sh"
[[ -f $recipe ]] || { echo "PS5Droid: PS5_Vulkan link recipe not found: $recipe" >&2; exit 2; }
[[ -f $archive ]] || { echo "PS5Droid: RADV archive not found: $archive" >&2; exit 2; }
[[ -f $sdk_root/target/lib/libps5platform.a ]] ||
    { echo "PS5Droid: PS5_PayloadSDK fork platform layer not found: $sdk_root/target/lib/libps5platform.a" >&2; exit 2; }
if ! command -v clang >/dev/null 2>&1 && ! command -v clang-18 >/dev/null 2>&1 &&
    [[ -z ${PS5_CLANG:-} ]]; then
    echo "PS5Droid: the recipe needs a clang (plain 'clang', 'clang-18' or the PS5_CLANG variable)" >&2
    exit 2
fi

# shellcheck source=/dev/null # sourced from the user's PS5_Vulkan checkout
source "$recipe"
radv_link_recipe "$root" "$sdk_root" "$archive"

# Flags the recipe emits with a separate value argument (see
# PS5_Vulkan's tools/radv-link.sh). CMake interprets a bare "-Wl,-L"
# followed by a path in target_link_options as a library path and
# normalizes it away, so flag and value must travel inside ONE
# comma-joined -Wl, argument that stays opaque to CMake; the linker then
# receives the flag and its value in order, exactly as when upstream
# titles pass the raw arrays to prospero-lld.
joined_value_flags="-T -L --version-script"

tokens=("${radv_linker_script[@]}" "${radv_link_inputs[@]}" "${radv_link_flags[@]}")
i=0
while ((i < ${#tokens[@]})); do
    opt=${tokens[i]}
    if [[ $opt == *,* ]]; then
        echo "PS5Droid: recipe token contains a comma and cannot be passed via -Wl,: $opt" >&2
        exit 3
    fi
    takes_value=0
    for flag in $joined_value_flags; do
        [[ $opt == "$flag" ]] && takes_value=1
    done
    if ((takes_value)) && ((i + 1 < ${#tokens[@]})); then
        value=${tokens[i + 1]}
        if [[ $value == *,* ]]; then
            echo "PS5Droid: recipe token contains a comma and cannot be passed via -Wl,: $value" >&2
            exit 3
        fi
        printf -- '-Wl,%s,%s\n' "$opt" "$value"
        ((i += 2))
    else
        printf -- '-Wl,%s\n' "$opt"
        ((i += 1))
    fi
done
