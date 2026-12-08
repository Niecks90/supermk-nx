cmake_minimum_required(VERSION 3.18)
project(smk-nx VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(NEOSMK_DIR "${CMAKE_SOURCE_DIR}/upstream_neosmk")
set(SNESRECOMP_DIR "${NEOSMK_DIR}/ext/snesrecomp")
set(LAKESNES_DIR "${SNESRECOMP_DIR}/ext/LakeSnes/snes")

if(NINTENDO_SWITCH)
    set(SWITCH_OPT_FLAGS
        -O3
        -DNDEBUG
        -mcpu=cortex-a57+fp+simd+crc+crypto
        -mtune=cortex-a57
        -fomit-frame-pointer
        -flto=auto
        -ffat-lto-objects
    )

    if(NOT EXISTS "${NEOSMK_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "upstream_neosmk not found at ${NEOSMK_DIR}. Clone crusader290/NeoSMK recursively into upstream_neosmk/.")
    endif()

    # 1. LakeSnes hardware backend (DSP-1 + PPU widescreen/HUD/obj-sep + APU)
    add_library(lakesnes_hw STATIC
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/apu_nx.c"
        "${LAKESNES_DIR}/cart.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/cpu_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/dma_nx.c"
        "${LAKESNES_DIR}/dsp.c"
        "${LAKESNES_DIR}/dsp1.c"
        "${LAKESNES_DIR}/input.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/ppu_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/snes_nx.c"
        "${LAKESNES_DIR}/snes_other.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/spc_nx.c"
        "${LAKESNES_DIR}/statehandler.c"
    )
    target_include_directories(lakesnes_hw PUBLIC
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx"
        "${LAKESNES_DIR}"
    )
    target_compile_options(lakesnes_hw PRIVATE ${SWITCH_OPT_FLAGS} -w)

    # 2. snesrecomp + Switch EGL/GLES3/audout/libnx + QoL Menu
    add_library(snesrecomp_nx STATIC
        "${SNESRECOMP_DIR}/src/cpu.c"
        "${SNESRECOMP_DIR}/src/bus.c"
        "${SNESRECOMP_DIR}/src/func_table.c"
        "${SNESRECOMP_DIR}/src/recomp_interp.c"
        "${SNESRECOMP_DIR}/src/m7view.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/snesrecomp_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/renderer_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/scene3d_nx.c"
        "${CMAKE_SOURCE_DIR}/src/switch/platform_switch.c"
        "${CMAKE_SOURCE_DIR}/src/switch/gl_switch.c"
        "${CMAKE_SOURCE_DIR}/src/switch/gl_switch_fallback.c"
        "${CMAKE_SOURCE_DIR}/src/switch/input_switch.c"
        "${CMAKE_SOURCE_DIR}/src/switch/mp_stub.c"
        "${CMAKE_SOURCE_DIR}/src/switch/menu_switch.cpp"
        "${CMAKE_SOURCE_DIR}/src/ui/bitmap_font.cpp"
        "${CMAKE_SOURCE_DIR}/src/ui/qol_menu.cpp"
    )
    target_include_directories(snesrecomp_nx
        PUBLIC
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx/include"
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx"
            "${SNESRECOMP_DIR}/include"
            "${SNESRECOMP_DIR}/src"
            "${LAKESNES_DIR}"
            "${CMAKE_SOURCE_DIR}/src"
            "/opt/devkitpro/portlibs/switch/include"
    )
    target_compile_options(snesrecomp_nx PRIVATE ${SWITCH_OPT_FLAGS} -Wall -Wextra)
    target_link_libraries(snesrecomp_nx PUBLIC lakesnes_hw)

    # 3. smk_game (OBJECT library required so RECOMP_PATCH constructors survive linking)
    add_library(smk_game OBJECT
        "${NEOSMK_DIR}/src/recomp/smk_boot.c"
        "${NEOSMK_DIR}/src/recomp/smk_init.c"
        "${NEOSMK_DIR}/src/recomp/smk_title.c"
        "${NEOSMK_DIR}/src/recomp/smk_autogen.c"
        "${NEOSMK_DIR}/src/neo/neo_world.c"
        "${NEOSMK_DIR}/src/neo/neo_gameplay.c"
        "${NEOSMK_DIR}/src/neo/neo_itembox.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/neo_track_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/neo_pipes_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/neo_karts_nx.c"
        "${NEOSMK_DIR}/src/neo/neo_items.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/neo_overlay_nx.c"
        "${CMAKE_SOURCE_DIR}/src/neosmk_nx/neo_minimap_nx.c"
    )
    target_include_directories(smk_game
        PUBLIC
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx/include"
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx"
            "${NEOSMK_DIR}/include"
            "${NEOSMK_DIR}/src"
            "${NEOSMK_DIR}/src/neo"
            "${SNESRECOMP_DIR}/include"
    )
    target_compile_options(smk_game PRIVATE ${SWITCH_OPT_FLAGS} -w)
    target_link_libraries(smk_game PUBLIC snesrecomp_nx)

    # 4. Nintendo Switch ELF + NRO executable
    add_executable(smk-nx "${CMAKE_SOURCE_DIR}/src/neosmk_nx/main_nx.c")
    set_target_properties(smk-nx PROPERTIES LINKER_LANGUAGE CXX)
    target_include_directories(smk-nx
        PRIVATE
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx/include"
            "${CMAKE_SOURCE_DIR}/src/neosmk_nx"
            "${NEOSMK_DIR}/include"
            "${NEOSMK_DIR}/src"
            "${NEOSMK_DIR}/src/neo"
            "${SNESRECOMP_DIR}/include"
    )
    target_link_directories(smk-nx PRIVATE "/opt/devkitpro/portlibs/switch/lib")
    target_link_libraries(smk-nx PRIVATE
        smk_game
        snesrecomp_nx
        lakesnes_hw
        EGL
        GLESv2
        glapi
        drm_nouveau
        nx
        m
    )
    target_compile_options(smk-nx PRIVATE ${SWITCH_OPT_FLAGS} -Wall -Wextra)
    target_link_options(smk-nx PRIVATE -O3 -DNDEBUG -flto=auto -mcpu=cortex-a57+fp+simd+crc+crypto -mtune=cortex-a57)

    nx_generate_nacp(
        OUTPUT "${CMAKE_BINARY_DIR}/smk-nx.nacp"
        NAME "Super Mario Kart NX"
        AUTHOR "Niecks90"
        VERSION "0.2.0"
    )
    nx_create_nro(smk-nx
        NACP "${CMAKE_BINARY_DIR}/smk-nx.nacp"
        OUTPUT "${CMAKE_BINARY_DIR}/smk-nx.nro"
    
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/switch/icon.jpg")
else()
    add_library(smk_ui_test STATIC
        src/ui/bitmap_font.cpp
        src/ui/qol_menu.cpp
    )
    target_include_directories(smk_ui_test PUBLIC "${CMAKE_SOURCE_DIR}/src")
    target_compile_options(smk_ui_test PRIVATE -O2 -Wall -Wextra)

    enable_testing()
    add_executable(qol_config_test tests/qol_config_test.cpp)
    target_link_libraries(qol_config_test PRIVATE smk_ui_test m)
    target_compile_options(qol_config_test PRIVATE -O2 -Wall -Wextra)
    add_test(NAME qol_config_test COMMAND qol_config_test)
endif()
