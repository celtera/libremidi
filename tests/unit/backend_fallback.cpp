#include "../include_catch.hpp"

#include <libremidi/backends.hpp>
#include <libremidi/detail/backend_selection.hpp>
#include <libremidi/libremidi.hpp>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <vector>

using libremidi::API;

namespace
{
struct fake_object
{
  API api{};
  bool open{};

  // Older clang versions cannot initialize an aggregate through make_unique
  fake_object(API a, bool o)
      : api{a}
      , open{o}
  {
  }

  stdx::error is_client_open() const noexcept
  {
    return open ? stdx::error{} : stdx::error{std::errc::not_connected};
  }
};

struct selection
{
  std::vector<API> tried;
  std::unique_ptr<fake_object> failed;

  // Like the real back-ends: some open, some do not, some throw, the dummy one never opens.
  std::unique_ptr<fake_object> run(const std::vector<API>& apis, const std::vector<API>& working)
  {
    return libremidi::select_backend(apis, failed, [&](API api) {
      tried.push_back(api);
      if (api == API::ALSA_SEQ_UMP)
        throw std::runtime_error("cannot open");
      if (api == API::ALSA_RAW_UMP)
        return std::unique_ptr<fake_object>{};
      const bool open = std::find(working.begin(), working.end(), api) != working.end();
      return std::make_unique<fake_object>(api, open);
    });
  }
};
}

TEST_CASE("a back-end that does not open is skipped when another one works", "[selection]")
{
  selection s;
  const auto res = s.run(
      {API::ALSA_SEQ_UMP, API::ALSA_RAW_UMP, API::JACK_UMP, API::PIPEWIRE_UMP, API::RAW_IO_UMP,
       API::DUMMY},
      {API::PIPEWIRE_UMP, API::RAW_IO_UMP});
  REQUIRE(res);
  CHECK(res->api == API::PIPEWIRE_UMP);
}

TEST_CASE("the first back-end that opens is kept", "[selection]")
{
  selection s;
  const auto res = s.run({API::JACK_UMP, API::PIPEWIRE_UMP}, {API::JACK_UMP, API::PIPEWIRE_UMP});
  REQUIRE(res);
  CHECK(res->api == API::JACK_UMP);
  CHECK(s.tried.size() == 1);
  CHECK_FALSE(s.failed);
}

TEST_CASE("when no back-end works, the first that failed is kept", "[selection]")
{
  // Raw I/O always opens, but hiding the failure behind it would help nobody.
  selection s;
  CHECK_FALSE(
      s.run({API::JACK_UMP, API::PIPEWIRE_UMP, API::RAW_IO_UMP, API::DUMMY}, {API::RAW_IO_UMP}));
  CHECK_FALSE(s.run(
      {API::JACK_MIDI, API::KEYBOARD, API::NETWORK, API::RAW_IO, API::DUMMY},
      {API::KEYBOARD, API::NETWORK, API::RAW_IO}));
  REQUIRE(s.failed);
  CHECK(s.failed->api == API::JACK_UMP);
}

TEST_CASE("raw I/O is selected when nothing else is available", "[selection]")
{
  selection s;
  const auto res = s.run({API::RAW_IO, API::DUMMY}, {API::RAW_IO});
  REQUIRE(res);
  CHECK(res->api == API::RAW_IO);
}

#if defined(LIBREMIDI_JACK)
TEST_CASE("the JACK versions that convert UMP for MIDI 1 clients", "[selection][jack]")
{
  using libremidi::libjack;
  STATIC_CHECK_FALSE(libjack::version_converts_ump(0, 0, 0)); // some builds of jack2
  STATIC_CHECK_FALSE(libjack::version_converts_ump(0, 126, 0));
  STATIC_CHECK_FALSE(libjack::version_converts_ump(1, 9, 22));
  STATIC_CHECK_FALSE(libjack::version_converts_ump(3, 0, 9)); // PipeWire 0.9
  STATIC_CHECK_FALSE(libjack::version_converts_ump(3, 1, 3));
  STATIC_CHECK(libjack::version_converts_ump(3, 1, 4));
  STATIC_CHECK(libjack::version_converts_ump(3, 2, 0));
  STATIC_CHECK(libjack::version_converts_ump(4, 0, 0));
}

TEST_CASE("JACK UMP is only automatic when the server converts", "[selection][jack]")
{
  const auto& jack = libremidi::libjack::instance();
  const auto has = [](const std::vector<API>& apis) {
    return std::find(apis.begin(), apis.end(), API::JACK_UMP) != apis.end();
  };
  CHECK(has(libremidi::available_ump_apis()) == jack.available);
  CHECK(has(libremidi::automatic_ump_apis()) == jack.converts_ump());
}

TEST_CASE("asking for JACK UMP without the JACK library gives no JACK object", "[selection][jack]")
{
  if (libremidi::libjack::instance().available)
    SKIP("The JACK library is available");

  const libremidi::midi_in in{
      libremidi::ump_input_configuration{.on_message = [](auto&&) {}}, API::JACK_UMP};
  CHECK(in.get_current_api() == API::DUMMY);
  const libremidi::midi_out out{{}, API::JACK_UMP};
  CHECK(out.get_current_api() == API::DUMMY);
  const libremidi::observer obs{{}, API::JACK_UMP};
  CHECK(obs.get_current_api() == API::DUMMY);
}

TEST_CASE("an observer tells whether its client opened", "[selection][jack]")
{
  const auto& jack = libremidi::libjack::instance();
  if (!jack.available)
    SKIP("The JACK library is not available");

  // Nothing is assumed about the presence of a server
  jack_status_t status{};
  jack_client_t* client = jack.client_open("libremidi-test", JackNoStartServer, &status);
  const bool server = client != nullptr;
  if (client)
    jack.client_close(client);

  libremidi::observer_jack midi1{{}, {}};
  CHECK((midi1.is_client_open() == stdx::error{}) == server);
  libremidi::jack_ump::observer_jack midi2{{}, {}};
  CHECK((midi2.is_client_open() == stdx::error{}) == server);
}
#endif
