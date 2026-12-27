// The MIDI 1 JACK observer must only announce MIDI 1 ports, and the UMP one UMP ports.
// Needs a JACK server: skipped when none is reachable.
#include "../include_catch.hpp"

#include <libremidi/backends/jack/libjack.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
// The ports of this test that an observer announces
struct recorder
{
  std::mutex mutex;
  std::vector<std::string> added, removed;

  void record(std::vector<std::string>& to, const libremidi::port_information& p)
  {
    if (const auto pos = p.port_name.find("lrmp-obs:"); pos == 0)
    {
      std::lock_guard _{mutex};
      to.push_back(p.port_name.substr(9));
    }
  }

  // Waits for the ports that have to be announced, then a little for any that must not be
  void wait(const std::vector<std::string>& in, std::size_t expected)
  {
    for (int i = 0; i < 500; i++)
    {
      {
        std::lock_guard _{mutex};
        if (in.size() >= expected)
          break;
      }
      std::this_thread::sleep_for(10ms);
    }
    std::this_thread::sleep_for(100ms);
  }

  int count(const std::vector<std::string>& in, std::string_view name)
  {
    std::lock_guard _{mutex};
    return static_cast<int>(std::count(in.begin(), in.end(), name));
  }

  libremidi::observer_configuration conf()
  {
    libremidi::observer_configuration c;
    c.track_any = true;
    c.notify_in_constructor = true;
    c.input_added = [this](const libremidi::input_port& p) { record(added, p); };
    c.output_added = [this](const libremidi::output_port& p) { record(added, p); };
    c.input_removed = [this](const libremidi::input_port& p) { record(removed, p); };
    c.output_removed = [this](const libremidi::output_port& p) { record(removed, p); };
    return c;
  }
};

struct test_client
{
  const libremidi::libjack& jack = libremidi::libjack::instance();
  jack_client_t* client{};
  std::vector<jack_port_t*> ports;

  test_client()
  {
    if (!jack.available)
      SKIP("JACK is not installed");
    jack_status_t status{};
    client = jack.client_open("lrmp-obs", JackNoStartServer, &status);
    if (!client)
      SKIP("No JACK server is running");
    jack.activate(client);
  }
  ~test_client() { jack.client_close(client); }

  void open()
  {
    static constexpr int midi2 = 0x20;
    const auto open = [&](const char* name, int flags) {
      auto port
          = jack.port.register_port(client, name, JACK_DEFAULT_MIDI_TYPE, JackPortFlags(flags), 0);
      REQUIRE(port);
      ports.push_back(port);
    };
    open("midi1-out", JackPortIsOutput);
    open("midi1-in", JackPortIsInput);
    open("ump-out", JackPortIsOutput | midi2);
    open("ump-in", JackPortIsInput | midi2);
  }

  void close()
  {
    for (auto port : ports)
      jack.port.unregister(client, port);
    ports.clear();
  }
};
}

TEST_CASE("JACK observers announce the ports of their own protocol", "[jack][observer]")
{
  test_client app;

  const bool existing = GENERATE(false, true);
  CAPTURE(existing); // before the observers are created, or after

  recorder midi1, ump;
  if (existing)
    app.open();

  libremidi::observer observer1{
      midi1.conf(), libremidi::jack_observer_configuration{.client_name = "lrmp-obs1"}};
  libremidi::observer observer2{
      ump.conf(), libremidi::jack_ump::observer_configuration{.client_name = "lrmp-obs2"}};

  if (!existing)
    app.open();
  midi1.wait(midi1.added, 2);
  ump.wait(ump.added, 2);

  for (const char* name : {"midi1-out", "midi1-in"})
  {
    CAPTURE(name);
    CHECK(midi1.count(midi1.added, name) == 1);
    CHECK(ump.count(ump.added, name) == 0);
  }
  for (const char* name : {"ump-out", "ump-in"})
  {
    CAPTURE(name);
    CHECK(midi1.count(midi1.added, name) == 0);
    CHECK(ump.count(ump.added, name) == 1);
  }

  app.close();
  midi1.wait(midi1.removed, 2);
  ump.wait(ump.removed, 2);
  for (const char* name : {"midi1-out", "midi1-in"})
  {
    CAPTURE(name);
    CHECK(midi1.count(midi1.removed, name) == 1);
    CHECK(ump.count(ump.removed, name) == 0);
  }
  for (const char* name : {"ump-out", "ump-in"})
  {
    CAPTURE(name);
    CHECK(midi1.count(midi1.removed, name) == 0);
    CHECK(ump.count(ump.removed, name) == 1);
  }
}
