#!/bin/bash
# Build the ESP-Hosted firmware for the Stamp-AddOn C6.
# usage: build.sh cp|host ESP_IDF_DIR ESP_HOSTED_MCU_DIR OUT_DIR
set -eu
[ $# -eq 4 ] || { sed -n 3p "$0" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
idf=$(cd "$2" && pwd)
ota=$(cd "$3" && pwd)/examples/ota/coprocessor_ota
mkdir -p "$4"
out=$(cd "$4" && pwd)
case $1 in
cp) project=$ota/cp target=esp32c6 ;;
host) project=$ota/mcu_host target=esp32p4 ;;
*) echo "cp or host?" >&2; exit 2 ;;
esac
set +u
. "$idf/export.sh" >/dev/null
set -u
cd "$project"
exec idf.py -B "$out/$1" -D SDKCONFIG="$out/$1.sdkconfig" -D IDF_TARGET="$target" \
	-D SDKCONFIG_DEFAULTS="$project/sdkconfig.defaults;$here/$1.cfg" build
