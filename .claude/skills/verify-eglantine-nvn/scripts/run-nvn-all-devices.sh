#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -u

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
runner="$root/.claude/skills/verify-eglantine-nvn/scripts/run-nvn-test.sh"
run_dir=""

if [[ "${1:-}" == "--run-dir" ]]; then
    if [[ $# -lt 3 ]]; then
        printf 'usage: %s [--run-dir DIR] <tag-expression> [Catch2 args...]\n' "$0" >&2
        exit 2
    fi
    run_dir=$2
    shift 2
fi

if [[ $# -lt 1 ]]; then
    printf 'usage: %s [--run-dir DIR] <tag-expression> [Catch2 args...]\n' "$0" >&2
    exit 2
fi

if [[ -z "$run_dir" ]]; then
    run_dir=$(mktemp -d "${TMPDIR:-/tmp}/eglantine-nvn-all-XXXXXX")
fi
mkdir -p "$run_dir"

if ! command -v vulkaninfo >/dev/null 2>&1; then
    printf 'run-nvn-all-devices: vulkaninfo is required to enumerate devices\n' >&2
    exit 2
fi

if ! summary=$(vulkaninfo --summary 2>&1); then
    printf 'run-nvn-all-devices: vulkaninfo --summary failed\n' >&2
    printf '%s\n' "$summary" | head -20 >&2
    exit 2
fi

mapfile -t devices < <(printf '%s\n' "$summary" |
    sed -n 's/^GPU\([0-9][0-9]*\):.*/\1/p' | sort -n -u)

if [[ ${#devices[@]} -eq 0 ]]; then
    printf 'run-nvn-all-devices: no Vulkan devices reported by vulkaninfo --summary\n' >&2
    exit 2
fi

summary_value() {
    local index=$1
    local key=$2
    printf '%s\n' "$summary" | awk -v gpu="GPU$index:" -v key="$key" '
        $0 == gpu { inside = 1; next }
        inside && /^GPU[0-9]+:/ { exit }
        inside {
            line = $0
            sub(/^[ \t]+/, "", line)
            if (index(line, key) == 1) {
                rest = substr(line, length(key) + 1)
                sub(/^[ \t]*=[ \t]*/, "", rest)
                sub(/[ \t]+$/, "", rest)
                print rest
                exit
            }
        }'
}

write_fallback_report() {
    local index=$1
    local report=$2
    local full="$run_dir/vulkaninfo.txt"
    if [[ ! -s "$full" ]]; then
        if ! vulkaninfo >"$full" 2>/dev/null; then
            return 1
        fi
    fi
    awk -v gpu="GPU$index:" '
        function hex2dec(h,    i, c, d, v) {
            sub(/^0[xX]/, "", h)
            v = 0
            for (i = 1; i <= length(h); i++) {
                c = tolower(substr(h, i, 1))
                d = index("0123456789abcdef", c) - 1
                if (d < 0) return 0
                v = v * 16 + d
            }
            return v
        }
        function esc(s,    out, i, c) {
            out = ""
            for (i = 1; i <= length(s); i++) {
                c = substr(s, i, 1)
                if (c == "\\") out = out "\\\\"
                else if (c == "\"") out = out "\\\""
                else out = out c
            }
            return out
        }
        function paren_number(line) {
            sub(/^.*\(/, "", line)
            sub(/\).*$/, "", line)
            if (line ~ /^[0-9]+$/) return line
            return "0"
        }
        $0 == gpu { inside = 1; next }
        inside && /^GPU[0-9]+:/ { exit }
        inside && /^\tapiVersion[ \t]*=/ { api = paren_number($0); next }
        inside && /^\tdriverVersion[ \t]*=/ { driver_version = paren_number($0); next }
        inside && /^\tvendorID[ \t]*=/ {
            value = $0
            sub(/^.*=[ \t]*/, "", value)
            vendor = hex2dec(value)
            next
        }
        inside && /^\tdeviceID[ \t]*=/ {
            value = $0
            sub(/^.*=[ \t]*/, "", value)
            device = hex2dec(value)
            next
        }
        inside && /^\tdeviceName[ \t]*=/ {
            name = $0
            sub(/^[ \t]*deviceName[ \t]*=[ \t]*/, "", name)
            sub(/[ \t\r]+$/, "", name)
            next
        }
        inside && /^[ \t]*driverName[ \t]*=/ {
            driver_name = $0
            sub(/^[ \t]*driverName[ \t]*=[ \t]*/, "", driver_name)
            sub(/[ \t\r]+$/, "", driver_name)
            next
        }
        inside && /^[ \t]*driverInfo[ \t]*=/ {
            driver_info = $0
            sub(/^[ \t]*driverInfo[ \t]*=[ \t]*/, "", driver_info)
            sub(/[ \t\r]+$/, "", driver_info)
            next
        }
        inside && /^Device Extensions: count = [0-9]+/ {
            expected = $0
            sub(/^.*= /, "", expected)
            expected += 0
            in_ext = expected > 0
            next
        }
        inside && in_ext && /^[ \t]+VK_[A-Za-z0-9_]+[ \t]*:/ {
            extension = $0
            sub(/^[ \t]+/, "", extension)
            sub(/[ \t]*:.*$/, "", extension)
            extensions[++count] = extension
            if (count >= expected) in_ext = 0
            next
        }
        END {
            printf "{\n"
            printf "  \"deviceName\": \"%s\",\n", esc(name)
            printf "  \"vendorID\": %d,\n", vendor + 0
            printf "  \"deviceID\": %d,\n", device + 0
            printf "  \"driverName\": \"%s\",\n", esc(driver_name)
            printf "  \"driverInfo\": \"%s\",\n", esc(driver_info)
            printf "  \"apiVersion\": %d,\n", api + 0
            printf "  \"driverVersion\": %d,\n", driver_version + 0
            printf "  \"enabledDeviceExtensions\": ["
            for (i = 1; i <= count; i++) {
                if (i > 1) printf ", "
                printf "\"%s\"", esc(extensions[i])
            }
            printf "]\n"
            printf "}\n"
        }' "$full" >"$report"
}

overall=0
declare -a summary_lines=()

for index in "${devices[@]}"; do
    device_dir="$run_dir/gpu$index"
    evidence="$device_dir/evidence"
    mkdir -p "$evidence"
    report="$evidence/device-report.json"
    label=$(summary_value "$index" deviceName)
    driver=$(summary_value "$index" driverName)
    driver_info=$(summary_value "$index" driverInfo)

    printf '=== GPU%s: %s (%s %s)\n' "$index" "${label:-unknown}" "${driver:-unknown}" "${driver_info:-unknown}"

    EDEN_TEST_VK_DEVICE="$index" EDEN_TEST_VK_REPORT="$report" \
        "$runner" --run-dir "$device_dir" "$@" >"$device_dir/run-output.txt" 2>&1
    status=$?

    report_source=fixture
    if [[ ! -s "$report" ]]; then
        if write_fallback_report "$index" "$report"; then
            report_source=vulkaninfo
        else
            report_source=missing
        fi
    fi

    test_summary=$(grep -aE '^test cases:|^All tests passed' "$evidence/test.log" 2>/dev/null | tail -1 || true)
    skipped=$(printf '%s\n' "$test_summary" |
        sed -n 's/.*| *\([0-9][0-9]*\) skipped.*/\1/p' | tail -1)
    if [[ -z "$skipped" ]]; then
        skipped=$(grep -ac 'SKIPPED' "$evidence/test.log" 2>/dev/null || true)
        skipped=${skipped:-0}
    fi

    printf '    summary: %s\n' "${test_summary:-no summary line}"
    printf '    status=%s skipped=%s report=%s (%s)\n' "$status" "$skipped" "$report" "$report_source"
    printf '    log=%s\n' "$evidence/test.log"

    summary_lines+=("GPU$index status=$status skipped=$skipped report=$report_source label=${label:-unknown}")
    if [[ "$status" -ne 0 ]]; then
        overall=1
    fi
done

printf 'Device summary:\n'
for line in "${summary_lines[@]}"; do
    printf '  %s\n' "$line"
done
printf 'run_dir=%s\n' "$run_dir"

exit "$overall"
