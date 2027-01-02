cmake_minimum_required(VERSION 3.13)
project(arqPALM C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	include(CheckCSourceCompiles)
	check_c_source_compiles("#if !defined(__ARM_ARCH) || __ARM_ARCH < 7 || __ARM_ARCH_PROFILE == 'M'
#error not ARMv7-A or later
#endif
int main(void) { return 0; }" ARQ_PALM_THUMB2)
	# Thumb-2's smaller machine code improves i-cache locality and cuts the binary's size
	if(ARQ_PALM_THUMB2)
		add_compile_options(-mthumb)
		add_link_options(-mthumb)
	endif()
endif()

# Arqulators, from the arqulators submodule (git submodule update --init): the 68000, libretro.h and
# the libretro core's options, RetroArch's archive reading, and the app.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqulators/CMakeLists.txt)
	message(FATAL_ERROR "arqPALM builds with the arqulators submodule: git submodule update --init")
endif()
add_subdirectory(arqulators)

add_library(arq_palm STATIC src/palm/palm.c src/palm/cpu.c src/palm/dragonball.c src/palm/s1d13706.c src/palm/sed1375.c src/palm/mediaq.c src/palm/card.c src/palm/disk.c src/palm/strip.c src/palm/files.c src/palm/makecard.c src/palm/loader.c src/palm/steps.c src/palm/keep.c
	src/t3/cpu.c src/t3/chip.c src/t3/slot.c src/t3/codec.c src/t3/install.c src/t3/keep.c src/t3/state.c src/t3/mx1.c src/t3/w4200.c src/t3/ma2.c)
# The T3's recompiler, with a backend for the host where there is one
target_sources(arq_palm PRIVATE src/t3/jit.c src/t3/ops/backend.c)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	target_sources(arq_palm PRIVATE src/t3/a64/backend.c)
	target_compile_definitions(arq_palm PRIVATE T3_NATIVE)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND CMAKE_SIZEOF_VOID_P EQUAL 4)
	target_sources(arq_palm PRIVATE src/t3/a32/backend.c)
	target_compile_definitions(arq_palm PRIVATE T3_NATIVE)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND NOT WIN32)
	target_sources(arq_palm PRIVATE src/t3/x64/backend.c)
	target_compile_definitions(arq_palm PRIVATE T3_NATIVE)
endif()
target_include_directories(arq_palm PUBLIC src)
target_link_libraries(arq_palm PRIVATE arqulators-arm arqulators-emit arqulators-opl4 PUBLIC arqulators-m68k arqulators-common ZLIB::ZLIB)
target_compile_options(arq_palm PRIVATE -O3 -falign-functions=64)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo)
if(ipo)
	set_property(TARGET arq_palm PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# The headless runner
add_executable(palmrun tests/palmrun.c)
target_link_libraries(palmrun arq_palm ZLIB::ZLIB)

add_executable(t3run tests/t3run.c)
target_link_libraries(t3run arq_palm ZLIB::ZLIB)

# The libretro core, with Arqulators' libretro pieces (core options, files) and RetroArch's archive reading
# for games in a .zip or .7z
add_library(arq_palm_libretro SHARED libretro/libretro.c libretro/cards.c)
if(ANDROID)
	set_target_properties(arq_palm_libretro PROPERTIES OUTPUT_NAME arq_palm_libretro_android)
endif()
target_link_libraries(arq_palm_libretro arq_palm arqulators-libretro arqulators-archive ZLIB::ZLIB m)
set_target_properties(arq_palm_libretro PROPERTIES PREFIX "")
if(APPLE)
	# Apple's linker has no version script; it exports by name and refuses undefined names by itself
	target_link_options(arq_palm_libretro PRIVATE -Wl,-exported_symbol,_retro_*)
else()
	target_link_options(arq_palm_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)
endif()

# arq_palm, the standalone app: Arqulators' (arqulators/app) with the core linked in, named by app.cmake
option(ARQ_PALM_APP "Build arq_palm, the standalone SDL2 app" OFF)
if(ARQ_PALM_APP)
	arqulators_app(arq_palm-app DESCRIPTOR ${CMAKE_CURRENT_SOURCE_DIR}/app.cmake
		SOURCES libretro/libretro.c libretro/cards.c app/hooks.c INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/libretro
		LIBS arq_palm arqulators-libretro)
endif()

# Drives the libretro core like a frontend and checks save states replay exactly
add_executable(coretest tests/coretest.c)
target_include_directories(coretest PRIVATE arqulators/libretro)
target_link_libraries(coretest ZLIB::ZLIB dl)

# The chip against its manual; needs no system ROM
enable_testing()
add_executable(chiptest tests/chiptest.c)
target_link_libraries(chiptest arq_palm)
add_test(NAME chip COMMAND chiptest)
if(UNIX)
	add_executable(cputest tests/cputest.c)
	target_link_libraries(cputest arq_palm arqulators-arm)
	add_test(NAME cpu COMMAND cputest)
endif()
add_executable(cardtest tests/cardtest.c)
target_link_libraries(cardtest arq_palm)
add_test(NAME card COMMAND cardtest)
add_executable(cardlisttest tests/cardlisttest.c libretro/cards.c)
target_include_directories(cardlisttest PRIVATE libretro)
target_link_libraries(cardlisttest arq_palm arqulators-libretro)
add_test(NAME cardlist COMMAND cardlisttest ${CMAKE_CURRENT_BINARY_DIR})
