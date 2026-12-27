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
  #include <memory>
  #include <mutex>
  #include <optional>
  #include <string>
  #include <thread>
  #include <utility>
  #include <vector>

namespace
{
using namespace std::chrono_literals;

// What an observer reports about the client with a given name
struct client_events
{
  std::string name;
  std::mutex mtx{};
  std::vector<std::pair<std::string, libremidi::ump_endpoint_info>> endpoints{};

  void follow(libremidi::observer_configuration& conf)
  {
    const auto endpoint = [this](const char* what) {
      return [this, what](const libremidi::ump_endpoint_info& ep) {
        std::lock_guard _{mtx};
        if (ep.name == name)
          endpoints.emplace_back(what, ep);
      };
    };
    conf.endpoint_added = endpoint("added");
    conf.endpoint_updated = endpoint("updated");
    conf.endpoint_removed = endpoint("removed");
  }

  // Up to 5 seconds
  bool wait(auto condition)
  {
    for (int i = 0; i < 250; i++)
    {
      {
        std::lock_guard _{mtx};
        if (condition())
          return true;
      }
      std::this_thread::sleep_for(20ms);
    }
    return false;
  }

  bool wait_for_last(const std::string& what)
  {
    return wait([&] { return !endpoints.empty() && endpoints.back().first == what; });
  }
};
}

TEST_CASE("an ALSA client is one endpoint, followed until it closes", "[observer][endpoint]")
{
  #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
  #endif

  const std::string name = "libremidi-endpoint-test";
  const auto is_ours = [&](const libremidi::ump_endpoint_info& ep) { return ep.name == name; };

  client_events seen{name};
  libremidi::observer_configuration conf{.track_any = true, .notify_in_constructor = false};
  seen.follow(conf);
  libremidi::observer obs{conf, libremidi::alsa_seq::observer_configuration{}};

  {
    libremidi::midi_out out{{}, libremidi::alsa_seq::output_configuration{.client_name = name}};
    // The client exists, but does not have any port yet
    std::this_thread::sleep_for(300ms);
    {
      std::lock_guard _{seen.mtx};
      CHECK(seen.endpoints.empty());
    }
    if (out.open_virtual_port("out") != stdx::error{})
      SKIP("The ALSA sequencer is not available");
    CHECK(seen.wait_for_last("added"));

    const auto endpoints = obs.get_endpoints();
    CHECK(std::count_if(endpoints.begin(), endpoints.end(), is_ours) == 1);
  }
  CHECK(seen.wait_for_last("removed"));

  const auto endpoints = obs.get_endpoints();
  CHECK(std::count_if(endpoints.begin(), endpoints.end(), is_ours) == 0);

  std::lock_guard _{seen.mtx};
  const auto& events = seen.endpoints;
  REQUIRE(events.size() == 2);
  CHECK(events[0].first == "added");
  CHECK(events[1].first == "removed");
  // What this client sends
  REQUIRE(events[0].second.function_blocks.size() == 1);
  CHECK(events[0].second.function_blocks[0].can_send());
  CHECK_FALSE(events[0].second.function_blocks[0].can_receive());
}

