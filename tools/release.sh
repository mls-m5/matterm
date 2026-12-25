#!/bin/sh
# Sets the release version everywhere it is written: VERSION and android/AndroidManifest.xml
# (versionName, and versionCode = major*1000000 + minor*1000 + patch, which F-Droid reads there).
# Then commit, and tag vX.Y.Z: the tag builds the release (.github/workflows/release.yml).
#   tools/release.sh 0.2.0
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
version=${1:?usage: tools/release.sh MAJOR.MINOR.PATCH}
case "$version" in
    [0-9]*.[0-9]*.[0-9]*) ;;
    *) echo "not major.minor.patch: $version" >&2; exit 2 ;;
esac
code=$(echo "$version" | awk -F. '{ print $1 * 1000000 + $2 * 1000 + $3 }')
echo "$version" > "$root/VERSION"
sed -i "s/android:versionCode=\"[0-9]*\"/android:versionCode=\"$code\"/; s/android:versionName=\"[^\"]*\"/android:versionName=\"$version\"/" \
    "$root/android/AndroidManifest.xml"
echo "version $version (code $code); now: git commit -am \"Release $version\" && git tag v$version"
