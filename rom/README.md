# rom/

Put **your own** disc image of *Dance Dance Revolution Ultramix* (USA, title ID
`4B4E0019`) here as `rom/game.iso`. Any other name ending in `.iso` also works, as
long as it is the only one. Both plain XISO images and full disc images are read.

The build checks that the disc's `default.xbe` is the one this project was made
from (SHA-1 `1d6c5255031f9eb9fe8e83fe67020f4ed9d47db7`), and stops if it is not.

**Downloadable songs.** If you have the "DDRU1 & DSU1 DLC Installer" disc
image, keep it wherever you like (or here, naming the game's image `game.iso`
so the build still finds it). After building, double-click
`scripts/install_dlc.pyw`, choose the disc image and press **Install**. It
copies the song packs into the game's `game/TDATA/4b4e0019/$c/` and signs them
for the console the game runs as; the songs are in the game from its next
start. After adding or changing a console backup (Xbox Live), open it again
and press **Sign again**. From a terminal the same is

    py -3 scripts/install_dlc.py --iso "rom/DDRU1 & DSU1 DLC Installer.iso"
    py -3 scripts/install_dlc.py --resign

Everything in this directory except this README is ignored by git. Never commit
or share game images. Then double-click `build-desktop.cmd` in the folder above
(Windows), or run `sh build-desktop.sh` (Linux).
