include(FetchContent)
# Pinned (v1.1.0): tests/CMakeLists.txt's clang -Werror flags reach this dep too, so an unpinned upstream change could
# break local clang builds that CI's GCC never sees. To move it, change the commit and the hash together.
FetchContent_Declare(CppSpec
  URL https://github.com/toroidal-code/cppspec/archive/cfcfd75bee3964ac04e12734456f00692308fd0c.tar.gz
  URL_HASH SHA256=75e4cd7d6136c65c8095f79b6a207cd50647bde3f571d2e5e97a342e765dc7b7
)
FetchContent_MakeAvailable(CppSpec)

# The DSP headers are written against Argon. Keep this tag in sync with lib/CMakeLists.txt.
FetchContent_Declare(argon
  GIT_REPOSITORY https://github.com/stellar-aria/argon
  GIT_TAG 4b8efc4f4f21595d454e415fb619dd91223c0400
)
FetchContent_MakeAvailable(argon)

# Argon falls back to SIMDe's <arm/neon.h> shim when the host isn't ARM, which is
# what lets the reverb DSP be specced on a normal x86 dev machine.
FetchContent_Declare(simde
  GIT_REPOSITORY https://github.com/simd-everywhere/simde
  GIT_TAG v0.8.2
)
FetchContent_MakeAvailable(simde)

add_subdirectory(../../src/lib printf)

add_library(deluge_spec STATIC
../../src/deluge/util/semver.cpp
../../src/deluge/util/string.cpp
../../src/deluge/util/cfunctions.c
../../src/deluge/util/lookuptables/lookuptables.cpp
../../src/deluge/hid/display/starfield.cpp
../../src/deluge/hid/display/rainfall.cpp
../../src/deluge/dsp/reverb/freeverb/freeverb.cpp
../32bit_unit_tests/mocks/mock_display.cpp
../32bit_unit_tests/mocks/mock_print.cpp
)
target_link_libraries(deluge_spec PUBLIC eyalroz_printf argon)

target_include_directories(deluge_spec PUBLIC ../../src/deluge ../../src ../32bit_unit_test/mocks/ ${simde_SOURCE_DIR}/simde)

# Freeverb's constructor once ran update() before it set the fields update() reads (reverb_spec, "the Freeverb
# constructor"). A read of an unset float shows up as an out-of-range float-to-int conversion, so this file aborts on one.
# Only freeverb.cpp: process() is inline and runs in the specs' own files, unchecked.
set(freeverb_sanitize_flags
  -fsanitize=float-cast-overflow,signed-integer-overflow
  -fno-sanitize-recover=float-cast-overflow,signed-integer-overflow
)
set_source_files_properties(../../src/deluge/dsp/reverb/freeverb/freeverb.cpp
  PROPERTIES COMPILE_OPTIONS "${freeverb_sanitize_flags}")
target_link_options(deluge_spec INTERFACE ${freeverb_sanitize_flags})

# Turns every DelayLine read outside its own reserved region into a hard failure.
# Compiled out of the firmware; see dsp/reverb/fx_engine.hpp.
target_compile_definitions(deluge_spec PUBLIC DELUGE_DSP_BOUNDS_CHECK=1)

set_target_properties(deluge_spec PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)

function(create_specs_driver driver_name spec_dir)
  # Discover Specs. Not recursive: a subdirectory such as generator/ is its own driver.
  file(GLOB spec_sources CONFIGURE_DEPENDS RELATIVE ${spec_dir} ${spec_dir}/*_spec.cpp)

  create_test_sourcelist(specs ${driver_name}.cpp ${spec_sources})
  add_executable(${driver_name} ${specs})
  target_link_libraries(${driver_name} PRIVATE c++spec)
  set_target_properties(${driver_name} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED YES
  )

  foreach(spec IN LISTS spec_sources)
    cmake_path(GET spec STEM LAST_ONLY spec_name)
    add_test(
      NAME ${spec_name}
      COMMAND ${driver_name} ${spec_name} --verbose
    )
  endforeach()
endfunction()

create_specs_driver(all_specs ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(all_specs PUBLIC deluge_spec)

add_subdirectory(generator)

# Visual harness for the OLED starfield. Renders frames as ASCII so the ported
# animation can be checked by eye without hardware. Deliberately has no add_test:
# it asserts nothing, and its filename avoids the *_spec.cpp glob.
add_executable(StarfieldPreview starfield_preview.cpp)
target_link_libraries(StarfieldPreview PRIVATE deluge_spec)
set_target_properties(StarfieldPreview PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)

# Visual harness for the OLED rain screensaver, on the same terms as StarfieldPreview above.
add_executable(RainfallPreview rainfall_preview.cpp)
target_link_libraries(RainfallPreview PRIVATE deluge_spec)
set_target_properties(RainfallPreview PROPERTIES
  CXX_STANDARD 23
  CXX_STANDARD_REQUIRED YES
)
