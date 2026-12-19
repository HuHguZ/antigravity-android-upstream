#!/data/data/com.agy/files/usr/bin/bash
# deb.sh -- read .deb (ar archive) + extract members. No `ar` dependency.
# Uses dd (block reads)/tar for ar, and xz/gzip/zstd/bzip2 by suffix.

# _ar_parse_hdr HDR -> sets _AR_NAME and _AR_SIZE (pure bash, no forks)
_ar_parse_hdr() {
    local hdr="$1"
    _AR_NAME="${hdr:0:16}"
    _AR_NAME="${_AR_NAME%"${_AR_NAME##*[![:space:]]}"}"
    _AR_NAME="${_AR_NAME%/}"
    _AR_SIZE="${hdr:48:10}"
    _AR_SIZE="${_AR_SIZE//[[:space:]]/}"
}

# _ar_cat FILE OFF SIZE -> raw member bytes on stdout
_ar_cat() {
    dd if="$1" bs=65536 skip="$2" count="$3" iflag=skip_bytes,count_bytes 2>/dev/null
}

# _ar_find FILE GLOB -> prints "name<TAB>data_off<TAB>size"
_ar_find() {
    local file="$1" pat="$2" off=8 hdr data
    while :; do
        hdr="$(dd if="$file" bs=60 skip="$off" count=1 iflag=skip_bytes 2>/dev/null)"
        [ "${#hdr}" -ge 58 ] || return 1
        _ar_parse_hdr "$hdr"
        [ -n "$_AR_NAME" ] && [ -n "$_AR_SIZE" ] || return 1
        data=$((off + 60))
        case "$_AR_NAME" in
            $pat) printf '%s\t%s\t%s\n' "$_AR_NAME" "$data" "$_AR_SIZE"; return 0 ;;
        esac
        off=$((data + _AR_SIZE + (_AR_SIZE % 2)))
    done
}

# ar_members FILE -> member names
ar_members() {
    local file="$1" off=8 hdr data
    while :; do
        hdr="$(dd if="$file" bs=60 skip="$off" count=1 iflag=skip_bytes 2>/dev/null)"
        [ "${#hdr}" -ge 58 ] || break
        _ar_parse_hdr "$hdr"
        [ -n "$_AR_NAME" ] && [ -n "$_AR_SIZE" ] || break
        printf '%s\n' "$_AR_NAME"
        data=$((off + 60))
        off=$((data + _AR_SIZE + (_AR_SIZE % 2)))
    done
}

# ar_member FILE NAME -> raw member bytes on stdout
ar_member() {
    local file="$1" want="$2" off=8 hdr data
    while :; do
        hdr="$(dd if="$file" bs=60 skip="$off" count=1 iflag=skip_bytes 2>/dev/null)"
        [ "${#hdr}" -ge 58 ] || return 1
        _ar_parse_hdr "$hdr"
        [ -n "$_AR_SIZE" ] || return 1
        data=$((off + 60))
        if [ "$_AR_NAME" = "$want" ]; then
            _ar_cat "$file" "$data" "$_AR_SIZE"
            return 0
        fi
        off=$((data + _AR_SIZE + (_AR_SIZE % 2)))
    done
}

deb_decode() { # NAME  (reads stdin)
    case "$1" in
        *.xz)  xz -dc ;;
        *.gz)  gzip -dc ;;
        *.zst) zstd -dc ;;
        *.bz2) bzip2 -dc ;;
        *)     cat ;;
    esac
}

deb_member_name() { # FILE control|data
    local meta m
    meta="$(_ar_find "$1" "$2.tar.*")" || return 1
    IFS=$'\t' read -r m _ <<< "$meta"
    printf '%s\n' "$m"
}

deb_field() { # FILE FIELD -> value (authoritative control)
    local f="$1" field="$2" meta m off size val
    meta="$(_ar_find "$f" 'control.tar.*')" || return 1
    IFS=$'\t' read -r m off size <<< "$meta"
    [ -n "$m" ] || return 1
    val="$(_ar_cat "$f" "$off" "$size" | deb_decode "$m" \
        | tar --no-anchored --occurrence=1 -xOf - control 2>/dev/null \
        | awk -v k="$field" 'index($0, k":") == 1 { sub(/^[^:]*: /, ""); print; exit }')"
    printf '%s\n' "$val"
}

