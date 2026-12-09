#!/system/bin/sh
if [ "$ARCH" != "arm64" ]; then
  abort "kpad_wallpaper_crop requires arm64."
fi
