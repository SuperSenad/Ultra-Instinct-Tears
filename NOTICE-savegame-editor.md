# Notice: the save editor (Saves tab)

The launcher's Saves tab reads and edits Tears of the Kingdom save files. The knowledge of the save layout (which
variable lives where, how arrays and strings are stored) and the English item names and item rules come from
**Marc Robledo's savegame editors** (https://github.com/marcrobledo/savegame-editors), which is MIT licensed.
`launcher/saveedit.cpp` is a native rewrite: no code from that project is compiled into the launcher, and
`launcher/save_tables.inc` holds only text tables (names, id lists, durabilities, option lists) produced by
`tools/gen_save_tables.js` and `tools/gen_save_tables.py`.

The Extra tab's map uses that project's positions of shrines, Koroks, caves and the other markers, and the variables that say
whether they were found: `launcher/map_tables.inc`, produced by `tools/gen_map_tables.js`.

Not included: no icons, images, sample saves (`progress.sav`) or the large `hashes.csv` of that project are bundled.
The launcher never ships or downloads game files or saves.

```
MIT License

Copyright (c) 2017-2023 Marc Robledo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
