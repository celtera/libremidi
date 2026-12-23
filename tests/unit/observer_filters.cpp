#include "../include_catch.hpp"

#include <libremidi/observer_configuration.hpp>

using libremidi::observer_configuration;
using libremidi::transport_type;

namespace
{
observer_configuration only(bool hw, bool sw, bool net, bool any = false)
{
  observer_configuration c;
  c.track_hardware = hw;
  c.track_virtual = sw;
  c.track_network = net;
  c.track_any = any;
  return c;
}
}

TEST_CASE("each flag admits its own group", "[observer]")
{
  const auto hw = only(true, false, false);
  CHECK(hw.accepts(transport_type::hardware));
  CHECK(!hw.accepts(transport_type::software));
  CHECK(!hw.accepts(transport_type::network));

  const auto sw = only(false, true, false);
  CHECK(!sw.accepts(transport_type::hardware));
  CHECK(sw.accepts(transport_type::software));
  CHECK(!sw.accepts(transport_type::network));

  const auto net = only(false, false, true);
  CHECK(!net.accepts(transport_type::hardware));
  CHECK(!net.accepts(transport_type::software));
  CHECK(net.accepts(transport_type::network));

  const auto none = only(false, false, false);
  CHECK(!none.accepts(transport_type::hardware));
  CHECK(!none.accepts(transport_type::software));
  CHECK(!none.accepts(transport_type::network));
}

TEST_CASE("transport_type is a bitmask and each bit answers for its group",
          "[observer]")
{
  // A USB interface is hardware|usb: the extra bit must not stop it matching.
  const auto hw = only(true, false, false);
  CHECK(hw.accepts(transport_type(transport_type::hardware | transport_type::usb)));
  CHECK(hw.accepts(transport_type(transport_type::hardware | transport_type::bluetooth)));
  CHECK(hw.accepts(transport_type(transport_type::hardware | transport_type::pci)));

  // `network` carries no companion bit of its own, so it stands alone.
  const auto net = only(false, false, true);
  CHECK(net.accepts(transport_type::network));

  const auto sw = only(false, true, false);
  CHECK(sw.accepts(transport_type(transport_type::software | transport_type::loopback)));
}

TEST_CASE("a port the backend could not classify is only taken by track_any",
          "[observer]")
{
  // `unknown` belongs to no group on purpose: a backend that cannot say what a
  // port is must not have that read as any particular answer.
  CHECK(!only(true, true, true).accepts(transport_type::unknown));
  CHECK(only(false, false, false, /*any=*/true).accepts(transport_type::unknown));
}

TEST_CASE("track_any admits everything, whatever the other flags say",
          "[observer]")
{
  const auto any = only(false, false, false, true);
  CHECK(any.accepts(transport_type::hardware));
  CHECK(any.accepts(transport_type::software));
  CHECK(any.accepts(transport_type::network));
  CHECK(any.accepts(transport_type::unknown));
}

TEST_CASE("the defaults lose nothing a backend used to report", "[observer]")
{
  // The flags exist to exclude. A default observer must still see every port
  // that was listed before they were interpreted uniformly, which is what
  // makes hardware and network both default-on.
  const observer_configuration def;
  CHECK(def.accepts(transport_type::hardware));
  CHECK(def.accepts(transport_type::network));
}

#if defined(LIBREMIDI_ALSA)
#include <libremidi/backends/alsa_seq/observer.hpp>

TEST_CASE("ALSA snapshots do not start a hotplug thread", "[observer][alsa]")
{
  namespace seq = libremidi::alsa_seq;
  using Observer = seq::observer_threaded<seq::observer_configuration>;
  Observer snapshot{{}, {}};
  if (!snapshot.seq)
    SKIP("the ALSA sequencer is not available");
  CHECK_FALSE(snapshot.thread.joinable());
  (void)snapshot.get_input_ports();
  (void)snapshot.get_output_ports();
  libremidi::observer_configuration conf;
  conf.input_added = [](const auto&) { };
  Observer hotplug{std::move(conf), {}};
  CHECK(hotplug.thread.joinable());
}
#endif

#if defined(LIBREMIDI_ALSA)
  #include <libremidi/backends/alsa_seq/config.hpp>
  #include <libremidi/backends/linux/alsa.hpp>
  #include <libremidi/libremidi.hpp>

  #include <algorithm>
  #include <chrono>
  #include <mutex>
  #include <optional>
  #include <string>
  #include <thread>
  #include <vector>

