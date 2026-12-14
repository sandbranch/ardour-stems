#!/bin/sh
# Install ardour-stems from this unpacked release, for the current user.
#
#   ./install.sh              install to ~/.local and add the Ardour script
#   ./install.sh --uninstall  remove what install.sh put there
#
# PREFIX (default ~/.local) and ARDOUR_SCRIPTS (default: Ardour 9's script
# folder) can be set in the environment. Nothing is installed system-wide and
# sudo is never needed. The Ardour script looks for the program in ~/.local,
# /usr/local and /usr, so another PREFIX needs a matching change there.

set -eu

here=$(cd "$(dirname "$0")" && pwd)
prefix=${PREFIX:-$HOME/.local}

case $(uname -s) in
	Darwin) scripts_default="$HOME/Library/Preferences/Ardour9/scripts" ;;
	*)      scripts_default="${XDG_CONFIG_HOME:-$HOME/.config}/ardour9/scripts" ;;
esac
scripts=${ARDOUR_SCRIPTS:-$scripts_default}

if [ "${1:-}" = "--uninstall" ]; then
	rm -f "$prefix/bin/ardour-stems" "$scripts/ardour_stems.lua"
	rm -rf "$prefix/lib/ardour-stems" "$prefix/share/doc/ardour-stems"
	# Keep downloaded weights unless asked: they are 84 MB to fetch again.
	for f in "$prefix"/share/ardour-stems/*; do
		case $f in *.safetensors) ;; *) rm -f "$f" ;; esac
	done
	rmdir "$prefix/share/ardour-stems" 2>/dev/null || true
	echo "Removed ardour-stems from $prefix and $scripts."
	if ls "$prefix"/share/ardour-stems/*.safetensors >/dev/null 2>&1; then
		echo "The downloaded model weights are still in $prefix/share/ardour-stems;"
		echo "delete that folder too if you do not want them."
	fi
	echo "In Ardour, remove Separate Stems in Edit > Lua Scripts > Script Manager."
	exit 0
fi

mkdir -p "$prefix/bin" "$prefix/lib/ardour-stems" "$prefix/share/ardour-stems" \
         "$prefix/share/doc/ardour-stems" "$scripts"
cp "$here/bin/ardour-stems" "$prefix/bin/"
cp -P "$here"/lib/ardour-stems/* "$prefix/lib/ardour-stems/"
cp "$here"/share/ardour-stems/* "$prefix/share/ardour-stems/"
cp -R "$here"/share/doc/ardour-stems/. "$prefix/share/doc/ardour-stems/"
cp "$here/share/ardour-stems/ardour_stems.lua" "$scripts/"

if [ "$(uname -s)" = Darwin ]; then
	# A download from a browser is quarantined, and macOS would refuse to run it.
	xattr -dr com.apple.quarantine "$prefix/bin/ardour-stems" "$prefix/lib/ardour-stems" 2>/dev/null || true
fi

# The program uses the system's libsndfile and libsamplerate, as Ardour does.
if ! "$prefix/bin/ardour-stems" --help >/dev/null 2>&1; then
	echo "Installed, but ardour-stems does not start. It needs libsndfile and libsamplerate:"
	case $(uname -s) in
		Darwin) echo "  brew install libsndfile libsamplerate" ;;
		*)      echo "  Debian/Ubuntu: sudo apt install libsndfile1 libsamplerate0"
		        echo "  Fedora:        sudo dnf install libsndfile libsamplerate"
		        echo "  Arch:          sudo pacman -S libsndfile libsamplerate" ;;
	esac
	"$prefix/bin/ardour-stems" --help 2>&1 | head -3 || true
	exit 1
fi

cat <<EOF
Installed ardour-stems to $prefix and the Ardour script to $scripts.

Next, in Ardour:
  1. Edit > Lua Scripts > Script Manager
  2. Select an empty slot under Action Scripts, press Add/Set, choose Separate Stems.
  3. Select audio regions and run Edit > Lua Scripts > Separate Stems.

Updating from an earlier version? Remove Separate Stems in the Script Manager
and add it again: Ardour keeps its own compiled copy of the script.
EOF
