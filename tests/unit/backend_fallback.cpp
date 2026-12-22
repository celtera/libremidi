#include "../include_catch.hpp"

#include <libremidi/detail/backend_selection.hpp>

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