# _deb_validate_and_list STRIP [OUT_FILE]
# Reads tar -t listing on stdin. Rejects absolute/traversal/non-prefix entries
# and, when OUT_FILE is given or omitted, writes sorted unique stripped paths.
_deb_validate_and_list() {
    local strip="$1" out="${2:-}" rc=0
    local awk_prog='
        {
            path = $0
            if (path == "" || substr(path, 1, 1) == "/" || index(path, "\\") > 0) {
                bad = 1; next
            }
            if (path == "./" || path == ".") next
            if (substr(path, 1, 2) != "./") { bad = 1; next }
            v = substr(path, 3)
            if (substr(v, length(v), 1) == "/") v = substr(v, 1, length(v) - 1)
            n = split(v, part, "/")
            if (part[1] != "data") { bad = 1; next }
            if (n >= 2 && part[2] != "data") { bad = 1; next }
            if (n >= 3 && part[3] !~ /^[A-Za-z0-9][A-Za-z0-9+._-]*$/) { bad = 1; next }
            if (n >= 4 && part[4] != "files") { bad = 1; next }
            if (n >= 5 && part[5] != "usr") { bad = 1; next }
            for (i = 1; i <= n; i++) if (part[i] == ".." || part[i] == ".") { bad = 1; next }
            if (want_list) {
                n2 = split(path, raw, "/")
                if (n2 > 0 && raw[n2] == "") n2--
                if (n2 <= s) next
                rel = ""
                for (i = s + 1; i <= n2; i++) rel = rel (i > s + 1 ? "/" : "") raw[i]
                if (rel != "") seen[rel] = 1
            }
        }
        END {
            if (bad) exit 1
            if (want_list) for (k in seen) print k
        }
    '
    if [ "$out" = "-" ]; then
        local tmp
        tmp="$(mktemp)" || return 1
        if ! LC_ALL=C awk -v s="$strip" -v want_list=1 "$awk_prog" > "$tmp"; then
            rm -f "$tmp"
            return 1
        fi
        LC_ALL=C sort "$tmp"
        rc=$?
        rm -f "$tmp"
        return "$rc"
    elif [ -n "$out" ]; then
        LC_ALL=C awk -v s="$strip" -v want_list=1 "$awk_prog" > "$out.raw" || { rm -f "$out.raw"; return 1; }
        LC_ALL=C sort "$out.raw" > "$out"
        rc=$?
        rm -f "$out.raw"
        return "$rc"
    else
        LC_ALL=C awk -v s="$strip" -v want_list=0 "$awk_prog"
    fi
}

deb_validate_data() { # FILE -- reject absolute/traversal/non-prefix entries
    local meta m off size tmp_list rc=0
    meta="$(_ar_find "$1" 'data.tar.*')" || return 1
    IFS=$'\t' read -r m off size <<< "$meta"
    [ -n "$m" ] || return 1
    tmp_list="$(mktemp)" || return 1
    if ! _ar_cat "$1" "$off" "$size" | deb_decode "$m" | tar -tf - > "$tmp_list" 2>/dev/null; then
        rm -f "$tmp_list"
        return 1
    fi
    _deb_validate_and_list "${PKG_DEB_STRIP:-6}" < "$tmp_list" || rc=1
    rm -f "$tmp_list"
    return "$rc"
}

# deb_extract_and_list FILE DEST [STRIP] [FILES_OUT]
# Single-decompression validate-then-extract. When FILES_OUT is set, also writes
# the sorted unique list of stripped relative paths to FILES_OUT.
deb_extract_and_list() {
    local file="$1" dest="$2" strip="${3:-${PKG_DEB_STRIP:-6}}" files_out="${4:-}"
    local meta m off size tmp_dir tmp_tar tmp_list rc=0
    meta="$(_ar_find "$file" 'data.tar.*')" || return 1
    IFS=$'\t' read -r m off size <<< "$meta"
    [ -n "$m" ] || return 1
    tmp_dir="${PKG_ROOT:-${TMPDIR:-/tmp}}/tmp"
    [ -d "$tmp_dir" ] || mkdir -p "$tmp_dir" 2>/dev/null || tmp_dir="${TMPDIR:-/tmp}"
    tmp_tar="$tmp_dir/data.$$.tar"
    tmp_list="$tmp_dir/data.$$.list"
    if ! _ar_cat "$file" "$off" "$size" | deb_decode "$m" > "$tmp_tar"; then
        rm -f "$tmp_tar"
        return 1
    fi
    if ! tar -tf "$tmp_tar" > "$tmp_list" 2>/dev/null; then
        rm -f "$tmp_tar" "$tmp_list"
        return 1
    fi
    if ! _deb_validate_and_list "$strip" "$files_out" < "$tmp_list"; then
        rm -f "$tmp_tar" "$tmp_list"
        [ -n "$files_out" ] && rm -f "$files_out"
        return 1
    fi
    rm -f "$tmp_list"
    tar -xf "$tmp_tar" --strip-components="$strip" -C "$dest" 2>/dev/null || rc=$?
    rm -f "$tmp_tar"
    return "$rc"
}

deb_extract_data() { # FILE DEST [STRIP]
    deb_extract_and_list "$1" "$2" "${3:-${PKG_DEB_STRIP:-6}}"
}

deb_files() { # FILE -> relative paths under the stripped data prefix
    local meta m off size strip="${PKG_DEB_STRIP:-6}" tmp_list rc=0
    meta="$(_ar_find "$1" 'data.tar.*')" || return 1
    IFS=$'\t' read -r m off size <<< "$meta"
    [ -n "$m" ] || return 1
    tmp_list="$(mktemp)" || return 1
    if ! _ar_cat "$1" "$off" "$size" | deb_decode "$m" | tar -tf - > "$tmp_list" 2>/dev/null; then
        rm -f "$tmp_list"
        return 1
    fi
    # Strip the leading N path components by position instead of matching a
    # hardcoded prefix string. The data prefix is the foreign (Termux) prefix
    # but has the same depth as ours, and the rewrite pass repoints every
    # occurrence of the foreign prefix -- including this file -- so matching a
    # literal here would break after installation.
    _deb_validate_and_list "$strip" "-" < "$tmp_list" || rc=1
    rm -f "$tmp_list"
    return "$rc"
}
