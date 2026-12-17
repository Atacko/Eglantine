#!/usr/bin/env bash

set -uo pipefail

log=${1:-build.log}
if [[ ! -s $log ]]; then
    echo "No non-empty build log at $log; nothing to annotate."
    exit 0
fi

limit=${BUILD_ERROR_LIMIT:-25}

strip_ansi() {
    sed -E 's/\x1b\[[0-9;]*[A-Za-z]//g' "$log"
}

data_escape() {
    local value=$1
    value=${value//'%'/'%25'}
    value=${value//$'\r'/'%0D'}
    value=${value//$'\n'/'%0A'}
    printf '%s' "$value"
}

prop_escape() {
    local value
    value=$(data_escape "$1")
    value=${value//':'/'%3A'}
    value=${value//','/'%2C'}
    printf '%s' "$value"
}

declare -A seen=()
declare -a found=()
declare -a fallback=()
count=0

emit() {
    local file=$1 line=$2 col=$3 msg=$4
    local key="$file:$line:$col:$msg"
    [[ -n ${seen[$key]:-} ]] && return
    seen[$key]=1
    ((count >= limit)) && return
    ((count++))
    found+=("${file:+$file:$line}${col:+:$col}${file:+: }$msg")
    if [[ -n $file ]]; then
        if [[ -n $col ]]; then
            printf '::error file=%s,line=%s,col=%s::%s\n' \
                "$(prop_escape "$file")" "$line" "$col" "$(data_escape "$msg")"
        else
            printf '::error file=%s,line=%s::%s\n' \
                "$(prop_escape "$file")" "$line" "$(data_escape "$msg")"
        fi
    else
        printf '::error::%s\n' "$(data_escape "$msg")"
    fi
}

while IFS= read -r raw; do
    line=${raw%$'\r'}
    line=${line#"${line%%[![:space:]]*}"}
    [[ -z $line ]] && continue

    if [[ $line =~ ^(.+)\(([0-9]+)(,([0-9]+))?\):[[:space:]]*(fatal[[:space:]]+)?error[[:space:]]+([A-Za-z]+[0-9]+):[[:space:]]*(.*)$ ]]; then
        emit "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[4]}" \
            "error ${BASH_REMATCH[6]}: ${BASH_REMATCH[7]}"
    elif [[ $line =~ ^(.+):([0-9]+):([0-9]+):[[:space:]]*(fatal[[:space:]]+)?error:[[:space:]]*(.*)$ ]]; then
        emit "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}" \
            "error: ${BASH_REMATCH[5]}"
    elif [[ $line =~ ^(.+):([0-9]+):[[:space:]]*(fatal[[:space:]]+)?error:[[:space:]]*(.*)$ ]]; then
        emit "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "" "error: ${BASH_REMATCH[4]}"
    elif [[ $line =~ ^(.+)[[:space:]]:[[:space:]]*(fatal[[:space:]]+)?error[[:space:]]+([A-Za-z]+[0-9]+):[[:space:]]*(.*)$ ]]; then
        emit "${BASH_REMATCH[1]}" "" "" "error ${BASH_REMATCH[3]}: ${BASH_REMATCH[4]}"
    elif [[ $line =~ ^(FAILED:|ninja:[[:space:]]+build stopped|CMake Error|make(\[[0-9]+\])?:[[:space:]]+\*\*\*) ]]; then
        fallback+=("$line")
    fi
done < <(strip_ansi)

if ((count == 0)); then
    if ((${#fallback[@]})); then
        emit "" "" "" "${fallback[0]}"
    else
        tail_line=$(strip_ansi | awk 'NF { last = $0 } END { print last }')
        emit "" "" "" "Build failed; last log line: ${tail_line:0:500}"
    fi
fi

if [[ -n ${GITHUB_STEP_SUMMARY:-} ]]; then
    {
        echo "### Build errors"
        echo
        if ((${#found[@]})); then
            echo '```text'
            printf '%s\n' "${found[@]:0:40}"
            echo '```'
            echo
            echo "Showing the first ${#found[@]} error line(s); the full list is in the step log."
        else
            echo '```text'
            strip_ansi | tail -n 40
            echo '```'
        fi
    } >>"$GITHUB_STEP_SUMMARY"
fi
