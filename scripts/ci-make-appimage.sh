#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Makes the Linux AppImage: one file that holds kvmux, Qt, FFmpeg, FreeRDP and every other
# library that a Linux system cannot be counted on to have.
#
#   ci-make-appimage.sh STAGE QT_DIR OUT.AppImage
#
# STAGE is kvmux as it installs (cmake --install, with bin, lib and share), QT_DIR the Qt kit.
#
# Left to the system, as is usual for AppImages: the C library, the graphics drivers and the
# other libraries of the AppImage project's exclude list, and beside those GLib (a second copy
# would not find the system's own add-ons) and D-Bus (it speaks to the system's own services,
# and an old copy of what it rests on keeps the system's keyring library from loading).
# OpenSSL is inside: systems differ in which they have. VA-API's library is inside too, but
# used only where the system has none: the system's video drivers need the system's own.
# The result runs on systems as new as the one it was built on, or newer.
#
# The AppImage is for the processor it is made on, x86_64 or aarch64. In it, "cli" as the first
# argument runs kvmux-cli with the rest:
#   kvmux-x86_64.AppImage cli devices
set -euo pipefail
stage=$(realpath "${1:?usage: ci-make-appimage.sh STAGE QT_DIR OUT.AppImage}")
qt=$(realpath "${2:?}")
out=$(realpath -m "${3:?}")
source=$(cd "$(dirname "$0")/.." && pwd)

# The tool that packs the folder, the small program put in front of it, and the list of
# libraries to leave to the system: each a fixed version, checked by its hash.
# Both are for the processor this runs on: the AppImage is for that processor too.
arch=$(uname -m)
case "$arch" in
x86_64)
	tool_sha256=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
	runtime_sha256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
	;;
aarch64)
	tool_sha256=f0837e7448a0c1e4e650a93bb3e85802546e60654ef287576f46c71c126a9158
	runtime_sha256=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444
	;;
*)
	echo "ci-make-appimage.sh: no rules for $arch"; exit 1
	;;
esac
tool_url=https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-$arch.AppImage
runtime_url=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-$arch
exclude_url=https://raw.githubusercontent.com/AppImageCommunity/pkg2appimage/15a64c20dc23a0154622ba25829364323903b6b5/excludelist
exclude_sha256=50db0f894f34b169c47a5cbc0c17dbab61e9edebca5bc8269a1e6ac1bf4bdad9

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
fetch() { # fetch URL SHA256 FILE
	curl -fsSL "$1" -o "$3"
	echo "$2  $3" | sha256sum -c - > /dev/null
}
fetch $tool_url $tool_sha256 "$work/appimagetool"
fetch $runtime_url $runtime_sha256 "$work/runtime"
fetch $exclude_url $exclude_sha256 "$work/excludelist"
chmod +x "$work/appimagetool"
{
	sed -e 's/[[:space:]]*#.*//' -e '/^$/d' "$work/excludelist"
	printf '%s\n' libglib-2.0.so.0 libgobject-2.0.so.0 libgio-2.0.so.0 libgmodule-2.0.so.0 \
		libgthread-2.0.so.0 libdbus-1.so.3
} > "$work/system-libraries"

app=$work/kvmux.AppDir
mkdir -p "$app/usr/plugins"
cp -a "$stage/bin" "$stage/lib" "$stage/share" "$app/usr/"
cp "$source/LICENSE" "$source/NOTICE" "$app/usr/share/"

# Qt's plugins: the window systems, TLS, picture formats, and what makes file dialogs and
# input methods the desktop's own. Not the ones for screens without a desktop, and not the
# GTK theme, which would bring all of GTK along.
for group in platforms xcbglintegrations wayland-decoration-client wayland-graphics-integration-client \
	wayland-shell-integration tls imageformats iconengines platformthemes platforminputcontexts; do
	if [ -d "$qt/plugins/$group" ]; then cp -a "$qt/plugins/$group" "$app/usr/plugins/"; fi
