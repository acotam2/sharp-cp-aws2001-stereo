#!/bin/bash
# build.sh [SOFTWARE_DIR]: makes the five stick packages in dist/ from the stereo software in that folder.
# TOOLS: folder with other builds of savetree and puttree, for the tests
# LICENSES: the notices for the programs in the packages; every package gets a copy
set -euo pipefail
cd "$(dirname "$0")"
SW=$(realpath "${1:-../stereo-pair/speaker}")
LICENSES=${LICENSES:-../THIRD-PARTY-LICENSES.txt}
[ -r "$LICENSES" ] || { echo "$LICENSES is missing: the packages can't be given away without it"; exit 1; }
[ -n "${TOOLS:-}" ] || { [ -s tools/savetree ] && [ -s tools/puttree ]; } || bash tools/build.sh
W=$(mktemp -d)
python3 -I src/tones.py "$W"
mkdir -p "$W/t/app" "$W/t/sys" dist
cp -rL "$SW/." "$W/t/app/"
chmod -R u=rwX,go=rX "$W/t/app"; chmod 755 "$W/t/app/"*.sh
for b in stereod shairport-sync speakerd; do [ ! -f "$W/t/app/$b" ] || chmod 755 "$W/t/app/$b"; done
cp src/lib.sh src/boot.sh src/S95stereo "$W/ok.wav" "$W/fail.wav" "$W/t/sys/"
chmod 644 "$W/t/sys/"* # the installer sets the permissions, so git or a copy can't change the package
for f in "$W/t/app/"*.sh src/*.sh src/S95stereo src/usbfactorymode; do
  ! grep -q $'\r' "$f" || { echo "$f has Windows line endings"; exit 1; }
  sh -n "$f"
done
( cd "$W/t" && find . -type f ! -name files.sha512 | sort | xargs sha512sum > "$W/sums" ); mv "$W/sums" "$W/t/files.sha512"
tar --sort=name --mtime='2026-01-01 UTC' --owner=0 --group=0 --numeric-owner --format=ustar -cf "$W/app.tar" -C "$W/t" .
SUM=$(sha512sum < "$W/app.tar" | cut -d' ' -f1)
for m in portable install uninstall backup restore; do
  S=$W/$m; mkdir -p "$S/stereo"
  cp src/usbfactorymode "$S/"
  cp src/stick.sh src/lib.sh "$W/ok.wav" "$W/fail.wav" "$S/stereo/"
  echo $m > "$S/stereo/mode.txt"
  cat "$LICENSES" > "$S/stereo/licenses.txt"
  if [ $m = backup ]; then
    cp src/backup.sh src/backup-readme.txt "$S/stereo/"; cp "${TOOLS:-tools}/savetree" "$S/stereo/"
  elif [ $m = restore ]; then
    cp src/backup.sh src/restore.sh "${TOOLS:-tools}/puttree" "$S/stereo/"; cp src/stereo-restore.txt "$S/"
  elif [ $m != uninstall ]; then
    cp src/stereo-settings.txt "$S/"; cp "$W/app.tar" "$S/stereo/"; echo "$SUM" > "$S/stereo/app.sha512"
  fi
  python3 -I src/zip.py "$S" "dist/stereo-$m.zip"
done
echo "built v-${SUM:0:12} from $SW"; ls -l dist
