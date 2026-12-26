#!/usr/bin/env bash
# Run one SDK analyzer invocation. Warnings are advisory; errors/crashes retain
# their exit status. Do not use -Werror or --analyzer-werror at the call sites.
set -euo pipefail
report=$(mktemp)
trap 'rm -f "$report"' EXIT
status=0
"$@" >"$report" 2>&1 || status=$?
cat "$report"
# Escape workflow command payloads, including literal percent signs in sources.
escape() {
    local value=$1
    value=${value//'%'/'%25'}
    value=${value//$'\r'/'%0D'}
    value=${value//$'\n'/'%0A'}
    printf '%s' "$value"
}
while IFS= read -r line; do
    if [[ $line =~ ^(.+):([0-9]+):([0-9]+):\ warning:\ (.*)$ ]]; then
        file=${BASH_REMATCH[1]}
        [[ $file = /* ]] || file="$PWD/$file"
        file=${file#"${GITHUB_WORKSPACE:-$PWD}/"}
        file=$(escape "$file")
        row=${BASH_REMATCH[2]}
        col=${BASH_REMATCH[3]}
        message=$(escape "${BASH_REMATCH[4]}")
        file=${file//','/'%2C'}
        file=${file//':'/'%3A'}
        printf '::warning file=%s,line=%s,col=%s::%s\n' "$file" "$row" "$col" "$message"
    fi
done <"$report"
if ((status != 0)); then
    printf '::error::Console analyzer failed (exit %s); see compiler diagnostics above.\n' "$status"
fi
exit "$status"
