# dmc_unrar 1.8.0 (https://github.com/DrMcCoy/dmc_unrar), GPL-2.0-or-later. Unmodified: reads the .rar archives mods come in.
# It is one file, its own header when DMC_UNRAR_HEADER_FILE_ONLY is defined (launcher/native/archive.cpp).
add_library(mhf_unrar STATIC dmc_unrar.c)
target_include_directories(mhf_unrar SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# The launcher gives it the archive in memory and writes the files itself, after checking their names.
target_compile_definitions(mhf_unrar PUBLIC DMC_UNRAR_DISABLE_STDIO=1 DMC_UNRAR_DISABLE_WIN32=1)
target_compile_options(mhf_unrar PRIVATE $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w> $<$<C_COMPILER_ID:MSVC>:/w>)
