# foo_mpd: MPD favorites for foobar2000 x64

A component for foobar2000 2.0 or newer (64-bit) that sends tracks picked in foobar2000 to an [MPD](https://www.musicpd.org/) server, for example a Raspberry Pi running Debian.

Right-click some tracks, then **MPD**:

- **Add to favorites** / **Remove from favorites**: edits a playlist stored on the MPD server, so every MPD client can see it.
- **Play on MPD (replaces the queue)** / **Add to MPD queue**: plays the tracks on the Pi, or adds them to its queue.

**Playback > MPD** menu: **Open MPD favorites** copies the MPD favorites to a foobar2000 playlist. The other commands control MPD playback (**Play / pause**, **Stop**, **Previous track**, **Next track**). All these commands can be given a keyboard shortcut.

**MPD Favorites** panel: shows the favorites inside the foobar2000 window, for example in a tab.

1. Turn on **View > Layout > Enable layout editing mode**.
2. Right-click the row of tabs, choose **Add New Tab**, then right-click the empty tab and choose **Add New UI Element...**.
3. Pick **MPD Favorites** and click **OK**.
4. The tab is called "New Tab". To rename it, right-click it and choose **Rename "New Tab" Tab**.
5. Turn layout editing mode off, the same way as in step 1.

Double-click a track to play it in foobar2000, or right-click it for more commands. The panel refreshes itself every 30 seconds while it is visible, and F5 refreshes it at once.

The component speaks the MPD protocol and doesn't use UPnP. Sound comes out of the Pi when playback is started on MPD, and out of the PC when it is started normally in foobar2000.

## Set up the Pi

In `/etc/mpd.conf`:

```
music_directory    "/srv/music"
playlist_directory "/var/lib/mpd/playlists"
bind_to_address    "any"
```

Then run `sudo systemctl restart mpd`. Also share `music_directory` on the network with Samba, so that foobar2000 sees the same FLAC files, and add that share to the foobar2000 media library.

Without a password, anyone on the local network can control MPD. To require one, use `password` and `default_permissions` in `mpd.conf`. MPD sends this password over the network in clear text, and foobar2000 stores it in clear text in its configuration.

## Install and configure

1. Double-click `foo_mpd.fb2k-component`, or use **Preferences > Components > Install**.
2. In **Preferences > Tools > MPD Favorites**, enter the address of the Pi, the port (6600), the playlist name (`Favoris` by default) and the music folder as Windows sees it (for example `\\raspberrypi\music`).
3. Click **Test connection**.

A track is first identified by its path in the music folder. Otherwise it is looked up in MPD by artist, album and title, and only used if exactly one song matches. If a track is missing when adding it to the favorites or the queue, the component asks MPD to update its database, waits, and tries again. Tracks that still can't be found are listed.

## Build

You need Visual Studio 2022 or newer (C++) with the Windows SDK, and the [foobar2000 SDK](https://www.foobar2000.org/SDK) extracted to `sdk/`.

```
cmake -B build -A x64
cmake --build build --config Release
```

This produces `build/foo_mpd.fb2k-component`.

On Linux, the same commands without `-A x64` build the tests of the MPD part. `ctest --test-dir build` runs them against a real, temporary MPD server (packages `mpd` and `flac`).
