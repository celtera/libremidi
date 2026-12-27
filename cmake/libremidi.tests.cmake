# Needs neither Catch2 nor the libremidi target.
if(LIBREMIDI_HAS_WINMM)
  foreach(_test winmm_output_lifetime winmm_input_lifetime)
    add_executable(${_test}_test tests/unit/${_test}.cpp)
    target_compile_features(${_test}_test PRIVATE cxx_std_20)
    target_include_directories(${_test}_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(${_test}_test PRIVATE LIBREMIDI_NO_BOOST UNICODE _UNICODE)
    target_link_libraries(${_test}_test PRIVATE winmm)
    add_test(NAME ${_test}_test COMMAND ${_test}_test)
  endforeach()
endif()

if(CMAKE_VERSION VERSION_GREATER 3.30)
    set(CMAKE_FETCHCONTENT_SYSTEM_KEYWORD SYSTEM)
endif()

FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2
    GIT_TAG        v3.16.1
    ${CMAKE_FETCHCONTENT_SYSTEM_KEYWORD}
)

FetchContent_MakeAvailable(Catch2)
if(NOT TARGET Catch2::Catch2WithMain)
    message(WARNING "libremidi: Catch2::Catch2WithMain target not found")
    return()
endif()

message(STATUS "libremidi: compiling tests")
if(LIBREMIDI_CI)
    target_compile_definitions(libremidi ${_public} LIBREMIDI_CI)
endif()

