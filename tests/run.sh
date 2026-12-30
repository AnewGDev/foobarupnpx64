#!/bin/bash
# Starts a throwaway MPD with a few tagged FLAC files, then runs the given test binary against it.
# Needs mpd and flac.
set -euo pipefail
export LC_ALL=C.UTF-8 TEST_MPD_PORT="${TEST_MPD_PORT:-6611}"
binary=$(realpath "$1")
work=$(mktemp -d)
trap 'mpd --kill "$work/mpd.conf" 2>/dev/null || true; rm -rf "$work"' EXIT

mkdir -p "$work/music/Été & Co/Album" "$work/music/Doublons" "$work/playlists"
encode() { # file title album track
    head -c 352800 /dev/zero | flac -s --force-raw-format --endian=little --sign=signed --channels=2 --bps=16 \
        --sample-rate=44100 -T 'ARTIST=Artiste "É"' -T "TITLE=$2" -T "ALBUM=$3" -T "TRACKNUMBER=$4" -o "$work/music/$1" -
}
for i in 1 2 3; do encode "Été & Co/Album/0$i - Piste $i's.flac" "Piste $i" "L'album" "0$i"; done
encode "Doublons/a.flac" "Même titre" "Doublons" 1
encode "Doublons/b.flac" "Même titre" "Doublons" 2

cat > "$work/mpd.conf" <<EOF
music_directory "$work/music"
playlist_directory "$work/playlists"
db_file "$work/db"
log_file "$work/log"
pid_file "$work/pid"
bind_to_address "127.0.0.1"
port "$TEST_MPD_PORT"
password "secret@read,add,control,admin"
default_permissions "read"
audio_output {
    type "null"
    name "null"
}
EOF
mpd "$work/mpd.conf" 2>/dev/null

ask() { exec 3<> "/dev/tcp/127.0.0.1/$TEST_MPD_PORT"; printf 'password secret\n%s\nclose\n' "$1" >&3; cat <&3; exec 3>&-; }
ask update > /dev/null
for _ in $(seq 50); do
    if ask stats | grep -q 'songs: 5'; then break; fi
    sleep 0.2
done

# The test moves these into the music folder, where MPD doesn't know them yet.
export TEST_MUSIC="$work/music" TEST_NEW="$work/new"
mkdir "$TEST_NEW"
encode "../new/a.flac" "Nouveau A" "Nouveau" 1
encode "../new/b.flac" "Nouveau B" "Nouveau" 2
encode "../new/c.flac" "Nouveau C" "Nouveau" 3
"$binary"
