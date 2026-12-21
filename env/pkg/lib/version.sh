#!/data/data/com.agy/files/usr/bin/bash
# version.sh -- Debian version comparison wrappers.
# Requires PKG_LIB (dir of vercmp.awk).

deb_vercmp() {
    [ "$1" = "$2" ] && { printf '0\n'; return 0; }
    LC_ALL=C awk -v a="$1" -v b="$2" -f "$PKG_LIB/vercmp.awk"
}
deb_ge() { [ "$(deb_vercmp "$1" "$2")" != "-1" ]; }
deb_gt() { [ "$(deb_vercmp "$1" "$2")" = "1" ]; }
