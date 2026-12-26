#pragma once
#include <libremidi/api.hpp>
#include <libremidi/backends.hpp>
#include <libremidi/config.hpp>
#include <libremidi/error.hpp>

#include <exception>
#include <memory>
#include <utility>
#include <vector>

NAMESPACE_LIBREMIDI
{
  // These always open, whether or not the system has working MIDI: they are only selected when
  // nothing else is available, never to replace a back-end that is available but fails to open.
  constexpr bool opens_without_midi_system(libremidi::API api) noexcept
  {
    switch (api)
    {
      case libremidi::API::KEYBOARD:
      case libremidi::API::NETWORK:
      case libremidi::API::NETWORK_UMP:
      case libremidi::API::RAW_IO:
      case libremidi::API::RAW_IO_UMP:
      case libremidi::API::DUMMY:
        return true;
      default:
        return false;
    }
  }

  // The MIDI 2 back-ends that can be used without having been asked for.
  // JACK_UMP is not one when the server does not convert: the MIDI 1 clients that
  // connect to its ports would get packets that they cannot read.
  inline std::vector<libremidi::API> automatic_ump_apis()
  {
    auto apis = available_ump_apis();
#if defined(LIBREMIDI_JACK)
    if (!libjack::instance().converts_ump())
      std::erase(apis, libremidi::API::JACK_UMP);
#endif
    return apis;
  }

  // Automatic selection: gives the first object whose client opens, or null.
  // The first one that did not open is kept in failed, for when nothing else works.
  // The back-ends report their errors through on_error themselves, most of them when they are
  // created; an exception is not reported.
  template <typename T>
  std::unique_ptr<T> select_backend(
      const std::vector<libremidi::API>& apis, std::unique_ptr<T>& failed, auto&& create)
  {
    for (const auto& api : apis)
    {
      if (failed && opens_without_midi_system(api))
        continue;

      try
      {
        if (std::unique_ptr<T> impl = create(api))
        {
          if (impl->is_client_open() == stdx::error{})
            return impl;
          if (!failed)
            failed = std::move(impl);
        }
      }
      catch (const std::exception&)
      {
      }
    }
    return {};
  }
}
