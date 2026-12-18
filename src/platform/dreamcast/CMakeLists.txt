add_executable(red_two_dc.elf dc_main.cpp terrain.cpp game.cpp script.cpp effects.cpp particles.cpp ui.cpp music.cpp)
# the toolchain file gives no optimisation level: without this everything is built -O0
target_compile_options(red_two_dc.elf PRIVATE -O2 -ffast-math -fomit-frame-pointer)
