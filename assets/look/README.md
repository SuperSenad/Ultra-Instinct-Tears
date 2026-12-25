# The look: drawings used by the launcher, the installer and the overlay

Everything here was drawn for Ultra Instinct Tears. Nothing is taken from the game or from Nintendo.

| File | Where it is used |
|---|---|
| `map-night.png` | behind the Play page |
| `map-page.png` | the same, fainter, behind the pages with small text |
| `map-lit.png` | the same map lit up: the installer fills it in from the left while it builds the game |
| `name.png`, `name-line.png` | the name, large and on one line |
| `../uit.ico`, `../uit-256.png`, `../uit-512.png` | the icon: a hand reaching for a tear |

`src/maps.py` makes the maps from `src/map-night.svg` and `src/map-lit.svg`. `src/draw.py` draws the icon and the name again, and the name's mask for the overlay (`src/host/uit_name.h`).
