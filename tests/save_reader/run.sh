#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../android/app/src/main/java/com/dsrnative/app/SaveReader.java"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
javac -encoding UTF-8 -d "$tmp" "$src" "$here/SaveReaderTest.java"
java -cp "$tmp" com.dsrnative.app.SaveReaderTest
