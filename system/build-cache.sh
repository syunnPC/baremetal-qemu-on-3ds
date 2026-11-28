# SPDX-License-Identifier: GPL-2.0-or-later

cache_lock()
{
    # Use the directory inode so no lock file can redirect the open.
    exec 9<"$out"
    flock -x 9
}

cache_resolve_inputs()
{
    archive_absolute=$(realpath -ms -- "$archive")
    sysroot_absolute=$(realpath -ms -- "$sysroot")
    newlib_absolute=$(realpath -ms -- "$newlib")
    archive_real=$(realpath -m -- "$archive")
    sysroot_real=$(realpath -m -- "$sysroot")
    newlib_real=$(realpath -m -- "$newlib")
}

cache_check_dir()
{
    if [ -L "$1" ] || { [ -e "$1" ] && [ ! -d "$1" ]; }; then
        printf 'Expected a build directory at %s\n' "$1" >&2
        exit 1
    fi
}

cache_managed()
{
    [ ! -L "$1" ] && [ -d "$1" ] &&
        [ ! -L "$1/.ctrboot-managed" ] && [ -f "$1/.ctrboot-managed" ]
}

cache_mark()
{
    touch "$1/.ctrboot-managed"
}

cache_mkdir()
{
    cache_check_dir "$1"
    if [ ! -d "$1" ]; then
        mkdir -- "$1"
        cache_mark "$1"
    fi
}

cache_protected()
{
    for cache_input in "$archive_absolute" "$archive_real" \
        "$sysroot_absolute" "$sysroot_real" "$newlib_absolute" "$newlib_real"; do
        case "$cache_input" in
            "$1"|"$1/"*) return 0 ;;
        esac
    done
    return 1
}

cache_remove()
{
    cache_managed "$1" && ! cache_protected "$1" &&
        rm -rf --one-file-system -- "$1"
}

cache_prune()
{
    for cache_dir in "$cache_dir_root/$qemu_name-"* "$cache_dir_root/$target-"*; do
        cache_id=${cache_dir##*-}
        case "$cache_id" in
            *[!0-9a-f]*) continue ;;
        esac
        [ "${#cache_id}" -eq 16 ] && [ "$cache_id" != "$port_id" ] || continue
        cache_managed "$cache_dir" || continue

        cache_src="$cache_dir_root/$qemu_name-$cache_id"
        cache_obj="$cache_dir_root/$target-$cache_id"
        [ "$cache_dir" = "$cache_src" ] || [ "$cache_dir" = "$cache_obj" ] ||
            continue
        if [ "$1" = incomplete ] && [ ! -L "$cache_obj" ] &&
            [ ! -L "$cache_obj/.ctrboot-built" ] &&
            [ -f "$cache_obj/.ctrboot-built" ]; then
            continue
        fi
        # Preserve both halves if a manual tree or a build input uses either.
        if { [ -e "$cache_src" ] || [ -L "$cache_src" ]; } &&
            ! cache_managed "$cache_src"; then
            continue
        fi
        if { [ -e "$cache_obj" ] || [ -L "$cache_obj" ]; } &&
            ! cache_managed "$cache_obj"; then
            continue
        fi
        if cache_protected "$cache_src" || cache_protected "$cache_obj"; then
            continue
        fi

        cache_remove "$cache_dir"
    done
}
