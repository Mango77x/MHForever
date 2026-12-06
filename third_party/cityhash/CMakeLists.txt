# CityHash 1.1 (Geoff Pike and Jyrki Alakuijala, Google; MIT, the notice at the top of both files), as Azahar
# (https://github.com/azahar-emu/azahar, src/common/cityhash.*) keeps it: Azahar names custom textures by CityHash64 of
# the console's texture bytes, so 3DS texture packs need the same function bit for bit. Only the include of Azahar's
# byte-swap header is replaced by the two swaps the file uses.
add_library(mhf_cityhash STATIC cityhash.cpp)
target_include_directories(mhf_cityhash SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(mhf_cityhash PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)
