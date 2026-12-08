#!/bin/sh
# Print the native Mesa Lavapipe manifest or fail before running Vulkan tests.
set -eu

icd_dir=/usr/share/vulkan/icd.d
arch=$(uname -m)
for manifest in "$icd_dir/lvp_icd.$arch.json" "$icd_dir/lvp_icd.json"; do
    if [ -f "$manifest" ] && [ -r "$manifest" ]; then
        printf '%s\n' "$manifest"
        exit 0
    fi
done

printf 'Lavapipe ICD manifest for %s is missing from %s\n' "$arch" "$icd_dir" >&2
exit 1
