if(LIBREMIDI_NO_WINMIDI)
  return()
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(STATUS "libremidi: Windows MIDI Services is not available for 32-bit targets")
  return()
endif()
if(NOT LIBREMIDI_WINMIDI_HEADERS_ZIP AND NOT LIBREMIDI_DOWNLOAD_CPPWINRT)
  return()
endif()

# Match the generator to the base projections; different C++/WinRT releases are incompatible.
get_filename_component(_projection_prefix "${CPPWINRT_PATH}" DIRECTORY)
if(CPPWINRT_PATH STREQUAL _kit_projection)
  set(_tool_dirs "${CMAKE_WINDOWS_KITS_10_DIR}/bin/${_kit_version}/x86")
else()
  set(_tool_dirs "${_projection_prefix}/bin")
endif()
find_program(CPPWINRT_TOOL cppwinrt HINTS ${_tool_dirs})
find_file(WINMIDI_PLATFORM_WINMD Windows.winmd
  HINTS "${CMAKE_WINDOWS_KITS_10_DIR}/UnionMetadata/${_kit_version}")
if(NOT CPPWINRT_PATH OR NOT CPPWINRT_TOOL OR NOT WINMIDI_PLATFORM_WINMD)
  set(_missing "WinMIDI needs C++/WinRT headers, matching cppwinrt and Windows SDK metadata")
  if(LIBREMIDI_WINMIDI_HEADERS_ZIP)
    # The package was given to get this backend: do not leave it out silently.
    message(FATAL_ERROR
      "libremidi: LIBREMIDI_WINMIDI_HEADERS_ZIP is set, but ${_missing}\n"
      "  CPPWINRT_PATH: ${CPPWINRT_PATH}\n"
      "  CPPWINRT_TOOL: ${CPPWINRT_TOOL}\n"
      "  WINMIDI_PLATFORM_WINMD: ${WINMIDI_PLATFORM_WINMD}\n"
      "Install the Windows SDK or set these variables, "
      "or set LIBREMIDI_NO_WINMIDI=ON to build without Windows MIDI Services.")
  endif()
  message(STATUS "libremidi: ${_missing}")
  return()
endif()

set(_sdk "${CMAKE_CURRENT_BINARY_DIR}/winmidi-sdk")
set(_projection "${_sdk}/projection")
set(_package "${LIBREMIDI_WINMIDI_HEADERS_ZIP}")
set(_version 0.99.92-preview.11)
set(_advice
  "Set LIBREMIDI_WINMIDI_HEADERS_ZIP to a local copy of Windows.Devices.Midi2.${_version}.nupkg, "
  "or LIBREMIDI_NO_WINMIDI=ON to build without Windows MIDI Services.")
if(NOT _package)
  set(_package "${_sdk}/Windows.Devices.Midi2.${_version}.nupkg")
  set(_hash 13afc6e6da2adac309ab8c174352f46f1c0ebe2d79e65475bd6274defb73df74)
  set(_have "")
  if(EXISTS "${_package}")
    file(SHA256 "${_package}" _have)
  endif()
  if(NOT _have STREQUAL _hash)
    libremidi_download(
      "https://github.com/microsoft/MIDI/releases/download/inbox-preview-11/Windows.Devices.Midi2.${_version}.nupkg"
      "${_package}" ${_advice})
    file(SHA256 "${_package}" _have)
    if(NOT _have STREQUAL _hash)
      file(REMOVE "${_package}")
      message(FATAL_ERROR
        "libremidi: the downloaded Windows.Devices.Midi2 package has an unexpected SHA-256: ${_have}\n"
        ${_advice})
    endif()
  endif()
endif()
if(NOT EXISTS "${_package}")
  message(FATAL_ERROR
    "libremidi: LIBREMIDI_WINMIDI_HEADERS_ZIP does not exist: ${_package}\n" ${_advice})
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${_package}"
  OUTPUT_VARIABLE _contents ERROR_QUIET)
if(NOT _contents MATCHES "ref/native/Windows\\.Devices\\.Midi2\\.winmd"
   OR NOT _contents MATCHES "build/native/include/WindowsMidiServicesAppSdkComExtensions")
  message(FATAL_ERROR
    "libremidi: ${_package} is not a Windows.Devices.Midi2 package "
    "(the former Microsoft.Windows.Devices.Midi2 one is not supported).\n" ${_advice})
endif()
# Only metadata and native COM declarations. Never extract/deploy a runtime DLL.
file(ARCHIVE_EXTRACT INPUT "${_package}" DESTINATION "${_sdk}"
  PATTERNS ref/native/Windows.Devices.Midi2.winmd build/native/include/WindowsMidiServicesAppSdkComExtensions*)
execute_process(COMMAND "${CPPWINRT_TOOL}"
  -input "${_sdk}/ref/native/Windows.Devices.Midi2.winmd"
  -reference "${WINMIDI_PLATFORM_WINMD}" -output "${_projection}"
  COMMAND_ERROR_IS_FATAL ANY)
# Use the toolchain's winrt/base.h (MinGW packages include platform adaptations).
file(GLOB _generated_base "${_projection}/winrt/base*.h")
if(_generated_base)
  file(REMOVE ${_generated_base})
endif()
file(COPY "${_sdk}/build/native/include/" DESTINATION "${_projection}")

message(STATUS "libremidi: using Windows MIDI Services (Windows.Devices.Midi2)")
set(LIBREMIDI_HAS_WINMIDI 1)
target_include_directories(libremidi SYSTEM ${_public}
  $<BUILD_INTERFACE:${_projection}> $<BUILD_INTERFACE:${CPPWINRT_PATH}>
  $<INSTALL_INTERFACE:include/libremidi-winmidi>)
install(DIRECTORY "${_projection}/" DESTINATION include/libremidi-winmidi)
target_compile_definitions(libremidi ${_public} LIBREMIDI_WINMIDI)
target_link_libraries(libremidi ${_public} runtimeobject windowsapp)
