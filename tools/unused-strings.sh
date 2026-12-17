#!/bin/sh -e

# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

ANDROID=src/android/app/src/main
STRINGS=$ANDROID/res/values/strings.xml

TMP_DIR=$(mktemp -d)

USED="$TMP_DIR"/used
UNUSED="$TMP_DIR"/unused
FILTERED="$TMP_DIR"/filtered
ALL_STRINGS="$TMP_DIR"/all

find $ANDROID -type f -iname '*.xml' -a -not -iname '*strings.xml' -o -iname '*.kt' | grep -v drawable >"$TMP_DIR"/files
grep -e "string name" $STRINGS | cut -d'"' -f2 >"$ALL_STRINGS"

set +e
while IFS= read -r file; do
    grep -o 'R\.string\.[a-zA-Z0-9_]\+' "$file" >> "$USED"
    grep -o '@string/[a-zA-Z0-9_]\+' "$file" >> "$USED"
done <"$TMP_DIR"/files
set -e

sed 's/R.string.//' "$USED" | sed 's/@string\///' \
    | sort -u | grep -v app_name_suffixed > "$FILTERED"



cat "$FILTERED" "$ALL_STRINGS" | sort | uniq -u > "$UNUSED"

while IFS= read -r string; do
	echo "$string"
    find $ANDROID/res -iname '*strings.xml' | while IFS= read -r file; do
        sed "/string name=\"$string\"/d" "$file" > "$file.new"
		mv "$file.new" "$file"
	done
done < "$UNUSED"
