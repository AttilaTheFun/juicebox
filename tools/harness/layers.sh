# layers.sh (sourced): macOS' files are up to three layers of an overlay, the uppermost first:
#   $DPREFIX    what this container's boots write
#   $PREPARED   macOS as its first start left it, read-only; empty where the prefix itself was made by that start
#   $ROOT       Apple's files, read-only
# Nothing writes into the lower two: other containers may use the same ones. A file that is to be there before macOS boots
# goes into the prefix, whose folders then hide the ones below with their owners and modes, and so are made like them.
PREPARED=${PREPARED-}

# prefix_folder <path under the root>: that folder in the prefix
prefix_folder() {
	local at= part below
	mkdir -p "$DPREFIX"
	while IFS= read -r part; do
		at=$at/$part
		[ -d "$DPREFIX$at" ] && continue
		mkdir "$DPREFIX$at" || return 1
		for below in ${PREPARED:+"$PREPARED"} "$ROOT"; do
			[ -d "$below$at" ] || continue
			chown --reference="$below$at" "$DPREFIX$at" && chmod --reference="$below$at" "$DPREFIX$at"
			break
		done
	done < <(tr / '\n' <<< "$1")
}

# prefix_file <path under the root>...: the prepared layer's files copied into the prefix, to be changed there. Not one that
# the prefix has, or has a mark for that it was deleted (a character device).
prefix_file() {
	local f
	[ -n "$PREPARED" ] || return 0
	for f; do
		[ -f "$PREPARED/$f" ] && [ ! -e "$DPREFIX/$f" ] && [ ! -L "$DPREFIX/$f" ] || continue
		prefix_folder "$(dirname "$f")" && cp --preserve=all "$PREPARED/$f" "$DPREFIX/$f" || return 1
	done
}

# layers_fit <file>: are the disks the ones this juicebox was made for? The file has a line for each, "<folder> <version>",
# and the disk its version in <folder>/version.
layers_fit() {
	local folder wanted has
	while read -r folder wanted; do
		[ -n "$folder" ] || continue
		has=$(cat "$folder/version" 2>/dev/null)
		[ "$has" = "$wanted" ] || { echo "this image needs $folder in version $wanted, and the container has ${has:-none}" >&2; return 1; }
	done < "$1"
}