TEST_CASE("an ALSA client is one endpoint, followed until it closes", "[observer][endpoint]")
{
  #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
  #endif

  using namespace std::chrono_literals;
  static const std::string name = "libremidi-endpoint-test";
  const auto is_ours = [](const libremidi::ump_endpoint_info& ep) { return ep.name == name; };

  std::mutex mtx;
  std::vector<std::pair<std::string, libremidi::ump_endpoint_info>> events;
  const auto record = [&](const char* what) {
    return [&, what](const libremidi::ump_endpoint_info& ep) {
      std::lock_guard _{mtx};
      if (is_ours(ep))
        events.emplace_back(what, ep);
    };
  };
  const auto wait_for_events = [&](std::size_t count) {
    for (int i = 0; i < 100; i++)
    {
      {
        std::lock_guard _{mtx};
        if (events.size() >= count)
          return;
      }
      std::this_thread::sleep_for(20ms);
    }
  };

  libremidi::observer_configuration conf{.track_any = true, .notify_in_constructor = false};
  conf.endpoint_added = record("added");
  conf.endpoint_removed = record("removed");
  libremidi::observer obs{conf, libremidi::alsa_seq::observer_configuration{}};

  {
    libremidi::midi_out out{{}, libremidi::alsa_seq::output_configuration{.client_name = name}};
    // The client exists, but does not have any port yet
    std::this_thread::sleep_for(300ms);
    {
      std::lock_guard _{mtx};
      CHECK(events.empty());
    }
    if (out.open_virtual_port("out") != stdx::error{})
      SKIP("The ALSA sequencer is not available");
    wait_for_events(1);

    const auto endpoints = obs.get_endpoints();
    CHECK(std::count_if(endpoints.begin(), endpoints.end(), is_ours) == 1);
  }
  wait_for_events(2);

  const auto endpoints = obs.get_endpoints();
  CHECK(std::count_if(endpoints.begin(), endpoints.end(), is_ours) == 0);

  std::lock_guard _{mtx};
  REQUIRE(events.size() == 2);
  CHECK(events[0].first == "added");
  CHECK(events[1].first == "removed");
  // What this client sends
  REQUIRE(events[0].second.function_blocks.size() == 1);
  CHECK(events[0].second.function_blocks[0].can_send());
  CHECK_FALSE(events[0].second.function_blocks[0].can_receive());
}

  #if LIBREMIDI_ALSA_HAS_UMP
    #include <libremidi/backends/alsa_seq_ump/config.hpp>

namespace
{
std::optional<libremidi::ump_endpoint_info>
endpoint_named(const libremidi::observer& obs, const std::string& name)
{
  for (auto& ep : obs.get_endpoints())
    if (ep.name == name)
      return ep;
  return {};
}
}

TEST_CASE("an ALSA client using MIDI 2 is not listed as MIDI 1", "[observer][endpoint]")
{
    #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
    #endif

  // Our own MIDI 2 clients do not declare any UMP endpoint to the sequencer
  const std::string name = "libremidi-midi2-client-test";
  libremidi::midi_out out{
      {}, libremidi::alsa_seq_ump::output_configuration{.client_name = name}};
  if (out.open_virtual_port("out") != stdx::error{})
    SKIP("The ALSA sequencer is not available");

  libremidi::observer obs{
      {.track_any = true}, libremidi::alsa_seq::observer_configuration{}};
  const auto ep = endpoint_named(obs, name);
  REQUIRE(ep);
  CHECK(ep->supports_midi2());
  CHECK(ep->active_protocol == libremidi::midi_protocol::midi2);
  REQUIRE(ep->function_blocks.size() == 1);
  CHECK_FALSE(ep->function_blocks[0].is_midi1);
}

TEST_CASE("the group of an ALSA port is not its number", "[observer][endpoint]")
{
    #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
    #endif

  libremidi::dylib_loader lib{"libasound.so.2"};
  if (!lib)
    SKIP("libasound is not available");
  const auto open = lib.symbol<decltype(&::snd_seq_open)>("snd_seq_open");
  const auto close = lib.symbol<decltype(&::snd_seq_close)>("snd_seq_close");
  const auto set_name = lib.symbol<decltype(&::snd_seq_set_client_name)>("snd_seq_set_client_name");
  const auto create_port
      = lib.symbol<decltype(&::snd_seq_create_simple_port)>("snd_seq_create_simple_port");
  const auto info_malloc
      = lib.symbol<decltype(&::snd_seq_port_info_malloc)>("snd_seq_port_info_malloc");
  const auto info_free = lib.symbol<decltype(&::snd_seq_port_info_free)>("snd_seq_port_info_free");
  const auto get_info = lib.symbol<decltype(&::snd_seq_get_port_info)>("snd_seq_get_port_info");
  const auto set_info = lib.symbol<decltype(&::snd_seq_set_port_info)>("snd_seq_set_port_info");
  const auto set_group
      = lib.symbol<decltype(&::snd_seq_port_info_set_ump_group)>("snd_seq_port_info_set_ump_group");
  REQUIRE((open && close && set_name && create_port && info_malloc && info_free && get_info
           && set_info && set_group));

  snd_seq_t* seq{};
  if (open(&seq, "default", SND_SEQ_OPEN_DUPLEX, 0) < 0)
    SKIP("The ALSA sequencer is not available");

  const std::string name = "libremidi-port-group-test";
  set_name(seq, name.c_str());
  for (int i = 0; i < 17; i++)
    CHECK(create_port(
              seq, "port", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
              SND_SEQ_PORT_TYPE_APPLICATION)
          == i);

  // ALSA counts the groups from 1: 0 means that the port does not have one
  snd_seq_port_info_t* info{};
  info_malloc(&info);
  CHECK(get_info(seq, 16, info) == 0);
  set_group(info, 5);
  CHECK(set_info(seq, 16, info) == 0);
  info_free(info);

  libremidi::observer obs{
      {.track_any = true}, libremidi::alsa_seq::observer_configuration{}};
  const auto ep = endpoint_named(obs, name);
  close(seq);

  REQUIRE(ep);
  CHECK(ep->supported_protocols == libremidi::midi_protocol::midi1);
  REQUIRE(ep->function_blocks.size() == 17);
  // The sequencer uses the first group for the ports which do not have any
  CHECK(ep->function_blocks[0].groups.first_group == 0);
  CHECK(ep->function_blocks[1].groups.first_group == 0);
  CHECK(ep->function_blocks[16].groups.first_group == 4);
}
  #endif
#endif
