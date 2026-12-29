#!/bin/sh
# shairport-sync calls this with the AirPlay volume whenever it changes
case "$0" in */*) cd "${0%/*}" || exit 1 ;; esac
exec ./stereod volume "$1" id=stereo
