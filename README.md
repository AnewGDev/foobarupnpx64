# foo_mpd : favoris MPD pour foobar2000 x64

Composant pour foobar2000 2.0 ou plus récent (64 bits) qui envoie des morceaux choisis dans foobar2000 vers un serveur [MPD](https://www.musicpd.org/), par exemple sur un Raspberry Pi sous Debian.

Clic droit sur des morceaux, puis **MPD** :

- **Add to favorites** / **Remove from favorites** : modifie une playlist enregistrée sur le serveur MPD, donc visible dans tous les clients MPD.
- **Play on MPD (replaces the queue)** / **Add to MPD queue** : lit les morceaux sur le Pi, ou les ajoute à la file d'attente.

Menu **Playback > MPD** : **Open MPD favorites** copie les favoris de MPD dans une playlist foobar2000 ; les autres commandes pilotent la lecture (**Play / pause**, **Stop**, **Previous track**, **Next track**). Toutes ces commandes peuvent recevoir un raccourci clavier.

Le composant parle le protocole de MPD et n'utilise pas UPnP. Le son sort du Pi quand la lecture est lancée sur MPD, et du PC quand elle est lancée normalement dans foobar2000.

## Préparer le Pi

Dans `/etc/mpd.conf` :

```
music_directory    "/srv/musique"
playlist_directory "/var/lib/mpd/playlists"
bind_to_address    "any"
```

Puis `sudo systemctl restart mpd`. Partagez aussi `music_directory` sur le réseau avec Samba, pour que foobar2000 voie les mêmes fichiers FLAC, et ajoutez ce partage à la médiathèque de foobar2000.

Sans mot de passe, tout le réseau local peut piloter MPD. Pour en exiger un, utilisez `password` et `default_permissions` dans `mpd.conf`. MPD transmet ce mot de passe en clair sur le réseau, et foobar2000 l'enregistre en clair dans sa configuration.

## Installer et configurer

1. Double-cliquez sur `foo_mpd.fb2k-component`, ou passez par **Preferences > Components > Install**.
2. Dans **Preferences > Tools > MPD Favorites**, indiquez l'adresse du Pi, le port (6600), le nom de la playlist et le dossier de musique tel que Windows le voit (par exemple `\\raspberrypi\musique`).
3. Cliquez sur **Test connection**.

Un morceau est d'abord reconnu par son chemin dans le dossier de musique. Sinon, il est cherché dans MPD par artiste, album et titre, et n'est retenu que si un seul morceau correspond. Les morceaux introuvables sont listés.

## Compiler

Il faut Visual Studio 2022 ou plus récent (C++), et le [SDK foobar2000](https://www.foobar2000.org/SDK) décompressé dans `sdk/`.

```
cmake -B build -A x64
cmake --build build --config Release
```

Le résultat est `build/foo_mpd.fb2k-component`.

Sous Linux, les mêmes commandes sans `-A x64` compilent les tests de la partie MPD. `ctest --test-dir build` les lance sur un vrai serveur MPD temporaire (paquets `mpd` et `flac`).
