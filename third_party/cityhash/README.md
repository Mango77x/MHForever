# cityhash

CityHash 1.1 by Geoff Pike and Jyrki Alakuijala (Google, MIT: the notice at the top of both files), as Azahar keeps it in
`src/common/cityhash.cpp` and `cityhash.h` (https://github.com/azahar-emu/azahar). Azahar names a custom texture by
CityHash64 of the texture's bytes, so 3DS texture packs need the very same function. The only change: Azahar's
`common/swap.h` include is replaced by the two byte swaps the file uses.