add_executable(conversion_test tests/unit/conversion.cpp)
target_link_libraries(conversion_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(controller_translation_test tests/unit/controller_translation.cpp)
target_link_libraries(controller_translation_test PRIVATE libremidi Catch2::Catch2WithMain)

if(NOT LIBREMIDI_HEADER_ONLY)
  add_executable(c_api_test tests/unit/c_api.cpp)
  target_link_libraries(c_api_test PRIVATE libremidi Catch2::Catch2WithMain)
endif()

add_executable(error_test tests/unit/error.cpp)
target_link_libraries(error_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(midiin_test tests/unit/midi_in.cpp)
target_link_libraries(midiin_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(midiout_test tests/unit/midi_out.cpp)
target_link_libraries(midiout_test PRIVATE libremidi Catch2::Catch2WithMain)

if(LIBREMIDI_HAS_STD_SEMAPHORE)
  add_executable(semaphore_test tests/unit/semaphore.cpp)
  target_link_libraries(semaphore_test PRIVATE libremidi Catch2::Catch2WithMain)
endif()

add_executable(midifile_read_test tests/unit/midifile_read.cpp)
target_link_libraries(midifile_read_test PRIVATE libremidi Catch2::Catch2WithMain)
target_compile_definitions(midifile_read_test PRIVATE "LIBREMIDI_TEST_CORPUS=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus\"")

add_executable(midifile_write_test tests/unit/midifile_write.cpp)
target_link_libraries(midifile_write_test PRIVATE libremidi Catch2::Catch2WithMain)
target_compile_definitions(midifile_write_test PRIVATE "LIBREMIDI_TEST_CORPUS=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/corpus\"")

add_executable(midifile_write_tracks_test tests/integration/midifile_write_tracks.cpp)
target_link_libraries(midifile_write_tracks_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(protocols_test tests/unit/protocols.cpp)
target_link_libraries(protocols_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(midi_stream_decoder_test tests/unit/midi_stream_decoder.cpp)
target_link_libraries(midi_stream_decoder_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(midi_stream_decoder_stream_test tests/unit/midi_stream_decoder_stream.cpp)
target_link_libraries(midi_stream_decoder_stream_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(midi_timing_test tests/unit/midi_timing.cpp)
target_link_libraries(midi_timing_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(rawio_test tests/unit/rawio.cpp)
target_link_libraries(rawio_test PRIVATE libremidi Catch2::Catch2WithMain)

add_executable(observer_filters_test tests/unit/observer_filters.cpp)
target_link_libraries(observer_filters_test PRIVATE libremidi Catch2::Catch2WithMain)

include(CTest)
add_test(NAME conversion_test COMMAND conversion_test)
add_test(NAME controller_translation_test COMMAND controller_translation_test)
if(TARGET c_api_test)
  add_test(NAME c_api_test COMMAND c_api_test)
endif()
add_test(NAME error_test COMMAND error_test)
add_test(NAME midiin_test COMMAND midiin_test --allow-running-no-tests)
add_test(NAME midiout_test COMMAND midiout_test --allow-running-no-tests)
if(TARGET semaphore_test)
  add_test(NAME semaphore_test COMMAND semaphore_test)
endif()
add_test(NAME midifile_read_test COMMAND midifile_read_test)
add_test(NAME midifile_write_test COMMAND midifile_write_test)
add_test(NAME midifile_write_tracks_test COMMAND midifile_write_tracks_test)
add_test(NAME protocols_test COMMAND protocols_test)
add_test(NAME midi_stream_decoder_test COMMAND midi_stream_decoder_test)
add_test(NAME midi_stream_decoder_stream_test COMMAND midi_stream_decoder_stream_test "~[bench]")
add_test(NAME midi_timing_test COMMAND midi_timing_test)
add_test(NAME rawio_test COMMAND rawio_test)
add_test(NAME observer_filters_test COMMAND observer_filters_test)

if(LIBREMIDI_HAS_COREMIDI)
  add_executable(coremidi_observer_test tests/integration/coremidi_observer.cpp)
  target_link_libraries(coremidi_observer_test PRIVATE libremidi Catch2::Catch2WithMain)
  add_test(NAME coremidi_observer_test COMMAND coremidi_observer_test)
endif()

# Skips when no JACK server is reachable.
if(LIBREMIDI_HAS_JACK)
  add_executable(jack_port_close_test tests/integration/jack_port_close.cpp)
  target_link_libraries(jack_port_close_test PRIVATE libremidi Catch2::Catch2WithMain)
  add_test(NAME jack_port_close_test COMMAND jack_port_close_test)
  set_tests_properties(jack_port_close_test PROPERTIES SKIP_RETURN_CODE 4)
endif()

if(LIBREMIDI_HAS_ALSA)
  add_executable(alsa_seq_unavailable_test tests/integration/alsa_seq_unavailable.cpp)
  target_link_libraries(alsa_seq_unavailable_test PRIVATE libremidi Catch2::Catch2WithMain)
  add_test(NAME alsa_seq_unavailable_test COMMAND alsa_seq_unavailable_test)
  set_tests_properties(alsa_seq_unavailable_test PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 4)
endif()

if(LIBREMIDI_HAS_WINMM)
  # Compile the backend in isolation so the test can count calls at the WinMM boundary.
  add_executable(winmm_enumeration_test tests/unit/winmm_enumeration.cpp)
  target_include_directories(winmm_enumeration_test PRIVATE "${PROJECT_SOURCE_DIR}/include")
  target_compile_definitions(winmm_enumeration_test PRIVATE LIBREMIDI_NO_BOOST UNICODE _UNICODE)
  target_link_libraries(winmm_enumeration_test PRIVATE winmm)
  add_test(NAME winmm_enumeration_test COMMAND winmm_enumeration_test)

  # Isolate the instrumented backend from the library's own inline definitions.
  add_executable(winmm_hotplug_test tests/integration/winmm_hotplug.cpp)
  target_include_directories(winmm_hotplug_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_compile_definitions(winmm_hotplug_test PRIVATE LIBREMIDI_NO_BOOST UNICODE _UNICODE)
  target_compile_features(winmm_hotplug_test PRIVATE cxx_std_${CMAKE_CXX_STANDARD})
  target_link_libraries(winmm_hotplug_test PRIVATE winmm)
  add_test(NAME winmm_hotplug_test COMMAND winmm_hotplug_test)
  set_tests_properties(winmm_hotplug_test PROPERTIES TIMEOUT 60)
endif()

# PipeWire shared-context regression tests. Standalone programs (no Catch2):
# each skips with exit 0 when no daemon is reachable and arms a watchdog so a
# lock-corruption regression fails instead of hanging.
if(LIBREMIDI_HAS_PIPEWIRE)
  foreach(_pwtest pipewire_midi_burst pipewire_context_sync pipewire_context_reconnect pipewire_context_subscriptions
                  pipewire_context_error_scope pipewire_context_shared_teardown
                  pipewire_midi_port_lifecycle pipewire_context_object_errors
                  pipewire_midi_unreadable_buffer pipewire_lost_connection)
    add_executable(${_pwtest}_test tests/integration/${_pwtest}.cpp)
    target_link_libraries(${_pwtest}_test PRIVATE libremidi)
    add_test(NAME ${_pwtest}_test COMMAND ${_pwtest}_test)
  endforeach()
endif()
