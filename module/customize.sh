#!/system/bin/sh
if [ "$ARCH" != "arm64" ]; then
  abort "kpad_wallpaper_crop requires arm64."
fi
chmod 0755 "$MODPATH/post-fs-data.sh" 2>/dev/null

ui_print "- HyperQuartz iPadOS Suite check:"
for mod in kpad_ios_fonts kpad_ipados_grid kpad_ios_statusbar kpad_ios_glass kpad_wallpaper_crop; do
    if [ -f "/data/adb/modules/$mod/module.prop" ] && [ ! -f "/data/adb/modules/$mod/disable" ]; then
        ver=$(sed -n 's/^version=//p' "/data/adb/modules/$mod/module.prop" | head -n 1)
        ui_print "  [OK] $mod ($ver)"
    fi
done
