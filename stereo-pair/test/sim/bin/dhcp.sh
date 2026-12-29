#!/bin/sh
[ "$1" = bound ] || [ "$1" = renew ] || exit 0
busybox ifconfig $interface $ip netmask $subnet up
[ -n "$router" ] && busybox route add default gw $router 2>/dev/null; exit 0
