#!/bin/sh
# stand-in for the stereo software, following the CONFIG_DIR agreement
mkdir -p $CONFIG_DIR; [ -f $CONFIG_DIR/role ] || echo $ROLE_DEFAULT > $CONFIG_DIR/role
echo "app $(cat VERSION) $(cat $CONFIG_DIR/role) pass=${#AP_PASSWORD_DEFAULT} tries=$(cat /data/stereo/tries 2>/dev/null) from $(pwd)" >> /host/events
echo "$AP_NAME_DEFAULT" > /host/name
[ -f FAIL ] && exit 1
( sleep 4; echo eq=3 > $CONFIG_DIR/settings ) &
exit 0