done
rm -f "$app"/usr/plugins/platforms/libq{eglfs,linuxfb,minimalegl,vnc,vkkhrdisplay}.so \
	"$app"/usr/plugins/platformthemes/libqgtk3.so "$app"/usr/plugins/*/*.debug
printf '[Paths]\nPrefix = ..\n' > "$app/usr/bin/qt.conf"

# Every library that the programs, the plugins and the libraries themselves name, until nothing
# new turns up. Only what a file names itself counts: what a library of the system needs in
# turn is the system's too.
while :; do
	added=0
	while IFS= read -r file; do
		named=$(readelf -d "$file" 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
		[ -n "$named" ] || continue
		while read -r name _ path _; do
			grep -qxF "$name" <<< "$named" || continue
			case "$path" in
			/*) ;;
			not) echo "ci-make-appimage.sh: $file needs $name, which is nowhere"; exit 1 ;;
			*) continue ;;
			esac
			if [ -e "$app/usr/lib/$name" ] || grep -qxF "$name" "$work/system-libraries"; then continue; fi
			cp -L "$path" "$app/usr/lib/$name"
			printf '%s %s\n' "$name" "$path" >> "$work/copied"
			added=1
		done < <(LD_LIBRARY_PATH="$app/usr/lib:$qt/lib" ldd "$file" 2> /dev/null | grep '=>')
	done < <(find "$app/usr" -type f \( -name '*.so' -o -name '*.so.*' -o -path '*/usr/bin/kvmux*' \))
	[ $added = 1 ] || break
done
# A library that came from the system brings its package's copyright file along
# (licenses/README.md). One from Qt's kit or from the libraries built for kvmux has its text
# in the licence folder already, which scripts/check-licenses.py makes sure of at the end.
licenses=$app/usr/share/licenses/kvmux
mkdir -p "$licenses/system"
: > "$licenses/system/INDEX"
touch "$work/copied"
while read -r name path; do
	real=$(realpath "$path")
	case "$real" in
	"$qt"/* | "$HOME"/*) continue ;;
	esac
	package=$(dpkg -S "$real" 2> /dev/null | head -n 1 | cut -d: -f1) || true
	if [ -z "$package" ]; then # a system where /lib is /usr/lib knows the file under one of the two
		package=$(dpkg -S "${real#/usr}" 2> /dev/null | head -n 1 | cut -d: -f1) || true
	fi
	if [ -z "$package" ] || [ ! -e "/usr/share/doc/$package/copyright" ]; then
		echo "ci-make-appimage.sh: no copyright file for $name ($real)"; exit 1
	fi
	cp -L "/usr/share/doc/$package/copyright" "$licenses/system/$package.txt"
	printf '%s %s\n' "$name" "$package" >> "$licenses/system/INDEX"
done < "$work/copied"

# The copied libraries find each other beside themselves.
if command -v patchelf > /dev/null; then
	find "$app/usr/lib" -maxdepth 1 -type f -name '*.so*' -exec patchelf --set-rpath '$ORIGIN' {} \;
fi

# VA-API's library loads the system's video drivers, and a driver wants a library at least as
# new as itself. So the copy here is a fallback, for a system without one.
mkdir "$app/usr/lib/fallback"
mv "$app"/usr/lib/libva.so.2 "$app"/usr/lib/libva-drm.so.2 "$app/usr/lib/fallback/"

cat > "$app/AppRun" <<'RUN'
#!/bin/sh
here=$(dirname "$(readlink -f "$0")")
if ! PATH="$PATH:/sbin:/usr/sbin" ldconfig -p 2> /dev/null | grep -q 'libva\.so\.2'; then
	export LD_LIBRARY_PATH="$here/usr/lib/fallback${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
if [ "${1:-}" = cli ]; then
	shift
	exec "$here/usr/bin/kvmux-cli" "$@"
fi
exec "$here/usr/bin/kvmux" "$@"
RUN
chmod +x "$app/AppRun"
cp "$app/usr/share/applications/io.kvmux.kvmux.desktop" "$app/"
cp "$app/usr/share/icons/hicolor/256x256/apps/kvmux.png" "$app/kvmux.png"
ln -s kvmux.png "$app/.DirIcon"

python3 "$source/scripts/check-licenses.py" "$app" "$licenses"

mkdir -p "$(dirname "$out")"
ARCH=$arch "$work/appimagetool" --appimage-extract-and-run --no-appstream --runtime-file "$work/runtime" "$app" "$out"
ls -l "$out"
du -sh "$app/usr/lib" "$app/usr/plugins"