TEST_CASE("an ALSA client which opens while the observer starts is reported once",
          "[observer][endpoint]")
{
  #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
  #endif

  const auto open = [](const std::string& name) {
    auto out = std::make_unique<libremidi::midi_out>(
        libremidi::output_configuration{},
        libremidi::alsa_seq::output_configuration{.client_name = name});
    if (out->open_virtual_port("out") != stdx::error{})
      out.reset();
    return out;
  };

  // At least one port to report, from the constructor of the observer
  const auto existing = open("libremidi-existing-test");
  if (!existing)
    SKIP("The ALSA sequencer is not available");

  std::unique_ptr<libremidi::midi_out> late;
  bool opened = false;
  client_events seen{"libremidi-late-test"};
  libremidi::observer_configuration conf{.track_any = true, .notify_in_constructor = true};
  seen.follow(conf);
  conf.input_added = [&](const libremidi::input_port&) {
    if (!std::exchange(opened, true))
      late = open(seen.name);
  };
  libremidi::observer obs{conf, libremidi::alsa_seq::observer_configuration{}};
  REQUIRE(opened);
  REQUIRE(late);

  CHECK(seen.wait_for_last("added"));
  // Its events are still in the queue: they must not report it again
  std::this_thread::sleep_for(500ms);
  late.reset();
  CHECK(seen.wait_for_last("removed"));

  std::lock_guard _{seen.mtx};
  REQUIRE(seen.endpoints.size() == 2);
  CHECK(seen.endpoints[0].first == "added");
  CHECK(seen.endpoints[1].first == "removed");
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

    #if LIBREMIDI_ALSA_HAS_UMP_SEQ_EVENTS
TEST_CASE("an ALSA client with a UMP endpoint is read and followed", "[observer][endpoint]")
{
      #if defined(LIBREMIDI_CI)
  SKIP("GH runners do not have MIDI support");
      #endif

  using namespace libremidi;
  dylib_loader lib{"libasound.so.2"};
  if (!lib)
    SKIP("libasound is not available");
      #define ALSA_FUNCTION(name)                               \
        const auto name = lib.symbol<decltype(&::name)>(#name); \
        REQUIRE(name)
  ALSA_FUNCTION(snd_seq_open);
  ALSA_FUNCTION(snd_seq_close);
  ALSA_FUNCTION(snd_seq_create_ump_endpoint);
  ALSA_FUNCTION(snd_seq_create_ump_block);
  ALSA_FUNCTION(snd_seq_set_ump_block_info);
  ALSA_FUNCTION(snd_ump_endpoint_info_malloc);
  ALSA_FUNCTION(snd_ump_endpoint_info_free);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_name);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_product_id);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_protocol_caps);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_protocol);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_num_blocks);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_version);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_manufacturer_id);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_family_id);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_model_id);
  ALSA_FUNCTION(snd_ump_endpoint_info_set_sw_revision);
  ALSA_FUNCTION(snd_ump_block_info_malloc);
  ALSA_FUNCTION(snd_ump_block_info_free);
  ALSA_FUNCTION(snd_ump_block_info_set_block_id);
  ALSA_FUNCTION(snd_ump_block_info_set_active);
  ALSA_FUNCTION(snd_ump_block_info_set_flags);
  ALSA_FUNCTION(snd_ump_block_info_set_direction);
  ALSA_FUNCTION(snd_ump_block_info_set_ui_hint);
  ALSA_FUNCTION(snd_ump_block_info_set_first_group);
  ALSA_FUNCTION(snd_ump_block_info_set_num_groups);
  ALSA_FUNCTION(snd_ump_block_info_set_midi_ci_version);
  ALSA_FUNCTION(snd_ump_block_info_set_sysex8_streams);
  ALSA_FUNCTION(snd_ump_block_info_set_name);
      #undef ALSA_FUNCTION

  client_events seen{"libremidi-ump-endpoint-test"};
  observer_configuration conf{.track_any = true, .notify_in_constructor = false};
  seen.follow(conf);
  observer obs{conf, alsa_seq::observer_configuration{}};

  snd_seq_t* raw{};
  if (snd_seq_open(&raw, "default", SND_SEQ_OPEN_DUPLEX, 0) < 0)
    SKIP("The ALSA sequencer is not available");
  std::unique_ptr<snd_seq_t, decltype(snd_seq_close)> seq{raw, snd_seq_close};

  {
    snd_ump_endpoint_info_t* info{};
    REQUIRE(snd_ump_endpoint_info_malloc(&info) == 0);
    snd_ump_endpoint_info_set_name(info, seen.name.c_str());
    snd_ump_endpoint_info_set_product_id(info, "serial-1234");
    snd_ump_endpoint_info_set_protocol_caps(
        info, SND_UMP_EP_INFO_PROTO_MIDI1 | SND_UMP_EP_INFO_PROTO_MIDI2
                  | SND_UMP_EP_INFO_PROTO_JRTS_TX);
    snd_ump_endpoint_info_set_protocol(info, SND_UMP_EP_INFO_PROTO_MIDI2);
    snd_ump_endpoint_info_set_num_blocks(info, 2);
    snd_ump_endpoint_info_set_version(info, 0x0102);
    snd_ump_endpoint_info_set_manufacturer_id(info, 0x123456);
    snd_ump_endpoint_info_set_family_id(info, 0x0102);
    snd_ump_endpoint_info_set_model_id(info, 0x0304);
    const unsigned char revision[4]{1, 2, 3, 4};
    snd_ump_endpoint_info_set_sw_revision(info, revision);
    const int err = snd_seq_create_ump_endpoint(seq.get(), info, 8);
    snd_ump_endpoint_info_free(info);
    if (err < 0)
      SKIP("The ALSA sequencer does not support UMP endpoints");
  }

  snd_ump_block_info_t* raw_block{};
  REQUIRE(snd_ump_block_info_malloc(&raw_block) == 0);
  std::unique_ptr<snd_ump_block_info_t, decltype(snd_ump_block_info_free)> block{
      raw_block, snd_ump_block_info_free};
  snd_ump_block_info_set_block_id(block.get(), 0);
  snd_ump_block_info_set_active(block.get(), 1);
  snd_ump_block_info_set_direction(block.get(), SND_UMP_DIR_INPUT);
  snd_ump_block_info_set_ui_hint(block.get(), SND_UMP_BLOCK_UI_HINT_RECEIVER);
  snd_ump_block_info_set_first_group(block.get(), 0);
  snd_ump_block_info_set_num_groups(block.get(), 2);
  snd_ump_block_info_set_midi_ci_version(block.get(), 2);
  snd_ump_block_info_set_sysex8_streams(block.get(), 3);
  snd_ump_block_info_set_name(block.get(), "in");
  REQUIRE(snd_seq_create_ump_block(seq.get(), 0, block.get()) == 0);

  snd_ump_block_info_set_block_id(block.get(), 1);
  snd_ump_block_info_set_flags(block.get(), SND_UMP_BLOCK_IS_MIDI1 | SND_UMP_BLOCK_IS_LOWSPEED);
  snd_ump_block_info_set_direction(block.get(), SND_UMP_DIR_OUTPUT);
  snd_ump_block_info_set_ui_hint(block.get(), SND_UMP_BLOCK_UI_HINT_SENDER);
  snd_ump_block_info_set_first_group(block.get(), 4);
  snd_ump_block_info_set_num_groups(block.get(), 1);
  snd_ump_block_info_set_midi_ci_version(block.get(), 1);
  snd_ump_block_info_set_sysex8_streams(block.get(), 0);
  snd_ump_block_info_set_name(block.get(), "out");
  REQUIRE(snd_seq_create_ump_block(seq.get(), 1, block.get()) == 0);

  // Wait until the observer read both blocks, then handled what remains
  REQUIRE(seen.wait([&] {
    return !seen.endpoints.empty() && seen.endpoints.back().second.function_blocks.size() == 2;
  }));
  std::this_thread::sleep_for(500ms);

  ump_endpoint_info ep;
  {
    std::lock_guard _{seen.mtx};
    CHECK(seen.endpoints.front().first == "added");
    for (std::size_t i = 1; i < seen.endpoints.size(); i++)
      CHECK(seen.endpoints[i].first == "updated");
    ep = seen.endpoints.back().second;
    seen.endpoints.clear();
  }

  CHECK(ep.name == seen.name);
  CHECK(ep.display_name == seen.name);
  CHECK(ep.product_instance_id == "serial-1234");
  CHECK(ep.supported_protocols == midi_protocol::both);
  CHECK(ep.active_protocol == midi_protocol::midi2);
  CHECK(ep.jr_timestamps == jr_timestamp_caps{.can_receive = false, .can_transmit = true});
  CHECK(ep.version == ump_version{1, 2});
  CHECK_FALSE(ep.static_function_blocks);
  CHECK(
      ep.device_identity
      == midi_device_identity{
          .manufacturer_id = 0x123456,
          .family_id = 0x0102,
          .model_id = 0x0304,
          .software_revision = {1, 2, 3, 4}});

  function_block_info in, out;
  in.block_id = 0;
  in.direction = function_block_direction::input;
  in.ui_hint = function_block_ui_hint::receiver;
  in.groups = {0, 2};
  in.midi_ci_version = 2;
  in.max_sysex8_streams = 3;
  in.name = "in";
  out.block_id = 1;
  out.is_midi1 = true;
  out.is_low_speed = true;
  out.direction = function_block_direction::output;
  out.ui_hint = function_block_ui_hint::sender;
  out.groups = {4, 1};
  out.midi_ci_version = 1;
  out.name = "out";
  REQUIRE(ep.function_blocks.size() == 2);
  CHECK(ep.function_blocks[0] == in);
  CHECK(ep.function_blocks[1] == out);

  // Rename the second block and turn it off
  snd_ump_block_info_set_active(block.get(), 0);
  snd_ump_block_info_set_name(block.get(), "off");
  REQUIRE(snd_seq_set_ump_block_info(seq.get(), 1, block.get()) == 0);
  out.active = false;
  out.name = "off";
  CHECK(seen.wait([&] {
    return !seen.endpoints.empty() && seen.endpoints.back().second.function_blocks.back() == out;
  }));
  {
    std::lock_guard _{seen.mtx};
    REQUIRE_FALSE(seen.endpoints.empty());
    for (const auto& [what, info] : seen.endpoints)
      CHECK(what == "updated");
    CHECK(seen.endpoints.back().second.function_blocks.front() == in);
    CHECK(seen.endpoints.back().second.find_block_for_group(4) == nullptr);
    seen.endpoints.clear();
  }

  seq.reset();
  CHECK(seen.wait_for_last("removed"));
  std::lock_guard _{seen.mtx};
  CHECK(seen.endpoints.size() == 1);
}
    #endif
  #endif
#endif
