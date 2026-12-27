if(LIBREMIDI_NO_JACK)
  return()
endif()

if(NOT LIBREMIDI_HAS_STD_SEMAPHORE)
  message(STATUS "libremidi: std::binary_semaphore not available, skipping JACK backend")
  set(LIBREMIDI_HAS_JACK 0)
  return()
endif()

find_path(JACK_PATH jack/jack.h)

if(JACK_PATH)
  message(STATUS "libremidi: using JACK (dynamic loading)")
  set(LIBREMIDI_HAS_JACK 1)

  target_include_directories(libremidi SYSTEM ${_public} $<BUILD_INTERFACE:${JACK_PATH}>)
  if(WIN32)
    # LoadLibrary/GetProcAddress are always available on Windows
  else()
    target_link_libraries(libremidi ${_public} ${CMAKE_DL_LIBS})
  endif()
endif()

if(LIBREMIDI_HAS_JACK)
  target_compile_definitions(libremidi ${_public} LIBREMIDI_JACK)
endif()
