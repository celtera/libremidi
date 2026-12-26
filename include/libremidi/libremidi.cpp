#if !defined(LIBREMIDI_HEADER_ONLY)
  #include <libremidi/libremidi.hpp>
#endif

#include <libremidi/backends.hpp>
#include <libremidi/detail/midi_api.hpp>

#include <cmath>

NAMESPACE_LIBREMIDI
{

LIBREMIDI_INLINE
std::string_view get_version() noexcept
{
  return LIBREMIDI_VERSION;
}

LIBREMIDI_INLINE std::string_view get_api_name(libremidi::API api)
{
  std::string_view ret;
  midi_any::for_compiled_backend(api, [&](auto& b) { ret = b.name; });
  return ret;
}

LIBREMIDI_INLINE std::string_view get_api_display_name(libremidi::API api)
{
  std::string_view ret;
  midi_any::for_compiled_backend(api, [&](auto& b) { ret = b.display_name; });
  return ret;
}

LIBREMIDI_INLINE libremidi::API get_compiled_api_by_name(std::string_view name)
{
  libremidi::API ret = libremidi::API::UNSPECIFIED;
  midi_any::for_compiled_backends([&](auto& b) {
    if (name == b.name)
      ret = b.API;
  });
  return ret;
}

[[nodiscard]] LIBREMIDI_INLINE std::vector<libremidi::API> available_apis() noexcept
{
  std::vector<libremidi::API> apis;
  midi1::for_available_backends([&](auto b) { apis.push_back(b.API); });
  return apis;
}

[[nodiscard]] LIBREMIDI_INLINE std::vector<libremidi::API> available_ump_apis() noexcept
{
  std::vector<libremidi::API> apis;
  midi2::for_available_backends([&](auto b) { apis.push_back(b.API); });
  return apis;
}

LIBREMIDI_INLINE
libremidi::API midi_api(const input_api_configuration& conf)
{
  libremidi::API ret = libremidi::API::UNSPECIFIED;
  midi_any::for_compiled_backends([&]<typename T>(T) {
    if (get_if<typename T::midi_in_configuration>(&conf))
    {
      ret = T::API;
    }
  });
  return ret;
}
LIBREMIDI_INLINE
libremidi::API midi_api(const output_api_configuration& conf)
{
  libremidi::API ret = libremidi::API::UNSPECIFIED;
  midi_any::for_compiled_backends([&]<typename T>(T) {
    if (get_if<typename T::midi_out_configuration>(&conf))
    {
      ret = T::API;
    }
  });
  return ret;
}
LIBREMIDI_INLINE
libremidi::API midi_api(const observer_api_configuration& conf)
{
  libremidi::API ret = libremidi::API::UNSPECIFIED;
  midi_any::for_compiled_backends([&]<typename T>(T) {
    if (get_if<typename T::midi_observer_configuration>(&conf))
    {
      ret = T::API;
    }
  });
  return ret;
}

LIBREMIDI_INLINE
input_api_configuration midi_in_configuration_for(libremidi::API api)
{
  input_api_configuration ret{api};
  midi_any::for_compiled_backend(api, [&]<typename T>(T) {
    using conf_type = typename T::midi_in_configuration;
    ret = conf_type{};
  });
  return ret;
}

LIBREMIDI_INLINE
output_api_configuration midi_out_configuration_for(libremidi::API api)
{
  output_api_configuration ret{api};
  midi_any::for_compiled_backend(api, [&]<typename T>(T) {
    using conf_type = typename T::midi_out_configuration;
    ret = conf_type{};
  });
  return ret;
}

LIBREMIDI_INLINE
observer_api_configuration observer_configuration_for(libremidi::API api)
{
  observer_api_configuration ret{api};
  midi_any::for_compiled_backend(api, [&]<typename T>(T) {
    using conf_type = typename T::midi_observer_configuration;
    ret = conf_type{};
  });
  return ret;
}

LIBREMIDI_INLINE
input_api_configuration midi_in_configuration_for(const libremidi::observer& obs)
{
  return midi_in_configuration_for(obs.get_current_api());
}

LIBREMIDI_INLINE
output_api_configuration midi_out_configuration_for(const libremidi::observer& obs)
{
  // FIXME reuse context when meaningful, e.g. ALSA, JACK...
  return midi_out_configuration_for(obs.get_current_api());
}

LIBREMIDI_INLINE
std::optional<input_port> in_default_port(const observer_api_configuration& conf) noexcept
try
{
  libremidi::observer obs{{}, conf};
  if (auto ports = obs.get_input_ports(); !ports.empty())
    return ports.front();
  return std::nullopt;
}
catch (...)
{
  return std::nullopt;
}

LIBREMIDI_INLINE
std::optional<output_port> out_default_port(const observer_api_configuration& conf) noexcept
try
{
  libremidi::observer obs{{}, conf};
  if (auto ports = obs.get_output_ports(); !ports.empty())
    return ports.front();
  return std::nullopt;
}
catch (...)
{
  return std::nullopt;
}

LIBREMIDI_INLINE
std::optional<input_port> in_default_port(libremidi::API api) noexcept
try
{
  libremidi::observer obs{{}, observer_configuration_for(api)};
  if (auto ports = obs.get_input_ports(); !ports.empty())
    return ports.front();
  return std::nullopt;
}
catch (...)
{
  return std::nullopt;
}

LIBREMIDI_INLINE
std::optional<output_port> out_default_port(libremidi::API api) noexcept
try
{
  libremidi::observer obs{{}, observer_configuration_for(api)};
  if (auto ports = obs.get_output_ports(); !ports.empty())
    return ports.front();
  return std::nullopt;
}
catch (...)
{
  return std::nullopt;
}

// The platform's preferred backend when it can be used here. Otherwise an
// unspecified configuration: the constructors then pick the first backend
// that works, instead of failing on a backend the caller never asked for.
template <typename Configuration>
Configuration default_configuration(libremidi::API api, Configuration (*make)(libremidi::API))
{
  if (midi_any::is_available(api))
    return make(api);
  return Configuration{};
}

namespace midi1
{
LIBREMIDI_INLINE
input_api_configuration in_default_configuration()
{
  return default_configuration(default_api(), &midi_in_configuration_for);
}

LIBREMIDI_INLINE
output_api_configuration out_default_configuration()
{
  return default_configuration(default_api(), &midi_out_configuration_for);
}

LIBREMIDI_INLINE
observer_api_configuration observer_default_configuration()
{
  return default_configuration(default_api(), &observer_configuration_for);
}
}

namespace midi2
{
// Without the preferred MIDI 2 backend, name the MIDI 1 one of the platform: an
// automatic choice would prefer any other MIDI 2 backend for inputs, but not for
// outputs and observers, and their ports could not be opened.
LIBREMIDI_STATIC_INLINE_IMPLEMENTATION libremidi::API usable_default_api()
{
  for (auto api : {default_api(), midi1::default_api()})
    if (midi_any::is_available(api))
      return api;

  // Otherwise the order in which an observer tries the backends: left to
  // themselves, MIDI 2 inputs would start with the MIDI 2 ones.
  auto ret = libremidi::API::UNSPECIFIED;
  auto visit = [&](auto&&... b) {
    auto usable = [&](auto& backend) {
      if (midi_any::is_last_resort(backend.API) || !backend.available())
        return false;
      ret = backend.API;
      return true;
    };
    return (usable(b) || ...);
  };
  (void)(std::apply(visit, midi1::available_backends)
         || std::apply(visit, midi2::available_backends));
  return ret;
}

LIBREMIDI_INLINE
input_api_configuration in_default_configuration()
{
  return default_configuration(usable_default_api(), &midi_in_configuration_for);
}

LIBREMIDI_INLINE
output_api_configuration out_default_configuration()
{
  return default_configuration(usable_default_api(), &midi_out_configuration_for);
}

LIBREMIDI_INLINE
observer_api_configuration observer_default_configuration()
{
  return default_configuration(usable_default_api(), &observer_configuration_for);
}
}

}
