#!/system/bin/sh
MODDIR=${0%/*}
MOD_VER=$(sed -n 's/^version=//p' "$MODDIR/module.prop" 2>/dev/null | head -n 1)
setprop debug.kpad.suite.wallpaper "${MOD_VER:-v2.1.0}"
